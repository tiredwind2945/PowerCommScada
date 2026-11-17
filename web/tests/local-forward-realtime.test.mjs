import test from 'node:test';
import assert from 'node:assert/strict';
import {createLocalDataClient,localDestinationChannelId} from '../features/data/local-client.mjs';
import {createHash} from 'node:crypto';
import {subscribeLocalPage} from '../features/data/local-live.mjs';
import {referenceKey,channelKeyFor} from '../features/data/model.mjs';
const config={schemaVersion:1,channels:[{id:'c1',name:'装置',enabled:true}],points:[{id:'p1',channelId:'c1',name:'开关',type:'single_point',address:1,typeId:1}],destinations:[],mappings:[]};
const sha256='a'.repeat(64);
const response=()=>new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'3',sha256,configuration:config}),{headers:{'Content-Type':'application/json'}});
test('original directory view uses current v1 config and refuses mismatched generation',async()=>{
 const urls=[];const client=createLocalDataClient({fetchImpl:async url=>{urls.push(url);return response();}});
 const project=await client.projects();assert.equal(project.projects[0].activeRevisionId,'local-g3');
 const channels=await client.channels({expectedActiveRevisionId:'local-g3'});assert.equal(channels.channels[0].channelKey,channelKeyFor({nodeId:'local-node',channelId:'c1'}));
 const page=await client.points({expectedActiveRevisionId:'local-g3',limit:100});assert.equal(page.points[0].name,'开关');assert.equal(page.points[0].canReadHistory,false);
 await assert.rejects(client.points({expectedActiveRevisionId:'local-g2'}),error=>error.status===409);assert.deepEqual(urls,['/api/forward-local/v1/directory','/api/forward-local/v1/configuration']);
});
test('directory loads without full points and indexed pages preserve filters and cursors',async()=>{
 const points=Array.from({length:1050},(_,i)=>({id:`p${String(1049-i).padStart(4,'0')}`,channelId:i%2?'c1':'c2',name:i%3?'Switch':'Voltage',type:i%3?'single_point':'analog'}));
 const large={...config,channels:[...config.channels,{id:'c2',name:'other'}],points,destinations:[{id:'d1'}],mappings:points.filter((_,i)=>i%5===0).map(p=>({pointId:p.id,destinationId:'d1'}))};
 const urls=[];const client=createLocalDataClient({fetchImpl:async url=>{urls.push(url);const configuration=url.endsWith('/directory')?{schemaVersion:1,channels:large.channels,destinations:large.destinations}:large;return new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'3',sha256,configuration}),{headers:{'Content-Type':'application/json'}});}});
 await Promise.all([client.projects(),client.channels({expectedActiveRevisionId:'local-g3'}),client.configuration()]);
 assert.deepEqual(urls,['/api/forward-local/v1/directory']);
 const fields={expectedActiveRevisionId:'local-g3',channelKey:channelKeyFor({nodeId:'local-node',channelId:'c1'}),q:'switch',pointKind:'signal',destinationId:'d1'};
 const expected=points.filter(p=>p.channelId==='c1'&&p.name==='Switch'&&large.mappings.some(m=>m.pointId===p.id)).map(p=>p.id).sort();
 let after='',actual=[];do{const page=await client.pointIndex({...fields,limit:17,afterPointId:after});actual.push(...page.points.map(p=>p.pointId));after=page.nextAfterPointId;}while(after);
 assert.deepEqual(actual,expected);const page=await client.points({...fields,limit:17,afterPointId:expected[16]});assert.deepEqual(page.points.map(p=>p.pointId),expected.slice(17,34));
 assert.deepEqual(urls,['/api/forward-local/v1/directory','/api/forward-local/v1/configuration']);
 await assert.rejects(client.channels({...fields,expectedActiveRevisionId:'local-g4'}),e=>e.status===409);
});
test('full point configuration must match the directory generation and digest',async()=>{
 const client=createLocalDataClient({fetchImpl:async url=>new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'3',sha256:url.endsWith('/directory')?sha256:'b'.repeat(64),configuration:config}),{headers:{'Content-Type':'application/json'}})});
 await assert.rejects(client.points({expectedActiveRevisionId:'local-g3'}),e=>e.status===409);
});
test('local output channel identity matches runtime projection and status is tied to saved generation',async()=>{
 const destination='目的地-1',expected='fw-channel-'+createHash('sha256').update(JSON.stringify(['channel','local-project',destination,''])).digest('hex').slice(0,40);
 assert.equal(await localDestinationChannelId(destination),expected);
 const client=createLocalDataClient({fetchImpl:async()=>new Response(JSON.stringify({schemaVersion:1,ok:true,generation:'3',sha256,channels:[{id:expected,state:'running'}]}),{headers:{'Content-Type':'application/json'}})});
 assert.equal((await client.channelsStatus([expected],{generation:'3',sha256})).channels[0].state,'running');
 await assert.rejects(client.channelsStatus([expected],{generation:'4',sha256}),e=>e.status===409);
});
test('local subscription shows missing points, updates independently and rejects wrong generation',()=>{
 let socket;class FakeSocket{constructor(url){this.url=url;this.handlers={};socket=this;}addEventListener(name,fn){this.handlers[name]=fn;}close(){this.handlers.close?.();}message(data){this.handlers.message({data:JSON.stringify(data)});}}
 const point={pointId:'p1',valueKind:'single_point',canReadRealtime:true,sourceStatus:'active',sources:[{nodeId:'local-node',channelId:'c1',bindingId:'p1',enabled:true}]},key=referenceKey({nodeId:'local-node',pointId:'p1'}),updates=[],errors=[];
 const stop=subscribeLocalPage({points:[point],activeRevisionId:'local-g3',sha256},v=>updates.push(v),e=>errors.push(e),{WebSocket:FakeSocket,baseUrl:'https://local.example',timers:{setTimeout:()=>1,clearTimeout:()=>{}}});
 socket.message({schemaVersion:1,type:'snapshot',generation:'3',sha256,streamEpoch:'epoch',points:[{id:'p1',current:null}]});assert.equal(updates.at(-1)[key].confirmed,true);assert.equal(updates.at(-1)[key].state,null);
 const current={value:true,receiveTime:'2026-11-17T00:00:00.000Z',sourceTime:null,quality:{validity:'good',oldData:false,failure:false,blocked:false,substituted:false,overflow:false,test:false}};
 socket.message({schemaVersion:1,type:'changes',streamEpoch:'epoch',points:[{id:'p1',current,sequence:'1'}]});assert.equal(updates.at(-1)[key].state.point.value.value,true);
 socket.message({schemaVersion:1,type:'snapshot',generation:'4',sha256,streamEpoch:'new',points:[{id:'p1',current}]});assert.equal(errors[0].status,409);assert.equal(updates.at(-1)[key].state,null);stop();
});
