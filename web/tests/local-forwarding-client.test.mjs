import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createLocalForwardingClient} from '../features/forwarding/local-forward-client.mjs';
import {createDestination,createMapping} from '../features/forwarding/model.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const channel={id:'c1',name:'source',enabled:true,protocol:'iec104',address:'192.0.2.10',port:2404,commonAddress:1};
const point={id:'p1',channelId:'c1',name:'开关',enabled:true,type:'single_point',address:1,typeId:1};
const original={schemaVersion:1,channels:[channel],points:[point],destinations:[],mappings:[]};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function fixture(initial=original){let config=structuredClone(initial),generation='3',draft,pending;const calls=[];return {
 client:createLocalForwardingClient({projectId:'local-project',csrfToken:'csrf'},async(url,options)=>{calls.push(url);if(url.endsWith('/directory'))return response({schemaVersion:1,ok:true,configuration:{schemaVersion:1,channels:config.channels,destinations:config.destinations,pointCounts:{c1:config.points.length},mappingCounts:Object.fromEntries(config.destinations.map(d=>[d.id,config.mappings.filter(m=>m.destinationId===d.id).length]))},generation,sha256:'a'.repeat(64)});if(url.includes('/catalog?'))return response({schemaVersion:1,ok:true,generation,sha256:'a'.repeat(64),catalog:{points:config.points.map(p=>({...p,channelEnabled:true})),nextAfterPointId:null,count:config.points.length,pageNumber:1}});if(url.includes('/selection?')){const ids=new Set(config.mappings.map(m=>m.pointId));return response({schemaVersion:1,ok:true,configuration:{...config,points:config.points.filter(p=>ids.has(p.id))},generation,sha256:'a'.repeat(64)});}if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,configuration:config,generation,sha256:'a'.repeat(64)});if(url.endsWith('/draft')){const body=JSON.parse(options.body);assert.equal(body.expectedGeneration,generation);pending=body.configuration;draft={draftId:body.draftId,baseGeneration:generation,sha256:'a'.repeat(64),state:'draft',publishedGeneration:null};return response({schemaVersion:1,ok:true,draft});}if(url.includes('/draft?'))return response({schemaVersion:1,ok:true,draft});if(url.endsWith('/publish')){assert.equal(JSON.parse(options.body).draftId,draft.draftId);config=pending;generation=String(Number(generation)+1);return response({schemaVersion:1,ok:true,configurationSaved:true,generation,sha256:draft.sha256,runtimeState:'running',draft:{...draft,state:'published',publishedGeneration:generation}});}throw Error(url);}),calls,getConfig:()=>config};}
test('existing editor pages local sources and applies destination and mapping through v1',async()=>{
 const f=fixture(),body=await f.client.draft();assert.equal(body.configuration.destinations.length,0);
 const sources=await f.client.sources({limit:1});assert.equal(sources.points[0].id,'p1');assert.equal(sources.nodes[0].nodeId,'local-node');
 const d=createDestination('iec104Server','local-node');Object.assign(d,{name:'test',enabled:true});d.iec104Server.port=18001;
 const full=await f.client.fullDraft();const m=createMapping(d,sources.points[0]);full.configuration.destinations.push(d);full.configuration.mappings.push(m);
 await f.client.save(full.configuration,'3','3','');const cfg=f.getConfig();assert.deepEqual(cfg.channels,[channel]);assert.deepEqual(cfg.points,[point]);
 assert.equal(cfg.destinations[0].port,18001);assert.equal(cfg.mappings[0].address,1);assert.equal(cfg.mappings[0].pointId,'p1');
 const again=await f.client.draft();assert.equal(again.mappingCounts[d.destinationId],1);assert.equal(again.configuration.mappings.length,0);assert.equal((await f.client.fullDraft()).configuration.mappings[0].sourcePointId,'p1');assert.equal(f.calls[0],'/api/forward-local/v1/directory');assert.equal(f.calls.filter(url=>url.endsWith('/configuration')).length,1);assert.equal(f.calls.filter(url=>url.includes('/selection?')).length,2);
});
test('paging enforces configuration version and leaves unsupported ranges unsaved',async()=>{
 const f=fixture();await f.client.draft();const body=await f.client.fullDraft();const source=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50,q:'开关'});assert.equal(source.totalCount,1);
 await assert.rejects(f.client.sourcePage({revisionRowVersion:'2'}),error=>error.status===409);
 body.configuration.iec104Ranges=[{id:'invalid'}];await assert.rejects(f.client.save(body.configuration,'3','3',''));assert.equal(f.calls.filter(url=>url.endsWith('/publish')).length,0);
});
test('summary target edits preserve points and mappings until explicitly removed',async()=>{
 const d=createDestination('iec104Server','local-node');Object.assign(d,{destinationId:'d1',name:'target',enabled:true});
 const m=createMapping(d,{id:'p1',type:'single_point',inputs:[{channelId:'c1',nodeId:'local-node',enabled:true,ioa:1,typeId:1}]});
 const localDest={id:'d1',name:'target',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2404,commonAddress:1};
 const localMapping={id:m.mappingId,pointId:'p1',destinationId:'d1',enabled:true,address:1,typeId:1};
 const f=fixture({...original,destinations:[localDest],mappings:[localMapping]});
 const summary=await f.client.draft();assert.equal(summary.mappingCounts.d1,1);assert.equal(f.calls.some(x=>x.endsWith('/configuration')),false);
 summary.configuration.destinations[0].name='renamed';await f.client.save(summary.configuration,'3','3','');
 assert.deepEqual(f.getConfig().points,[point]);assert.deepEqual(f.getConfig().mappings,[localMapping]);assert.equal(f.getConfig().destinations[0].name,'renamed');
});
test('summary save rejects a changed configuration before applying',async()=>{
 const hash='a'.repeat(64);let writes=0;
 const client=createLocalForwardingClient({projectId:'local-project',csrfToken:'csrf'},async(url)=>{
  if(url.endsWith('/directory'))return response({schemaVersion:1,ok:true,generation:'3',sha256:hash,configuration:{schemaVersion:1,channels:[channel],destinations:[],pointCounts:{c1:1},mappingCounts:{}}});
  if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,generation:'4',sha256:hash,configuration:original});
  writes++;throw Error('unexpected write');
 });
 const summary=await client.draft();await assert.rejects(client.save(summary.configuration,'3','3',''),error=>error.status===409);assert.equal(writes,0);
});

test('empty mapping selection pages without reading the full configuration and saves the chosen point',async()=>{
 const f=fixture(),summary=await f.client.draft();const d=createDestination('iec104Server','local-node');Object.assign(d,{name:'target',enabled:true});summary.configuration.destinations.push(d);
 const source=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50});assert.equal(source.totalCount,1);assert.equal(f.calls.some(url=>url.endsWith('/configuration')),false);
 const m=createMapping(d,source.points[0]);summary.configuration.mappings.push(m);
 const selected=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50,selectedPointIds:['p1']});assert.equal(selected.points[0].selectionIndex,0);
 await f.client.save(summary.configuration,'3','3','');assert.deepEqual(f.getConfig().points,[point]);assert.equal(f.getConfig().mappings[0].pointId,'p1');assert.equal(f.calls.filter(url=>url.endsWith('/configuration')).length,1);
});
test('existing mappings load only referenced points and saving preserves unrelated points',async()=>{
 const target={id:'d1',name:'target',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2404,commonAddress:1};
 const row={id:'m1',pointId:'p1',destinationId:'d1',enabled:true,address:1,typeId:1};
 const other={...point,id:'p2',name:'其他点',address:2};const f=fixture({...original,points:[point,other],destinations:[target],mappings:[row]});
 await f.client.draft();const selected=await f.client.fullDraft();assert.equal(selected.configuration.mappings.length,1);assert.equal(f.calls.some(url=>url.endsWith('/configuration')),false);
 const page=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50,selectedPointIds:['p1']});assert.equal(page.points[0].name,'开关');
 selected.configuration.destinations[0].name='changed';await f.client.save(selected.configuration,'3','3','');assert.deepEqual(f.getConfig().points,[point,other]);assert.deepEqual(f.getConfig().mappings,[row]);
});
test('existing selection can add a newly paged point and shows both pending and saved selections',async()=>{
 const target={id:'d1',name:'target',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2404,commonAddress:1};
 const row={id:'m1',pointId:'p1',destinationId:'d1',enabled:true,address:1,typeId:1};const other={...point,id:'p2',name:'第二点',address:2};
 const f=fixture({...original,points:[point,other],destinations:[target],mappings:[row]});await f.client.draft();const body=await f.client.fullDraft();
 const source=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50});const d=body.configuration.destinations[0],added=createMapping(d,source.points.find(p=>p.id==='p2'));added.iec104Address.ioa=2;body.configuration.mappings.push(added);
 const selected=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50,selectedPointIds:['p1','p2']});assert.deepEqual(selected.points.map(p=>p.id),['p1','p2']);
 await f.client.save(body.configuration,'3','3','');assert.equal(f.getConfig().mappings.length,2);assert.deepEqual(f.getConfig().points,[point,other]);
});

test('selected point search matches names and IDs without matching output addresses',async()=>{
 const target={id:'d1',name:'target',enabled:true,protocol:'iec104Server',address:'127.0.0.1',port:2404,commonAddress:1};
 const row={id:'m1',pointId:'p1',destinationId:'d1',enabled:true,address:12345,typeId:1};
 const f=fixture({...original,destinations:[target],mappings:[row]});await f.client.draft();await f.client.fullDraft();
 const read=q=>f.client.sourcePage({revisionRowVersion:'3',selectedPointIds:['p1'],q});
 assert.equal((await read('开关')).totalCount,1);assert.equal((await read('P1')).totalCount,1);assert.equal((await read('12345')).totalCount,0);
});
