import test from 'node:test';
import assert from 'node:assert/strict';
import {createLocalPointClient} from '../features/points/local-client.mjs';
const point={id:'p1',name:'one',channelId:'c1',type:'single_point',address:1,typeId:1,unit:'',enabled:true};
const cfg={schemaVersion:1,channels:[{id:'c1',name:'ch'}],points:[point],destinations:[],mappings:[]};
const response=value=>new Response(JSON.stringify(value),{headers:{'Content-Type':'application/json'}});
function fixture(mappings=[],initial=cfg){let snapshot=structuredClone({...initial,mappings}),gen='2',calls=[];return {calls,getConfig:()=>snapshot,client:createLocalPointClient({csrfToken:'csrf'},async(url,opt)=>{
 calls.push(url);const stamp={schemaVersion:1,ok:true,generation:gen,sha256:'a'.repeat(64)};
 if(url.endsWith('/configuration'))return response({...stamp,configuration:snapshot});
 if(url.endsWith('/directory'))return response({...stamp,configuration:{schemaVersion:1,channels:snapshot.channels,destinations:snapshot.destinations}});
 if(url.includes('/catalog?')){
  const q=new URL(url,'http://local').searchParams;assert.equal(q.get('generation'),gen);assert.equal(q.get('searchFields'),'nameId');
  const rows=snapshot.points.filter(p=>(!q.get('channelId')||p.channelId===q.get('channelId'))&&(!q.get('q')||`${p.name} ${p.id}`.toLowerCase().includes(q.get('q').toLowerCase()))).sort((a,b)=>a.id<b.id?-1:a.id>b.id?1:0);
  const limit=Number(q.get('limit')),pages=Math.max(1,Math.ceil(rows.length/limit)),current=q.get('pageNumber')==='last'?pages:Math.min(Number(q.get('pageNumber')),pages),start=(current-1)*limit,selected=rows.slice(start,start+limit);
  return response({...stamp,catalog:{points:selected,count:rows.length,pageNumber:current,afterPointId:start?rows[start-1].id:'',nextAfterPointId:start+selected.length<rows.length?selected.at(-1).id:null}});
 }
 if(url.endsWith('/apply')){const body=JSON.parse(opt.body);assert.equal(body.expectedGeneration,gen);snapshot=body.configuration;gen=String(Number(gen)+1);return response({schemaVersion:1,ok:true,configurationSaved:true});}throw Error(url);
 })};}
test('edits a point by replacing the complete v1 configuration with compare-and-swap',async()=>{const f=fixture(),page=await f.client.page('local-config');const p={...page.points[0],name:'renamed'};const stored=await f.client.save('local-config',page.revisionRowVersion,p,true);assert.equal(stored.name,'renamed');assert.equal(f.getConfig().points[0].name,'renamed');assert.equal(f.calls.filter(x=>x.endsWith('/apply')).length,1);});
test('a mapped point cannot be removed and stale versions do not write',async()=>{const f=fixture([{id:'m1',pointId:'p1',destinationId:'d1'}]),page=await f.client.page('local-config');await assert.rejects(f.client.remove('local-config','2',page.points[0]),/转发映射/);await assert.rejects(f.client.save('local-config','1',page.points[0],true),e=>e.status===409);assert.equal(f.calls.filter(x=>x.endsWith('/apply')).length,0);});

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
