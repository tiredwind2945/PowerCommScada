import test from 'node:test';
import assert from 'node:assert/strict';
import {createLocalDataClient,localDestinationChannelId} from '../features/data/local-client.mjs';
import {createHash} from 'node:crypto';
import {subscribeLocalPage} from '../features/data/local-live.mjs';
import {referenceKey,channelKeyFor,readingStatus} from '../features/data/model.mjs';
import {sortPointDirectory} from '../features/data/sort.mjs';
const config={schemaVersion:1,channels:[{id:'c1',name:'装置',enabled:true}],points:[{id:'p1',channelId:'c1',name:'开关',type:'single_point',address:1,typeId:1}],destinations:[],mappings:[]};
const sha256='a'.repeat(64);
function fixture(configuration) {
 const urls=[];
 const fetchImpl=async url=>{
  urls.push(url);let result={schemaVersion:1,ok:true,generation:'3',sha256};
  if(url.endsWith('/directory'))result.configuration={schemaVersion:1,channels:configuration.channels,destinations:configuration.destinations};
  else if(url.includes('/catalog?')){
   const q=new URL(url,'http://local').searchParams;
   const points=[...configuration.points].sort((a,b)=>a.id<b.id?-1:a.id>b.id?1:0).filter(p=>(!q.get('channelId')||p.channelId===q.get('channelId'))&&(!q.get('destinationId')||configuration.mappings.some(m=>m.destinationId===q.get('destinationId')&&m.pointId===p.id&&m.enabled!==false))&&(!q.get('pointId')||p.id===q.get('pointId'))&&(!q.get('q')||p.name.toLowerCase().includes(q.get('q').toLowerCase()))&&(!q.get('kind')||q.get('kind')==='signal'&&['single_point','double_point'].includes(p.type)||q.get('kind')==='measurement'&&p.type==='analog'||q.get('kind')==='other'&&!['single_point','double_point','analog'].includes(p.type)));
   if(q.get('order')==='source')points.sort((a,b)=>a.channelId.localeCompare(b.channelId)||(a.sourceOrder===undefined)-(b.sourceOrder===undefined)||(a.sourceSheetOrder||0)-(b.sourceSheetOrder||0)||(a.sourceOrder||0)-(b.sourceOrder||0)||a.id.localeCompare(b.id));
   const start=q.get('after')?points.findIndex(p=>p.id===q.get('after'))+1:0;
   const page=points.slice(start,start+Number(q.get('limit'))).map(p=>({...p,channelEnabled:configuration.channels.find(c=>c.id===p.channelId)?.enabled!==false}));
   result.catalog={points:page,count:points.length,cursors:['',...points.filter((_,i)=>i%100===99&&i+1<points.length).map(p=>p.id)],nextAfterPointId:page.length&&points.at(-1).id!==page.at(-1).id?page.at(-1).id:null};
  } else throw Error('unexpected request '+url);
  return new Response(JSON.stringify(result),{headers:{'Content-Type':'application/json'}});
 };return {urls,client:createLocalDataClient({fetchImpl})};
}
test('local directory reads bounded catalog and rejects stale generation',async()=>{
 const {client,urls}=fixture(config);const project=await client.projects();assert.equal(project.projects[0].activeRevisionId,'local-g3');
 const channels=await client.channels({expectedActiveRevisionId:'local-g3'});assert.equal(channels.channels[0].channelKey,channelKeyFor({nodeId:'local-node',channelId:'c1'}));
 const page=await client.points({expectedActiveRevisionId:'local-g3',limit:100});assert.equal(page.points[0].name,'开关');assert.equal(page.points[0].canReadHistory,false);
 await assert.rejects(client.points({expectedActiveRevisionId:'local-g2'}),error=>error.status===409);assert.equal(urls.length,2);assert.match(urls[1],/\/catalog\?/);
});
test('source order and original ordinals survive paging and type filters',async()=>{
 const points=Array.from({length:205},(_,i)=>({id:`p${String(204-i).padStart(3,'0')}`,channelId:'c1',name:`point ${i+1}`,type:'single_point',sourceSheet:'遥信',sourceSheetOrder:1,sourceOrder:i+1}));
 points.push({id:'p-missing',channelId:'c1',name:'old',type:'single_point'});
 const {client}=fixture({...config,points});const fields={channelKey:channelKeyFor({nodeId:'local-node',channelId:'c1'}),pointKind:'signal',expectedActiveRevisionId:'local-g3'};
 const first=await client.points({...fields,limit:100}),next=await client.points({...fields,limit:100,afterPointId:first.nextAfterPointId}),last=await client.points({...fields,limit:100,afterPointId:next.nextAfterPointId});
 assert.deepEqual(first.points.slice(0,3).map(p=>p.sourceOrdinal),[1,2,3]);assert.equal(next.points[0].sourceOrdinal,101);assert.equal(last.points.at(-1).sourceOrdinal,null);
 assert.equal(new Set([...first.points,...next.points,...last.points].map(p=>p.pointId)).size,206);
 const rows=sortPointDirectory(last.points);assert.deepEqual(rows.map(p=>p.displayOrdinal),[201,202,203,204,205,'—']);
});
test('bounded pages preserve filters, cursors and reuse one index response',async()=>{
 const points=Array.from({length:1050},(_,i)=>({id:`p${String(1049-i).padStart(4,'0')}`,channelId:i%2?'c1':'c2',name:i%3?'Switch':'Voltage',type:i%3?'single_point':'analog'}));
 const large={...config,channels:[...config.channels,{id:'c2',name:'other'}],points,destinations:[{id:'d1'}],mappings:points.filter((_,i)=>i%5===0).map(p=>({pointId:p.id,destinationId:'d1'}))};
 const {client,urls}=fixture(large);await Promise.all([client.projects(),client.channels({expectedActiveRevisionId:'local-g3'}),client.configuration()]);assert.equal(urls.length,1);
 const fields={expectedActiveRevisionId:'local-g3',channelKey:channelKeyFor({nodeId:'local-node',channelId:'c1'}),q:'switch',pointKind:'signal',destinationId:'d1'};
 const expected=points.filter(p=>p.channelId==='c1'&&p.name==='Switch'&&large.mappings.some(m=>m.pointId===p.id)).map(p=>p.id).sort();
 const page=await client.points({...fields,limit:100});assert.deepEqual(page.points.map(p=>p.pointId),expected.slice(0,100));
 const index=await client.completePointIndex(fields,'local-g3',sha256,new AbortController().signal);assert.equal(index.count,expected.length);assert.deepEqual(index.cursors,['']);assert.equal(urls.length,2);
 let after='',actual=[];do{const part=await client.pointIndex({...fields,limit:17,afterPointId:after});actual.push(...part.points.map(p=>p.pointId));after=part.nextAfterPointId;}while(after);assert.deepEqual(actual,expected);
 assert.ok(urls.every(url=>!url.endsWith('/configuration')));
});
test('catalog response must match directory generation and digest',async()=>{
 const client=createLocalDataClient({fetchImpl:async url=>new Response(JSON.stringify(url.endsWith('/directory')?{schemaVersion:1,ok:true,generation:'3',sha256,configuration:config}:{schemaVersion:1,ok:true,generation:'3',sha256:'b'.repeat(64),catalog:{}}),{headers:{'Content-Type':'application/json'}})});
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
test('resync preserves last value as unconfirmed and installs the next snapshot atomically',()=>{
 let socket,nextTimer=0;const scheduled=new Map();
 class FakeSocket{constructor(){this.handlers={};socket=this;}addEventListener(name,fn){this.handlers[name]=fn;}close(){this.handlers.close?.();}message(data){this.handlers.message({data:JSON.stringify(data)});}}
 const timers={setTimeout:(fn,ms)=>{const id=++nextTimer;scheduled.set(id,{fn,ms});return id;},clearTimeout:id=>scheduled.delete(id)};
 const point={pointId:'p1',metadataRevisionId:'local-g3',valueKind:'single_point',canReadRealtime:true,sourceStatus:'active',sources:[{nodeId:'local-node',channelId:'c1',bindingId:'p1',enabled:true}]};
 const key=referenceKey({nodeId:'local-node',pointId:'p1'}),updates=[],errors=[];
 const current=value=>({value,receiveTime:'2026-11-17T00:00:00.000Z',sourceTime:null,quality:{validity:'good',oldData:false,failure:false,blocked:false,substituted:false,overflow:false,test:false}});
 const stop=subscribeLocalPage({points:[point],activeRevisionId:'local-g3',sha256},v=>updates.push(v),e=>errors.push(e),{WebSocket:FakeSocket,baseUrl:'https://local.example',timers});
 socket.message({schemaVersion:1,type:'snapshot',generation:'3',sha256,streamEpoch:'epoch',points:[{id:'p1',current:current(false)}]});
 socket.message({schemaVersion:1,type:'unavailable',code:'RESYNC_REQUIRED'});
 assert.equal(readingStatus(point,updates.at(-1)[key]),'陈旧 / 待同步');assert.equal(updates.at(-1)[key].state.point.value.value,false);assert.equal(errors.at(-1).recovering,true);
 const before=updates.length;socket.message({schemaVersion:1,type:'snapshot',generation:'3',sha256,streamEpoch:'epoch',points:[{id:'p1',current:current(true)}]});
 assert.equal(updates.length,before+1);assert.equal(readingStatus(point,updates.at(-1)[key]),'当前有效');assert.equal(updates.at(-1)[key].state.point.value.value,true);assert.equal(scheduled.size,0);
 socket.message({schemaVersion:1,type:'unavailable',code:'RESYNC_REQUIRED'});assert.equal(scheduled.size,1);
 const delayed=[...scheduled.values()][0];assert.equal(delayed.ms,1000);delayed.fn();assert.equal(errors.at(-1).recovering,undefined);assert.equal(readingStatus(point,updates.at(-1)[key]),'陈旧 / 待同步');
 socket.message({schemaVersion:1,type:'snapshot',generation:'4',sha256,streamEpoch:'epoch',points:[{id:'p1',current:current(true)}]});
 assert.equal(updates.at(-1)[key].state,null);assert.equal(errors.find(error=>error.status===409)?.status,409);stop();
});
