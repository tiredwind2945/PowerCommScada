import test from 'node:test';
import assert from 'node:assert/strict';
import {createDirectory,createEquipment} from '../features/equipment/model.mjs';
import {appendProjectTemplateVersion,definitionFromEquipment,previewProjectTemplateAdoption} from '../features/equipment/project-templates.mjs';
import {prepareProjectTemplateBatch,executeProjectTemplateBatch} from '../features/equipment/project-template-batch.mjs';
import {readPendingEquipmentOperation} from '../features/equipment/pending.mjs';
async function fixture(shared=false){
 let directory=createDirectory('project');directory.stations=[{stationId:'station',name:'站',code:'',description:''}];
 directory.equipment=[1,2,3].map(i=>({...createEquipment('station'),equipmentId:`device-${i}`,name:`设备${i}`,slots:[{slotId:'state',name:'状态',allowedPointTypes:['single_point'],unit:'',required:false}],pointBindings:[{bindingId:`binding-${i}`,slotId:'state',pointId:shared?'point':`point-${i}`}]}));
 const definition={...definitionFromEquipment(directory.equipment[0]),roles:[{roleId:'position',slotId:'state',activeValue:true}],suggestions:[{slotId:'state',alarm:{kind:'booleanEquals',booleanValue:true,severity:'warning',guidance:'',activationDelayMillis:0,recoveryDelayMillis:0},history:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:'realtime'}}]};
 directory=await appendProjectTemplateVersion(directory,'template',definition);
 const context={actorUserId:'actor',projectId:'project',revisionId:'draft',editable:true,visible:true,epoch:1};
 const state={directory:structuredClone(directory),revision:'7',row:'2',writes:[],receipts:new Map()};
 const page={directory:structuredClone(directory),revisionRowVersion:state.revision,rowVersion:state.row};
 const points={list:async()=>({revisionRowVersion:'7',points:[...new Set(directory.equipment.map(d=>d.pointBindings[0].pointId))].map(id=>({id,rowVersion:'4',historyPolicy:null})),nextAfterPointId:''})};
 const memory=new Map(),storage={getItem:key=>memory.get(key)||null,setItem:(key,value)=>memory.set(key,value),removeItem:key=>memory.delete(key)};
 const client={draft:async()=>({directory:structuredClone(state.directory),revisionRowVersion:state.revision,rowVersion:state.row}),save:async(candidate,row,revision,id,_signal,applications)=>{
  assert.equal(revision,state.revision);assert.equal(row,state.row);assert.equal(new Set(applications.map(a=>a.equipmentId)).size,applications.length?1:0);
  state.directory=structuredClone(candidate);state.revision=String(BigInt(state.revision)+1n);state.row=String(BigInt(state.row)+1n);state.writes.push({candidate:structuredClone(candidate),id,applications});
  const receipt={operationId:id,revisionRowVersion:state.revision,directoryRowVersion:state.row};state.receipts.set(id,receipt);return receipt;
 },operation:async id=>state.receipts.get(id)};
 const plan=previewProjectTemplateAdoption(directory,directory.equipment.map(d=>d.equipmentId),'template',directory.projectTemplates.versions[0].versionId,'scope');
 const alarms={draft:async()=>({revisionRowVersion:'7',rules:[]})};
 const review=await prepareProjectTemplateBatch(plan,directory,context,page,{points,alarms,now:100});
 return {directory,context,state,client,page,points,plan,review,storage,memory};
}
const execute=(f,options={})=>executeProjectTemplateBatch(f.review,f.context,{client:f.client,storage:f.storage,now:()=>101,...options});
test('three independently atomic device+policy requests advance only confirmed own revisions',async()=>{
 const f=await fixture(),before=structuredClone(f.directory);assert.equal(f.state.writes.length,0);
 const result=await execute(f);assert.deepEqual(result.items.map(i=>i.status),['confirmed','confirmed','confirmed']);assert.equal(f.state.revision,'10');assert.equal(f.memory.size,0);
 assert.deepEqual(f.state.writes.map(w=>w.applications.length),[2,2,2]);assert.equal(f.state.writes[0].candidate.equipment[1].projectTemplate,undefined);assert.ok(f.state.writes[1].candidate.equipment[1].projectTemplate);
 assert.deepEqual(f.state.directory.equipment.map(d=>d.pointBindings),before.equipment.map(d=>d.pointBindings));
 await assert.rejects(()=>execute(f),/已经启动/);
});
test('the server may canonicalize object property order between independent commits',async()=>{
 const f=await fixture(),draft=f.client.draft;
 const sorted=value=>Array.isArray(value)?value.map(sorted):value&&typeof value==='object'?Object.fromEntries(Object.keys(value).sort().map(key=>[key,sorted(value[key])])):value;
 f.client.draft=async()=>sorted(await draft());
 const result=await execute(f);assert.deepEqual(result.items.map(i=>i.status),['confirmed','confirmed','confirmed']);assert.equal(f.state.writes.length,3);
});
for(const status of [409,422,403])test(`definitive ${status} stops after earlier durable success`,async()=>{
 const f=await fixture(),save=f.client.save;let count=0;f.client.save=async(...args)=>{if(++count===2)throw Object.assign(Error('rejected'),{status});return save(...args);};
 const result=await execute(f);assert.deepEqual(result.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(count,2);assert.equal(f.state.writes.length,1);assert.equal(f.memory.size,0);
});
test('lost second commit response retains its original ID; readback cannot submit the third device',async()=>{
 const f=await fixture(),save=f.client.save;let count=0;f.client.save=async(...args)=>{const receipt=await save(...args);if(++count===2)throw Object.assign(Error('lost response'),{status:503});return receipt;};
 const result=await execute(f);assert.deepEqual(result.items.map(i=>i.status),['confirmed','unknown','notSubmitted']);assert.equal(f.state.writes.length,2);
 const pending=readPendingEquipmentOperation(f.context,f.storage);assert.equal(pending.operationId,f.review.items[1].operationId);assert.equal((await f.client.operation(pending.operationId)).revisionRowVersion,'9');
 assert.equal(f.state.writes.length,2);await assert.rejects(()=>execute(f),/已经启动/);
});
test('an external directory change, cancel or expired preview causes zero later writes',async()=>{
 for(const kind of ['changed','cancelled','expired','scope']){
  const f=await fixture();let options={};if(kind==='changed')f.state.directory.equipment[0].name='并发改名';if(kind==='cancelled'){const c=new AbortController();c.abort();options.signal=c.signal;}if(kind==='expired')options.now=()=>120100;if(kind==='scope')options.stillCurrent=()=>false;
  try{const result=await execute(f,options);assert.equal(result.items[0].status,'rejected');}catch(error){assert.match(error.message,/失效/);}
  assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
 }
});
test('shared logical points install identical frozen advice once and never replace history',async()=>{
 const f=await fixture(true);assert.deepEqual(f.review.items.map(i=>i.applications.length),[2,0,0]);await execute(f);assert.ok(f.state.writes[0].applications.every(a=>a.replaceHistory===false));assert.equal(f.state.writes.length,3);
});
test('different slot advice for one shared logical point blocks the whole preview without writes',async()=>{
 const f=await fixture(true);let directory=structuredClone(f.directory);
 directory.equipment[1].slots[0].slotId='alternate';directory.equipment[1].pointBindings[0].slotId='alternate';
 const definition=structuredClone(directory.projectTemplates.versions[0].definition);
 definition.slots.push({...definition.slots[0],slotId:'alternate',name:'另一状态'});
 definition.suggestions.push({...structuredClone(definition.suggestions[0]),slotId:'alternate',alarm:{...definition.suggestions[0].alarm,booleanValue:false}});
 directory=await appendProjectTemplateVersion(directory,'conflicting-template',definition);
 const version=directory.projectTemplates.versions.at(-1),plan=previewProjectTemplateAdoption(directory,directory.equipment.map(d=>d.equipmentId),version.templateId,version.versionId,'scope');
 await assert.rejects(()=>prepareProjectTemplateBatch(plan,directory,f.context,{...f.page,directory},{points:f.points,alarms:{draft:async()=>({revisionRowVersion:'7',rules:[]})},now:100}),/共享点.*冲突/);
 assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
});
test('unsaved directories cannot be passed off as a saved batch baseline',async()=>{
 const f=await fixture();const edited=structuredClone(f.directory);edited.equipment[0].name='local';await assert.rejects(()=>prepareProjectTemplateBatch(f.plan,edited,f.context,f.page,{points:f.points}),/先保存/);assert.equal(f.state.writes.length,0);
});
