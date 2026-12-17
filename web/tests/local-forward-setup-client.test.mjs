import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createLocalForwardSetupClient} from '../features/project/local-forward-setup-client.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const channel={id:'c1',name:'A',enabled:true,protocol:'iec104',address:'192.0.2.1',port:2404,commonAddress:1,timeZone:'UTC'};
const point={id:'p1',channelId:'c1',name:'P',type:'single_point',address:1,typeId:1,enabled:true};
const cfg={schemaVersion:1,channels:[channel],points:[point],destinations:[{id:'d1'}],mappings:[{id:'m1',pointId:'p1',destinationId:'d1'}]};
const response=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
function fixture(parsed=[point],configuration=cfg) {
 const calls=[];let draft;
 const fetchImpl=async(url,options)=>{calls.push({url,options});
  if(url.includes('/directory'))return response({schemaVersion:1,ok:true,generation:'7',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:configuration.channels,destinations:configuration.destinations,pointCounts:Object.fromEntries(configuration.channels.map(c=>[c.id,configuration.points.filter(p=>p.channelId===c.id).length])),mappingCounts:{d1:1}}});
  if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,generation:'7',sha256:'a'.repeat(64),configuration});
  if(url.endsWith('/point-table/parse')){const body=JSON.parse(options.body);return response({schemaVersion:1,ok:true,check:{schemaVersion:'1',fileId:body.file.fileId,sha256:body.file.sha256,channelId:body.channelId,valid:true,generationEligible:false,issueCount:0,issues:[],warnings:[],files:[{fileId:body.file.fileId,channelId:body.channelId}]},configuration:{...body.configuration,points:parsed}});}
  if(url.endsWith('/draft')){const body=JSON.parse(options.body);draft={draftId:body.draftId,baseGeneration:body.expectedGeneration,sha256:'b'.repeat(64),state:'draft',publishedGeneration:null};return response({schemaVersion:1,ok:true,draft});}
  if(url.includes('/draft?'))return response({schemaVersion:1,ok:true,draft});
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
 const parse=JSON.parse(calls.find(x=>x.url.endsWith('/point-table/parse')).options.body);assert.deepEqual(parse.file,f);assert.equal(parse.columns,undefined);
 const applied=JSON.parse(calls.find(x=>x.url.endsWith('/draft')).options.body);assert.equal(applied.expectedGeneration,'7');assert.deepEqual(applied.configuration.mappings,cfg.mappings);assert.deepEqual(applied.configuration.points.map(p=>p.id),['p1','p2']);assert.equal('files' in applied.configuration.channels[0],false);
});
test('does not remove a channel with mapped points',async()=>{
 const {client,calls}=fixture();const result=await client.read();result.setup.sources=[];
 await assert.rejects(client.saveAndApply(result.setup),/转发映射/);assert.equal(calls.filter(x=>x.url.endsWith('/draft')).length,0);
});
test('reimport always sends current source settings and merge decisions to the server',async()=>{
 const {client,calls}=fixture([{...point,name:'Changed'}]);const result=await client.read();const f=file();result.setup.sources[0].files=[f];await client.checkPointFile({channelId:'c1',file:f});f.headerRow=2;result.setup.resolutions={'point.p1.name':'keep_manual'};
 await client.saveAndApply(result.setup);
 const body=JSON.parse(calls.filter(x=>x.url.endsWith('/point-table/parse')).at(-1).options.body);
 assert.equal(body.reimport,true);assert.equal(body.file.headerRow,2);assert.deepEqual(body.resolutions,result.setup.resolutions);
 assert.equal(JSON.parse(calls.find(x=>x.url.endsWith('/draft')).options.body).configuration.points[0].name,'Changed');
});
test('does not silently ignore import settings changed on saved normalized points',async()=>{
 const {client,calls}=fixture();const result=await client.read();result.setup.sources[0].files[0].headerRow=2;
 await assert.rejects(client.saveAndApply(result.setup),/重新选择点表/);assert.equal(calls.filter(x=>x.url.endsWith('/draft')).length,0);
});
test('passes the complete shared file settings without a second mapping restriction',async()=>{
 const {client,calls}=fixture();await client.read();
 const explicit={...file(),autoRecognize:false,mapping:{sourcePointId:0,name:1,ioa:2,typeId:3,equipmentCode:-1},defaults:{unit:'V'},dataEndRow:10};
 await client.checkPointFile({channelId:'c1',file:explicit});
 const body=JSON.parse(calls.find(x=>x.url.endsWith('/point-table/parse')).options.body);assert.deepEqual(body.file,explicit);
});
test('retains shared error rows, warning and worksheet evidence and rejects mismatched replies',async()=>{
 const f=file(),check={schemaVersion:'1',fileId:f.fileId,sha256:f.sha256,channelId:'c1',valid:false,generationEligible:false,issueCount:2,
  issues:[{code:'ROW_WIDTH',message:'列数不一致',row:27},{code:'TYPE_ID_REQUIRED',message:'类型无效',row:29}],
  warnings:[{code:'SHEET_SKIPPED',message:'说明未导入'}],files:[{fileId:f.fileId,channelId:'c1',sheetName:'遥信',headers:[{index:0,name:'名称'}],sampleRows:[{row:2,cells:['开关']}],excludedRows:2}]};
 const {calls}=fixture();let result=check;
 const client=createLocalForwardSetupClient({csrfToken:'csrf',fetchImpl:async(url,options)=>{
  if(url.includes('/directory'))return response({schemaVersion:1,ok:true,generation:'7',sha256:'a'.repeat(64),configuration:{schemaVersion:1,channels:cfg.channels,destinations:cfg.destinations,pointCounts:{c1:1},mappingCounts:{d1:1}}});
  calls.push({url,options});return response({schemaVersion:1,ok:false,code:'ROW_WIDTH',check:result},422);
 }});
 await client.read();assert.deepEqual(await client.checkPointFile({channelId:'c1',file:f}),check);
 result={...check,sha256:'c'.repeat(64)};await assert.rejects(client.checkPointFile({channelId:'c1',file:f}),/无法核验/);
 result={...check,issueCount:0};await assert.rejects(client.checkPointFile({channelId:'c1',file:f}),/无法核验/);
});
test('rejects a changed configuration before saving channel edits',async()=>{
 let writes=0;const hash='a'.repeat(64);
 const client=createLocalForwardSetupClient({csrfToken:'csrf',fetchImpl:async url=>{
  if(url.includes('/directory'))return response({schemaVersion:1,ok:true,generation:'7',sha256:hash,configuration:{schemaVersion:1,channels:cfg.channels,destinations:cfg.destinations,pointCounts:{c1:1},mappingCounts:{d1:1}}});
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

test('the acquisition editor can persist its draft without applying configuration',async()=>{
 const {client,calls}=fixture();const result=await client.read();
 const draft=await client.saveDraft(result.setup);
 assert.equal(draft.state,'draft');assert.equal(calls.filter(call=>call.url.endsWith('/draft')).length,1);
 assert.equal(calls.some(call=>call.url.endsWith('/publish')||call.url.endsWith('/apply')||call.url.endsWith('/status')),false);
 const receipt=await client.publishDraft(draft);assert.equal(receipt.generation,'8');
 assert.equal(calls.filter(call=>call.url.endsWith('/publish')).length,1);
});

test('a replacement parses only the changed channel and keeps the other points, originals and mappings',async()=>{
 const original=file(),otherFile={...file(),fileId:'f2',sha256:'c'.repeat(64),name:'b.csv'};
 const table=f=>({schemaVersion:2,file:f,generated:{bytes:1000,sha256:'a'.repeat(64),packed:'eA=='},resolutions:{}});
 const second={...channel,id:'c2',name:'B',pointTable:table(otherFile)};
 const otherPoint={...point,id:'p2',channelId:'c2'};
 const all={...cfg,channels:[{...channel,pointTable:table(original)},second],points:[point,otherPoint],
  mappings:[...cfg.mappings,{id:'m2',pointId:'p2',destinationId:'d1'}]};
 const {client,calls}=fixture([{...point,name:'更新后的点'}],all);
 const result=await client.read();
 result.setup.sources[0].files=[{...original,sha256:'e'.repeat(64),contentBase64:'eQ=='}];
 await client.saveDraft(result.setup);
 const parse=calls.filter(call=>call.url.endsWith('/point-table/parse')).map(call=>JSON.parse(call.options.body));
 assert.equal(parse.length,1);
 assert.equal(parse[0].channelId,'c1');assert.deepEqual(parse[0].configuration.points,[point]);
 assert.deepEqual(parse[0].configuration.mappings,cfg.mappings);
 assert.equal(parse[0].configuration.channels.length,1);
 const saved=JSON.parse(calls.find(call=>call.url.endsWith('/draft')).options.body).configuration;
 assert.deepEqual(saved.channels.find(c=>c.id==='c2'),second);
 assert.deepEqual(saved.points.find(p=>p.id==='p2'),otherPoint);
 assert.equal(saved.points.find(p=>p.id==='p1').name,'更新后的点');
 assert.deepEqual(saved.mappings,all.mappings);
});
