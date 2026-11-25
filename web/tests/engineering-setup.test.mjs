import {test} from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createSetupClient,emptySetup,readSetupFile} from '../features/project/setup-client.mjs';

test('partition publication capability is read only and bound to the current draft version',async()=>{
  let body={schemaVersion:'1',projectId:'p',revisionId:'r',nodeId:'n',revisionRowVersion:'3',bundlePreparationEnabled:false};
  const calls=[];const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async(url,options)=>{calls.push({url,options});return reply(body);}});
  assert.equal(await client.publicationCapability('r','n','3'),false);
  assert.match(calls[0].url,/draft-artifacts/);assert.notEqual(calls[0].options.method,'POST');
  body={...body,bundlePreparationEnabled:true};assert.equal(await client.publicationCapability('r','n','3'),true);
  body={...body,revisionRowVersion:'4'};await assert.rejects(client.publicationCapability('r','n','3'),/草稿已变化/);
  body={...body,revisionRowVersion:'3',bundlePreparationEnabled:'true'};await assert.rejects(client.publicationCapability('r','n','3'),/未能核验/);
});
const reply=(value,status=200)=>({ok:status===200,status,json:async()=>value});
test('file checks bind content and channel without a save receipt or publication',async()=>{
  const file={fileId:'file-1',sha256:'a'.repeat(64)};let result={schemaVersion:'1',projectId:'p',channelId:'c',fileId:file.fileId,sha256:file.sha256,valid:false,generationEligible:false,issueCount:1,issues:[{code:'ROW_WIDTH',message:'数据列数与表头不一致',row:12}],files:[],warnings:[]};
  const calls=[];const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async(url,options)=>{calls.push({url,body:JSON.parse(options.body),headers:options.headers});return reply(result);}});
  assert.equal((await client.checkPointFile({channelId:'c',file})).issues[0].row,12);
  assert.match(calls[0].url,/check-point-file/);assert.equal(calls[0].body.operationId,undefined);assert.equal(calls[0].headers['X-CSRF-Token'],'csrf');
  result={...result,sha256:'b'.repeat(64)};await assert.rejects(client.checkPointFile({channelId:'c',file}),/无法核验/);
  result={...result,sha256:file.sha256,valid:true};await assert.rejects(client.checkPointFile({channelId:'c',file}),/无法核验/);
  const stale=createSetupClient({projectId:'p',csrfToken:'csrf',isCurrent:()=>false,fetchImpl:()=>assert.fail('must not send')});await assert.rejects(stale.checkPointFile({channelId:'c',file}),/切换/);
});
const receipt={schemaVersion:'1',projectId:'p',revisionId:'r',operationId:'op-1',action:'save',setupRowVersion:'2',revisionRowVersion:'3'};
test('history switch is saved through the versioned engineering API without changing point policies',async()=>{
  const calls=[];const client=createSetupClient({projectId:'p',csrfToken:'csrf',makeId:()=> 'op-1',fetchImpl:async(url,options)=>{calls.push(JSON.parse(options.body));return reply(receipt);}});
  const setup=emptySetup('p','auxiliary');assert.equal(setup.historyRecordingEnabled,undefined);
  assert.equal(emptySetup('p','forward').historyRecordingEnabled,undefined);
  for(const enabled of [false,true])await client.save({revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1',setup:{...setup,historyRecordingEnabled:enabled}});
  assert.deepEqual(calls.map(call=>call.setup.historyRecordingEnabled),[false,true]);
  assert.ok(calls.every(call=>call.expectedRevisionRowVersion==='2'&&call.setup.historyPolicy===undefined));
});
test('engineering save carries project query, csrf and optimistic versions',async()=>{
  let call;const client=createSetupClient({projectId:'p',csrfToken:'csrf',makeId:()=> 'op-1',fetchImpl:async(url,options)=>{call={url,options};return reply(receipt);}});
  await client.save({revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1',setup:emptySetup('p')});
  assert.equal(call.url,'/api/v1/engineering/setup?projectId=p');assert.equal(call.options.headers['X-CSRF-Token'],'csrf');
  const body=JSON.parse(call.options.body);assert.equal(body.schemaVersion,'1');assert.equal(body.operationId,'op-1');assert.equal(body.expectedRevisionRowVersion,'2');assert.equal(body.setup.scheme,'auxiliary');
});
test('uncertain write is looked up by original operation ID without resubmission',async()=>{
  const calls=[];const client=createSetupClient({projectId:'p',csrfToken:'csrf',makeId:()=> 'op-1',fetchImpl:async(url,options)=>{calls.push({url,options});if(options.method==='POST')throw Error('connection lost');return reply(receipt);}});
  assert.equal((await client.save({revisionId:'r'})).operationId,'op-1');assert.equal(calls.length,2);assert.equal(calls.filter(c=>c.options.method==='POST').length,1);assert.ok(calls[1].url.includes('operationId=op-1'));
});
test('unknown commit remains uncertain and mismatched receipt cannot claim success',async()=>{
  const client=createSetupClient({projectId:'p',csrfToken:'csrf',makeId:()=> 'op-1',fetchImpl:async(url,options)=>options.method==='POST'?reply({...receipt,revisionId:'wrong'}):reply({message:'not found'},404)});
  await assert.rejects(client.save({revisionId:'r'}),error=>error.operationId==='op-1');
});
test('forbidden writes fail directly and stale session responses are discarded',async()=>{
  let calls=0;const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async()=>{calls++;return reply({message:'denied'},403);}});
  await assert.rejects(client.save({revisionId:'r'}),e=>e.status===403);assert.equal(calls,1);
  const stale=createSetupClient({projectId:'p',csrfToken:'csrf',isCurrent:()=>false,fetchImpl:async()=>{throw Error('must not send');}});await assert.rejects(stale.save({revisionId:'r'}),/切换/);
});
test('plan is bound to the exact revision and versions',async()=>{
  const fields={revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1'};
  const report={schemaVersion:'1',projectId:'p',revisionId:'r',revisionRowVersion:'2',setupRowVersion:'1',ready:false,issues:[],files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)};
  const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async()=>reply({...report,setupRowVersion:'2'})});await assert.rejects(client.plan(fields),/无法核验/);
});
test('automatic identity reviews are bound to the reported file and reject incomplete or duplicated evidence',async()=>{
  const fields={revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1'},key='auto-identity.'+'c'.repeat(64);
  const issue={code:'AUTO_IDENTITY_REVIEW',resolutionKey:key,fileId:'f',channelId:'c'};
  const change={pointId:'p1',sheetName:'遥信',row:2,oldName:'旧',currentName:'旧',newName:'新',oldUnit:'',currentUnit:'',newUnit:'',type:'single_point',ioa:1};
  const review={fileId:'f',channelId:'c',resolutionKey:key,pointCount:2,changes:[change]};
  let report={schemaVersion:'1',projectId:'p',revisionId:'r',revisionRowVersion:'2',setupRowVersion:'1',ready:false,issues:[issue],files:[],candidates:[],channels:[],identityReviews:[review],planSha256:'a'.repeat(64),planToken:'b'.repeat(64)};
  const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async()=>reply(report)});
  assert.equal((await client.plan(fields)).identityReviews[0].changes[0].newName,'新');
  report={...report,identityReviews:[{...review,changes:[change,change]}]};await assert.rejects(client.plan(fields),/无法核验/);
  report={...report,identityReviews:[review],issues:[]};await assert.rejects(client.plan(fields),/无法核验/);
});
test('upload keeps exact UTF8 bytes and rejects unsupported or oversized files',async()=>{
  globalThis.crypto ||= webcrypto;
  const raw=Buffer.from('测点名称,设备编码\n烟感,smoke01\n');const file={name:'消防.csv',size:raw.length,arrayBuffer:async()=>raw};
  const result=await readSetupFile(file);assert.deepEqual(Buffer.from(result.contentBase64,'base64'),raw);assert.equal(result.sha256.length,64);
  const textResult=await readSetupFile({...file,name:'消防.TXT'});assert.equal(textResult.format,'txt');assert.deepEqual(Buffer.from(textResult.contentBase64,'base64'),raw);
  const xlsBytes=Buffer.from([0xd0,0xcf,0x11,0xe0,0,1,2,255]);const xls=await readSetupFile({name:'data.XLS',size:xlsBytes.length,arrayBuffer:async()=>xlsBytes});
  assert.equal(xls.format,'xls');assert.deepEqual(Buffer.from(xls.contentBase64,'base64'),xlsBytes);
  await assert.rejects(readSetupFile({...file,name:'data.rcd'}),/支持/);await assert.rejects(readSetupFile({...file,size:2*1024*1024+1}),/2 MiB/);
});
test('large PDF uses bounded idempotent chunks and returns an ephemeral reference instead of a huge JSON body',async()=>{
 globalThis.crypto ||= webcrypto;
 const bytes=Buffer.concat([Buffer.from('%PDF-1.7\n'),Buffer.alloc(1024*1024+20,32),Buffer.from('\n%%EOF\n')]);const requests=[];let interrupted=false;
 const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async(url,options)=>{const body=JSON.parse(options.body);requests.push(body);if(!interrupted){interrupted=true;throw Error('lost reply');}const length=Buffer.from(body.contentBase64,'base64').length;return reply({schemaVersion:'1',projectId:'p',uploadId:body.uploadId,fileId:body.fileId,sha256:body.sha256,nextOffset:body.offset+length,complete:body.offset+length===body.totalBytes});}});
 const file={name:'plan.pdf',size:bytes.length,arrayBuffer:async()=>bytes};const result=await readSetupFile(file,true,{fileId:'pdf-1',uploadPdf:client.uploadPdf});
 assert.equal(result.fileId,'pdf-1');assert.ok(result.uploadId);assert.equal(result.contentBase64,undefined);assert.equal(requests.length,3);assert.deepEqual(requests[0],requests[1]);assert.ok(requests.every(r=>Buffer.from(r.contentBase64,'base64').length<=1024*1024));
});

const previewFields={revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1',page:1,limit:50,channelId:'',category:'',text:'',expectedPreviewSha256:''};
function previewResponse(){return {schemaVersion:'1',projectId:'p',revisionId:'r',revisionRowVersion:'2',setupRowVersion:'1',previewSha256:'a'.repeat(64),pageNumber:1,pageSize:50,totalCount:1,totalPages:1,filter:{channelId:'',category:'',text:''},rows:[{point:{schemaVersion:'1',projectId:'p',revisionId:'r',pointId:'point-1',name:'开关故障',type:'single_point',unit:'',rowVersion:'1',historyPolicy:null,stateSemantics:null,iec104Inputs:[{bindingId:'b',channelId:'c',ioa:1,typeId:1,enabled:true}]},candidate:{pointId:'point-1',plannedPoint:{name:'开关故障',type:'single_point',iec104Inputs:[{bindingId:'b',channelId:'c',ioa:1,typeId:1,enabled:true}]},stateDefaultCandidate:{origin:'default',category:'fault',ruleVersion:'rule-1',falseText:'正常',trueText:'故障',evidence:['故障']}}}]};}
test('state preview reads one bounded page with scope, CSRF and exact draft versions, without a write operation',async()=>{
 let call;const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async(url,options)=>{call={url,options};return reply(previewResponse());}});
 const page=await client.stateDefaultsPage(previewFields);assert.equal(page.rows[0].point.id,'point-1');assert.match(call.url,/engineering\/state-defaults\/page/);
 assert.equal(call.options.headers['X-CSRF-Token'],'csrf');assert.deepEqual(JSON.parse(call.options.body),{schemaVersion:'1',projectId:'p',...previewFields});
 assert.equal(JSON.parse(call.options.body).operationId,undefined);
});
test('state preview rejects altered scope, digest, totals, ordering, point identity and candidate evidence',async()=>{
 const invalid=[b=>b.revisionRowVersion='3',b=>b.setupRowVersion='2',b=>b.projectId='other',b=>b.filter.text='other',b=>b.totalCount=2,b=>b.totalPages=2,b=>b.pageNumber=2,b=>b.pageSize=100,b=>b.previewSha256='invalid',b=>b.rows[0].point.revisionId='other',b=>b.rows[0].point.stateSemantics={schemaVersion:1,falseText:'人工0',trueText:'人工1'},b=>b.rows[0].candidate.plannedPoint.iec104Inputs[0].enabled=false,b=>b.rows[0].candidate.stateDefaultCandidate.evidence=['x'.repeat(129)],b=>b.rows[0].candidate.stateDefaultCandidate.origin='manual',b=>{b.totalCount=2;b.rows.push(structuredClone(b.rows[0]));}];
 for(const mutate of invalid){const body=previewResponse();mutate(body);const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async()=>reply(body)});await assert.rejects(client.stateDefaultsPage(previewFields),e=>e.status===502);}
});
test('state preview supports 200000 candidates, last page and empty filtered results without reading other pages',async()=>{
 let calls=0;let body={...previewResponse(),pageNumber:4000,totalCount:200000,totalPages:4000};body.rows=Array.from({length:50},(_,i)=>{const row=structuredClone(body.rows[0]);row.point.pointId=row.candidate.pointId='point-'+String(199950+i).padStart(6,'0');return row;});
 const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:async()=>{calls++;return reply(body);}});
 assert.equal((await client.stateDefaultsPage({...previewFields,page:'last',expectedPreviewSha256:'a'.repeat(64)})).rows.length,50);assert.equal(calls,1);
 const over={...body,totalCount:200001,totalPages:4001,pageNumber:4001,rows:body.rows.slice(0,1)};body=over;
 await assert.rejects(client.stateDefaultsPage({...previewFields,page:'last',expectedPreviewSha256:'a'.repeat(64)}),e=>e.status===502);
 body={...body,totalCount:0,totalPages:1,pageNumber:1,rows:[],filter:{channelId:'c',category:'alarm',text:'none'}};
 assert.equal((await client.stateDefaultsPage({...previewFields,channelId:'c',category:'alarm',text:' none '})).totalCount,0);assert.equal(calls,3);
 body={...body,previewSha256:'b'.repeat(64)};await assert.rejects(client.stateDefaultsPage({...previewFields,channelId:'c',category:'alarm',text:'none',expectedPreviewSha256:'a'.repeat(64)}),e=>e.status===502);
});
test('state preview refuses invalid paging before sending and discards stale session replies',async()=>{
 const client=createSetupClient({projectId:'p',csrfToken:'csrf',fetchImpl:()=>assert.fail('must not send')});
 for(const patch of [{page:2},{page:'last'},{limit:101},{page:0},{expectedRevisionRowVersion:'0'},{category:'invalid'},{text:'\u0000'},{channelId:'bad id'}])await assert.rejects(client.stateDefaultsPage({...previewFields,...patch}),e=>e.status===400);
 const stale=createSetupClient({projectId:'p',csrfToken:'csrf',isCurrent:()=>false,fetchImpl:async()=>reply(previewResponse())});await assert.rejects(stale.stateDefaultsPage(previewFields),/切换/);
});

test('automatic plan declares its actual detail and never presents a compact blocked report',async()=>{
 const fields={revisionId:'r',expectedRevisionRowVersion:'2',expectedSetupRowVersion:'1',detail:'automatic'};let report={schemaVersion:'1',projectId:'p',revisionId:'r',revisionRowVersion:'2',setupRowVersion:'1',ready:true,issues:[],files:[],candidates:[],channels:[],planSha256:'a'.repeat(64),planToken:'b'.repeat(64),planDetail:'automatic'};
 const client=createSetupClient({projectId:'p',fetchImpl:async()=>reply(report)});assert.equal((await client.plan(fields)).planDetail,'automatic');report={...report,planDetail:'full',ready:false};assert.equal((await client.plan(fields)).planDetail,'full');
 for(const altered of [{...report,planDetail:'automatic'},{...report,planDetail:'invalid'},{...report,planDetail:undefined}]){report=altered;await assert.rejects(client.plan(fields),/无法核验/);}
});
