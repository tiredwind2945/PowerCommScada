import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
import {createLocalPointClient,insertLocalPoint} from '../features/points/local-client.mjs';
const point={id:'p1',name:'one',channelId:'c1',type:'single_point',address:1,typeId:1,unit:'',enabled:true};
const cfg={schemaVersion:1,channels:[{id:'c1',name:'ch'}],points:[point],destinations:[],mappings:[]};
const response=value=>new Response(JSON.stringify(value),{headers:{'Content-Type':'application/json'}});
function fixture(mappings=[],initial=cfg){let snapshot=structuredClone({...initial,mappings}),gen='2',calls=[],draft,pending;return {calls,getConfig:()=>snapshot,client:createLocalPointClient({csrfToken:'csrf'},async(url,opt)=>{
 calls.push(url);const stamp={schemaVersion:1,ok:true,generation:gen,sha256:'a'.repeat(64)};
 if(url.endsWith('/configuration'))return response({...stamp,configuration:snapshot});
 if(url.endsWith('/directory'))return response({...stamp,configuration:{schemaVersion:1,channels:snapshot.channels,destinations:snapshot.destinations}});
 if(url.includes('/catalog?')){
  const q=new URL(url,'http://local').searchParams;assert.equal(q.get('generation'),gen);assert.equal(q.get('searchFields'),'nameId');
  const rows=snapshot.points.filter(p=>(!q.get('channelId')||p.channelId===q.get('channelId'))&&(!q.get('kind')||(q.get('kind')==='signal'?['single_point','double_point'].includes(p.type):p.type==='analog'))&&(!q.get('q')||`${p.name} ${p.id}`.toLowerCase().includes(q.get('q').toLowerCase()))).sort((a,b)=>a.id<b.id?-1:a.id>b.id?1:0);
  const limit=Number(q.get('limit')),pages=Math.max(1,Math.ceil(rows.length/limit)),current=q.get('pageNumber')==='last'?pages:Math.min(Number(q.get('pageNumber')),pages),start=(current-1)*limit,selected=rows.slice(start,start+limit);
  return response({...stamp,catalog:{points:selected,count:rows.length,pageNumber:current,afterPointId:start?rows[start-1].id:'',nextAfterPointId:start+selected.length<rows.length?selected.at(-1).id:null}});
 }
 if(url.endsWith('/draft')){const body=JSON.parse(opt.body);assert.equal(body.expectedGeneration,gen);pending=body.configuration;draft={draftId:body.draftId,baseGeneration:gen,sha256:'a'.repeat(64),state:'draft',publishedGeneration:null};return response({...stamp,draft});}
 if(url.includes('/draft?'))return response({schemaVersion:1,ok:true,draft});if(url.endsWith('/publish')){assert.equal(JSON.parse(opt.body).draftId,draft.draftId);snapshot=pending;gen=String(Number(gen)+1);return response({...stamp,generation:gen,configurationSaved:true,runtimeState:'running',draft:{...draft,state:'published',publishedGeneration:gen}});}throw Error(url);
 })};}
test('edits a point by replacing the complete v1 configuration with compare-and-swap',async()=>{const f=fixture(),page=await f.client.page('local-config');const p={...page.points[0],name:'renamed'};const stored=await f.client.save('local-config',page.revisionRowVersion,p,true);assert.equal(stored.name,'renamed');assert.equal(f.getConfig().points[0].name,'renamed');assert.equal(f.calls.filter(x=>x.endsWith('/publish')).length,1);});
test('a mapped point cannot be removed and stale versions do not write',async()=>{const f=fixture([{id:'m1',pointId:'p1',destinationId:'d1'}]),page=await f.client.page('local-config');await assert.rejects(f.client.remove('local-config','2',page.points[0]),/转发映射/);await assert.rejects(f.client.save('local-config','1',page.points[0],true),e=>e.status===409);assert.equal(f.calls.filter(x=>x.endsWith('/publish')).length,0);});

test('maintenance loads bounded pages with channel, name and ID search and pinned versions',async()=>{
 const points=Array.from({length:235},(_,i)=>({...point,id:`p${String(i).padStart(3,'0')}`,name:i%2?'Switch':'Voltage',channelId:i%3?'c1':'c2'}));
 const f=fixture([],{...cfg,channels:[...cfg.channels,{id:'c2',name:'other'}],points});
 const all=points.filter(p=>p.channelId==='c1');
 const first=await f.client.page('local-config',{channelId:'c1',pageSize:20});assert.equal(first.totalCount,all.length);assert.equal(first.points.length,20);
 const third=await f.client.page('local-config',{channelId:'c1',pageSize:20,pageNumber:3,expectedRevisionRowVersion:'2'});assert.equal(third.afterPointId,all[39].id);assert.deepEqual(third.points.map(p=>p.id),all.slice(40,60).map(p=>p.id));
 const last=await f.client.page('local-config',{channelId:'c1',pageSize:50,pageNumber:'last'});assert.equal(last.pageNumber,Math.ceil(all.length/50));assert.equal(last.nextAfterPointId,null);
 const search=await f.client.page('local-config',{text:'p023'});assert.equal(search.totalCount,1);assert.equal(search.points[0].id,'p023');
 await assert.rejects(f.client.page('local-config',{expectedRevisionRowVersion:'1'}),e=>e.status===409);
 assert.ok(f.calls.every(url=>!url.endsWith('/configuration')));
});
test('maintenance rejects a configuration change between directory and point page',async()=>{
 const client=createLocalPointClient({csrfToken:'csrf'},async url=>response(url.endsWith('/directory')
  ?{schemaVersion:1,ok:true,generation:'2',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:cfg.channels,destinations:[]}}
  :{schemaVersion:1,ok:true,generation:'3',sha256:'b'.repeat(64),catalog:{}}));
 await assert.rejects(client.page('local-config'),error=>error.status===409);
});
test('new point suggestions use all channel points, independent type spaces and a pinned revision',async()=>{
 const points=[{...point,address:7},{...point,id:'p2',address:32,type:'double_point',typeId:3},{...point,id:'p3',address:12,type:'analog',typeId:13},{...point,id:'p4',channelId:'c2',address:99},{...point,id:'p5',type:'counter',typeId:15,address:0xffffff}];
 const f=fixture([],{...cfg,channels:[...cfg.channels,{id:'c2',name:'ch2'}],points});
 assert.deepEqual(await f.client.nextAddresses('2'),{c1:{signal:33,measurement:13,counter:''},c2:{signal:100}});
 await assert.rejects(f.client.nextAddresses('1'),e=>e.status===409);assert.equal(f.calls.filter(x=>x.endsWith('/publish')).length,0);
});
test('point type filters apply before pagination and keep search and channel scope',async()=>{
 const points=Array.from({length:180},(_,i)=>({...point,id:`p${String(i).padStart(3,'0')}`,name:i%3?'match':'other',type:i%2?'analog':i%4?'double_point':'single_point',channelId:i%5?'c1':'c2'}));
 const f=fixture([],{...cfg,channels:[...cfg.channels,{id:'c2',name:'other'}],points});
 for(const kind of ['signal','measurement']){
  const expected=points.filter(p=>p.channelId==='c1'&&p.name==='match'&&(kind==='signal'?p.type!=='analog':p.type==='analog'));
  const page=await f.client.page('local-config',{channelId:'c1',text:'match',kind,pageSize:10,pageNumber:2});
  assert.equal(page.totalCount,expected.length);assert.deepEqual(page.points.map(p=>p.id),expected.slice(10,20).map(p=>p.id));
 }
 await assert.rejects(f.client.page('local-config',{kind:'other'}),/筛选无效/);
});
test('local insertion shifts later points in the same kind and sheet order in one write',async()=>{
 const row=(id,address,sourceOrder,overrides={})=>({...point,id,name:id,address,sourceOrder,sourceSheet:'yx',sourceSheetOrder:1,...overrides});
 const points=[row('p1',10,1),row('p2',11,2),row('p3',12,3,{type:'double_point',typeId:3}),row('yc',16385,1,{type:'analog',typeId:13,sourceSheet:'yc',sourceSheetOrder:2}),row('other',11,1,{channelId:'c2'})];
 const mappings=[{id:'m1',pointId:'p2',destinationId:'d1',address:8}];
 const f=fixture(mappings,{...cfg,channels:[...cfg.channels,{id:'c2',name:'other'}],points});
 const selected=await f.client.page('local-config',{channelId:'c1'});const newPoint={...selected.points[0],id:'new',name:'new',inputs:[{...selected.points[0].inputs[0],bindingId:'new',ioa:11}]};
 const result=await f.client.insert('local-config','2',newPoint,'p1');assert.equal(result.inputs[0].ioa,11);
 const actual=f.getConfig();const byId=new Map(actual.points.map(p=>[p.id,p]));
 assert.deepEqual(['p1','new','p2','p3'].map(id=>[byId.get(id).address,byId.get(id).sourceOrder]),[[10,1],[11,2],[12,3],[13,4]]);
 assert.equal(byId.get('yc').address,16385);assert.equal(byId.get('other').address,11);assert.deepEqual(actual.mappings,mappings);
 assert.equal(f.calls.filter(x=>x.endsWith('/publish')).length,1);
});
test('local insertion refuses missing order, conflicting shifts, upper bounds and stale versions',async()=>{
 const row=(id,address,sourceOrder)=>({...point,id,address,sourceOrder,sourceSheet:'yx',sourceSheetOrder:1});
 const original={...cfg,points:[row('p1',10,1),row('p2',11,2)]};
 const candidate={id:'new',name:'new',type:'single_point',unit:'',historyPolicy:null,inputs:[{bindingId:'b',channelId:'c1',ioa:11,typeId:1,enabled:true}]};
 assert.throws(()=>insertLocalPoint({...original,points:[row('p1',10,1),{...row('p2',11,2),sourceOrder:undefined}]},candidate,'p1'),/原始顺序/);
 assert.throws(()=>insertLocalPoint({...original,points:[row('earlier',12,1),row('p1',10,2),row('p2',11,3)]},candidate,'p1'),/冲突/);
 assert.throws(()=>insertLocalPoint({...original,points:[row('p1',10,1),row('p2',0xffffff,2)]},candidate,'p1'),/上限/);
 const f=fixture([],original);await assert.rejects(f.client.insert('local-config','1',candidate,'p1'),e=>e.status===409);assert.equal(f.calls.filter(x=>x.endsWith('/publish')).length,0);
});
test('a committed insert with failed readback is reported as saved and is not resent',async()=>{
 const ordered={...point,sourceOrder:1,sourceSheet:'yx',sourceSheetOrder:1},snapshot={...cfg,points:[ordered]};let reads=0,writes=0,draft;
 const client=createLocalPointClient({csrfToken:'csrf'},async(url,opt)=>{
  if(url.endsWith('/configuration')){if(++reads>1)return new Response(JSON.stringify({code:'UNAVAILABLE'}),{status:503,headers:{'Content-Type':'application/json'}});return response({schemaVersion:1,ok:true,generation:'2',sha256:'a'.repeat(64),configuration:snapshot});}
  if(url.endsWith('/draft')){draft={draftId:JSON.parse(opt.body).draftId,baseGeneration:'2',sha256:'a'.repeat(64),state:'draft',publishedGeneration:null};return response({schemaVersion:1,ok:true,draft});}
  if(url.includes('/draft?'))return response({schemaVersion:1,ok:true,draft});
  if(url.endsWith('/publish')){writes++;return response({schemaVersion:1,ok:true,configurationSaved:true,generation:'3',sha256:draft.sha256,runtimeState:'running',draft:{...draft,state:'published',publishedGeneration:'3'}});}
  throw Error(url);
 });
 const entry={id:'new',name:'new',type:'single_point',unit:'',historyPolicy:null,inputs:[{bindingId:'b',channelId:'c1',ioa:2,typeId:1,enabled:true}]};
 await assert.rejects(client.insert('local-config','2',entry,'p1'),error=>error.saved&&error.unknown&&error.code==='INSERT_READBACK_UNKNOWN');assert.equal(writes,1);
});
