import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createLocalForwardSetupClient} from '../features/project/local-forward-setup-client.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const channel={id:'c1',name:'A',enabled:true,protocol:'iec104',address:'192.0.2.1',port:2404,commonAddress:1,timeZone:'UTC'};
const point={id:'p1',channelId:'c1',name:'P',type:'single_point',address:1,typeId:1,enabled:true};
const cfg={schemaVersion:1,channels:[channel],points:[point],destinations:[{id:'d1'}],mappings:[{id:'m1',pointId:'p1',destinationId:'d1'}]};
const response=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
function fixture(parsed=[point]) {
 const calls=[];let draft;
 const fetchImpl=async(url,options)=>{calls.push({url,options});
  if(url.endsWith('/directory'))return response({schemaVersion:1,ok:true,generation:'7',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:cfg.channels,destinations:cfg.destinations,pointCounts:{c1:1},mappingCounts:{d1:1}}});
  if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,generation:'7',sha256:'a'.repeat(64),configuration:cfg});
  if(url.endsWith('/point-table/parse'))return response({schemaVersion:1,ok:true,configuration:{schemaVersion:1,channels:[channel],points:parsed,destinations:[],mappings:[]}});
  if(url.endsWith('/draft')){const body=JSON.parse(options.body);draft={draftId:body.draftId,baseGeneration:body.expectedGeneration,sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};return response({schemaVersion:1,ok:true,draft});}
  if(url.endsWith('/publish')){assert.equal(JSON.parse(options.body).draftId,draft.draftId);draft={...draft,state:'published',publishedGeneration:'8'};return response({schemaVersion:1,ok:true,code:'OK',configurationSaved:true,generation:'8',sha256:draft.sha256,runtimeState:'running',draft});}
  throw Error(`unexpected ${url}`);
 };
 return {client:createLocalForwardSetupClient({csrfToken:'csrf',fetchImpl}),calls};
}
const file=()=>({fileId:'f1',name:'a.csv',format:'csv',sha256:'b'.repeat(64),contentBase64:'eA==',headerRow:1,sheetName:'',mapping:{},defaults:{},autoRecognize:true,ioaStart:1});
test('reads normalized configuration into the existing channel representation',async()=>{
 const {client,calls}=fixture();const result=await client.read();assert.equal(calls.some(x=>x.url.endsWith('/configuration')),false);assert.equal(result.setup.sources[0].channelId,'c1');assert.equal(result.setup.sources[0].files[0].localNormalized,true);
});
test('uses original automatic parser contract and retains unrelated forwarding mappings',async()=>{
 const {client,calls}=fixture([point,{...point,id:'p2',name:'Q',address:2}]);const result=await client.read();const f=file();result.setup.sources[0].files=[f];
 assert.equal((await client.checkPointFile({channelId:'c1',file:f})).valid,true);await client.saveAndApply(result.setup);
 const parse=JSON.parse(calls.find(x=>x.url.endsWith('/point-table/parse')).options.body);assert.equal(parse.autoRecognize,true);assert.deepEqual(parse.columns,{});
 const applied=JSON.parse(calls.find(x=>x.url.endsWith('/draft')).options.body);assert.equal(applied.expectedGeneration,'7');assert.deepEqual(applied.configuration.mappings,cfg.mappings);assert.deepEqual(applied.configuration.points.map(p=>p.id),['p1','p2']);assert.equal('files' in applied.configuration.channels[0],false);
});
test('does not remove mapped points or silently replace manual names',async()=>{
 for(const points of [[],[{...point,name:'Changed'}]]){
  const {client,calls}=fixture(points);const result=await client.read();const f=file();result.setup.sources[0].files=[f];
  if(points.length) {await client.checkPointFile({channelId:'c1',file:f});await assert.rejects(client.saveAndApply(result.setup),/已有点名或单位/);}
  else {result.setup.sources=[];await assert.rejects(client.saveAndApply(result.setup),/转发映射/);}
  assert.equal(calls.filter(x=>x.url.endsWith('/draft')).length,0);
 }
});
test('cannot save a file changed after it was parsed',async()=>{
 const {client,calls}=fixture();const result=await client.read();const f=file();result.setup.sources[0].files=[f];await client.checkPointFile({channelId:'c1',file:f});f.headerRow=2;
 await assert.rejects(client.saveAndApply(result.setup),/重新检查/);assert.equal(calls.filter(x=>x.url.endsWith('/draft')).length,0);
});
test('does not silently ignore import settings changed on saved normalized points',async()=>{
 const {client,calls}=fixture();const result=await client.read();result.setup.sources[0].files[0].headerRow=2;
 await assert.rejects(client.saveAndApply(result.setup),/重新选择点表/);assert.equal(calls.filter(x=>x.url.endsWith('/draft')).length,0);
});
test('rejects import settings that the local parser cannot represent',async()=>{
 const {client,calls}=fixture();await client.read();
 const automatic=file();automatic.mapping={name:0};await assert.rejects(client.checkPointFile({channelId:'c1',file:automatic}),/手工列映射/);
 const explicit={...file(),autoRecognize:false,mapping:{equipmentCode:2}};await assert.rejects(client.checkPointFile({channelId:'c1',file:explicit}),/不支持所选字段映射/);
 explicit.mapping={name:-1};await assert.rejects(client.checkPointFile({channelId:'c1',file:explicit}),/不支持忽略/);
 assert.equal(calls.filter(x=>x.url.endsWith('/point-table/parse')).length,0);
});
test('rejects a changed configuration before saving channel edits',async()=>{
 let writes=0;const hash='a'.repeat(64);
 const client=createLocalForwardSetupClient({csrfToken:'csrf',fetchImpl:async url=>{
  if(url.endsWith('/directory'))return response({schemaVersion:1,ok:true,generation:'7',sha256:hash,configuration:{schemaVersion:1,channels:cfg.channels,destinations:cfg.destinations,pointCounts:{c1:1},mappingCounts:{d1:1}}});
  if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,generation:'8',sha256:hash,configuration:cfg});
  writes++;throw Error('unexpected write');
 }});
 const result=await client.read();await assert.rejects(client.saveAndApply(result.setup),error=>error.status===409);assert.equal(writes,0);
});
test('重新导入保留已有映射并更新原表工作表及点序',async()=>{
 const parsed={...point,sourceOrder:7,sourceSheet:'遥信',sourceSheetOrder:1};
 const {client,calls}=fixture([parsed]);const result=await client.read();const f=file();result.setup.sources[0].files=[f];
 await client.checkPointFile({channelId:'c1',file:f});await client.saveAndApply(result.setup);
 const configuration=JSON.parse(calls.find(x=>x.url.endsWith('/draft')).options.body).configuration;
 assert.deepEqual(configuration.mappings,cfg.mappings);assert.equal(configuration.points[0].sourceOrder,7);assert.equal(configuration.points[0].sourceSheet,'遥信');assert.equal(configuration.points[0].sourceSheetOrder,1);
});
