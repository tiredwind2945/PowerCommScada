import test from 'node:test';
import assert from 'node:assert/strict';
import {templatePolicyFixture} from '../../tests/fixtures/template-policy.mjs';
import {readTemplatePolicySource,templatePolicyScope,canonical} from '../features/equipment/template-policy-source.mjs';
import {newTemplateAlarm,chooseTemplateAlarmKind,previewTemplateAlarm,previewTemplateHistory,assertTemplatePolicyPreview,pointPolicyValue} from '../features/equipment/template-policy-model.mjs';
import {templatePolicyReference,readTemplatePolicyPending,persistTemplatePolicyPending,clearTemplatePolicyPending,classifyTemplatePolicyPending} from '../features/equipment/template-policy-pending.mjs';
import {saveTemplatePolicy,inspectTemplatePolicyPending} from '../features/equipment/template-policy-save.mjs';
import {defaultHistoryPolicy} from '../shared/point-ui/model.mjs';
import {findRecord} from '../features/alarms/source.mjs';
const read=f=>readTemplatePolicySource(f.context,f.device,'alarm',f.state.version,undefined,f.clients);
const alarm=s=>({...chooseTemplateAlarmKind(newTemplateAlarm(s,'role-alarm'),'booleanEquals'),booleanValue:false,severity:'major',guidance:'先核对现场'});
const planFor=async f=>{const source=await read(f);return {source,plan:previewTemplateAlarm(source,alarm(source),true,f.context)};};

test('role policy source uses stable slot and source binding, explicit false polarity, common version and untouched identities',async()=>{
 const f=templatePolicyFixture(),before=canonical(f.state);const s=await read(f);
 assert.equal(s.role.activeValue,false);assert.equal(s.role.slotId,'alarm-slot');assert.equal(s.source.bindingId,'source-binding');assert.equal(s.source.pointId,'alarm-point');assert.equal(s.revisionRowVersion,'5');assert.equal(canonical(f.state),before);
});
test('source reads reject stale revisions, unbound roles and device changes before any policy write',async()=>{
 for(const mutate of [f=>f.clients.alarms.draft=async()=>({revisionRowVersion:'4',rules:[]}),f=>f.state.directory.equipment[0].pointBindings=[],f=>{f.device=structuredClone(f.device);f.device.name='陈旧设备';}]){
  const f=templatePolicyFixture();mutate(f);await assert.rejects(read(f));assert.equal(f.state.writes.length,0);
 }
});
test('source rejects multiple enabled inputs, wrong point type, disabled/output/unassigned/invalid channels',async()=>{
 for(const mutate of [f=>f.state.point.inputs.push({...f.state.point.inputs[0],bindingId:'another'}),f=>f.state.point.type='analog',f=>f.state.channel.enabled=false,f=>f.state.channel.roleLabel='转发',f=>f.state.channel.nodeId='unassigned',f=>f.state.channel.protocol='iec61850',f=>f.state.channel.settings.remoteAddress='']){
  const f=templatePolicyFixture();mutate(f);await assert.rejects(read(f));
 }
});
test('source detects changes during final equipment/alarm recheck',async()=>{
 const f=templatePolicyFixture(),base=f.clients.equipment.draft;let calls=0;f.clients.equipment.draft=async()=>{const r=await base();if(++calls===2)r.revisionRowVersion='6';return r;};await assert.rejects(read(f),/读取期间/);
});
test('bounded source scan rejects repeated cursors and exceeds forty pages without assuming missing',async()=>{
 let calls=0;await assert.rejects(findRecord(async()=>({revisionRowVersion:'5',points:[],nextAfterPointId:String(++calls).padStart(3,'0')}),'points','nextAfterPointId','absent','5'),/扫描上限/);assert.equal(calls,40);
 await assert.rejects(findRecord(async()=>({revisionRowVersion:'5',points:[],nextAfterPointId:''}),'points','nextAfterPointId','absent','5'),/分页异常/);
 assert.equal(await findRecord(async()=>({revisionRowVersion:'5',points:[],nextAfterPointId:null}),'points','nextAfterPointId','absent','5',undefined,true),null);
});
test('alarm preview requires explicit kind, severity, template polarity and exact actual source',async()=>{
 const f=templatePolicyFixture(),s=await read(f),valid=alarm(s);
 for(const patch of [{kind:''},{severity:''},{booleanValue:true},{channelId:'other'},{pointId:'other'},{activationDelayMillis:NaN},{schemaVersion:1}])assert.throws(()=>previewTemplateAlarm(s,{...valid,...patch},true,f.context));
 const p=previewTemplateAlarm(s,valid,true,f.context);assert.equal(p.expectedRowVersion,'0');assert.equal(p.after.rule.booleanValue,false);assert.equal(s.rules.length,0);assert.ok(Object.isFrozen(p.after.rule));
});
test('sealed policy preview rejects clone, source changes, epoch/actor/context changes and monotonic expiry',async()=>{
 const f=templatePolicyFixture(),s=await read(f),p=previewTemplateAlarm(s,alarm(s),true,f.context,100);
 assert.equal(assertTemplatePolicyPreview(p,s,f.context,119999),p);
 assert.throws(()=>assertTemplatePolicyPreview(p,s,f.context,120100));assert.throws(()=>assertTemplatePolicyPreview(p,s,f.context,99));assert.throws(()=>assertTemplatePolicyPreview(structuredClone(p),s,f.context,101));
 for(const patch of [{epoch:2},{actorUserId:'other'},{refreshVersion:1},{visible:false},{editable:false}])assert.throws(()=>assertTemplatePolicyPreview(p,s,{...f.context,...patch},101));
 const changed=structuredClone(s);changed.point.inputs[0].ioa++;assert.throws(()=>assertTemplatePolicyPreview(p,changed,f.context,101));
 const channelChanged=structuredClone(s);channelChanged.channel.settings.remoteAddress='127.0.0.2';assert.throws(()=>assertTemplatePolicyPreview(p,channelChanged,f.context,101));
});
test('existing alarm edit preserves rule ID/version and leaves unrelated/complex rules outside helper',async()=>{
 const f=templatePolicyFixture(),s=await read(f),rule=alarm(s);f.state.rules=[{rule,enabled:false,rowVersion:'9007199254740993'}];
 const source=await read(f),p=previewTemplateAlarm(source,{...rule,severity:'critical'},false,f.context);
 assert.equal(p.expectedRowVersion,'9007199254740993');assert.equal(p.before.enabled,false);assert.equal(p.after.rule.ruleVersion,rule.ruleVersion);
 assert.throws(()=>previewTemplateAlarm(source,rule,false,f.context),/没有变化/);
 assert.throws(()=>previewTemplateAlarm(source,{...rule,inhibition:{ruleId:'other'}},true,f.context));
});
test('integer-source roles require integer alarm kinds and explicit finite thresholds',async()=>{
 const f=templatePolicyFixture(),s=await read(f);s.source.kinds=['integerHigh','integerLow','qualityAbnormal'];s.role.activeValue=undefined;
 const candidate={...chooseTemplateAlarmKind(newTemplateAlarm(s,'integer-limit'),'integerHigh'),threshold:2.5,severity:'warning'};
 assert.equal(previewTemplateAlarm(s,candidate,true,f.context).after.rule.kind,'integerHigh');
 assert.throws(()=>previewTemplateAlarm(s,{...candidate,kind:'analogHigh'},true,f.context));
 assert.throws(()=>previewTemplateAlarm(s,{...candidate,threshold:''},true,f.context));
});
test('history preview changes policy only, supports explicit removal and rejects bad conditions/deadband',async()=>{
 const f=templatePolicyFixture(),s=await read(f),policy=defaultHistoryPolicy(),p=previewTemplateHistory(s,policy,f.context);
 const {historyPolicy,...after}=p.after,{historyPolicy:old,...before}=p.before;assert.deepEqual(after,before);assert.equal(historyPolicy.inputSource,'realtime');assert.equal(old,null);
 for(const bad of [{...policy,floatDeadband:1},{...policy,periodicMillis:0},{...policy,onValueChange:false,onQualityChange:false},{...policy,inputSource:'snapshot'}])assert.throws(()=>previewTemplateHistory(s,bad,f.context));
 s.point.historyPolicy=policy;assert.equal(previewTemplateHistory(s,null,f.context).after.historyPolicy,null);assert.throws(()=>previewTemplateHistory(s,policy,f.context),/没有变化/);
});
test('single alarm save rechecks sources and uses existing CAS action without directory writes',async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f);const r=await saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage});
 assert.equal(r.revisionRowVersion,'6');assert.equal(f.state.writes.length,1);assert.equal(f.state.writes[0].expectedRow,'0');assert.equal(f.state.writes[0].expectedRev,'5');assert.equal(readTemplatePolicyPending(f.context,f.storage),null);assert.equal(f.device.cardTemplate.version,2);
});
test('history save preserves input bindings/metadata and checks exact uint64 record version',async()=>{
 const f=templatePolicyFixture();f.state.point.rowVersion='9007199254740993';const source=await read(f),before=structuredClone(source.point),plan=previewTemplateHistory(source,defaultHistoryPolicy(),f.context);
 await saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage});const write=f.state.writes[0];assert.equal(write.editing,true);assert.equal(write.expectedRev,'5');assert.deepEqual(write.candidate.inputs,before.inputs);assert.equal(f.state.point.rowVersion,'9007199254740994');
 assert.deepEqual({...pointPolicyValue(f.state.point),historyPolicy:null},pointPolicyValue(before));
});
test('source revision changes and aborted requests prevent any write or pending reference',async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f);f.state.version='6';await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage}));assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
 const g=templatePolicyFixture(),p=await planFor(g),controller=new AbortController();controller.abort();await assert.rejects(saveTemplatePolicy(p.plan,p.source,g.context,{clients:g.clients,storage:g.storage,signal:controller.signal}));assert.equal(g.state.writes.length,0);
});
test('storage failure refuses submission; pending storage holds only scoped IDs, versions and hashes',async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f),storage={getItem(){throw Error('denied');}};
 await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage}),/待核验引用/);assert.equal(f.state.writes.length,0);
 const reference=await templatePolicyReference(f.context,plan);assert.equal(persistTemplatePolicyPending(f.context,reference,f.storage),true);assert.equal(persistTemplatePolicyPending(f.context,{...reference,targetId:'other'},f.storage),false);
 const text=[...f.memory.values()][0];assert.ok(!text.includes('先核对现场'));assert.ok(!text.includes('fixture'));assert.ok(!text.includes('source-binding'));assert.equal(readTemplatePolicyPending({...f.context,actorUserId:'other'},f.storage),null);
 clearTemplatePolicyPending(f.context,{...reference,targetId:'other'},f.storage);assert.equal(f.memory.size,1);clearTemplatePolicyPending(f.context,reference,f.storage);assert.equal(f.memory.size,0);
});
for(const status of [0,401,403,500,502])test(`uncertain save status ${status} retains reference and read-back never resends`,async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f),save=f.clients.alarms.save;f.clients.alarms.save=async(...args)=>{await save(...args);throw Object.assign(Error('unknown'),{status});};
 await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage}),e=>!!e.pending);
 const reference=readTemplatePolicyPending(f.context,f.storage);assert.ok(reference);
 // Role/device may subsequently change; reconciliation targets the original rule.
 f.state.directory.equipment=[];const result=await inspectTemplatePolicyPending(reference,f.context,{clients:f.clients});assert.equal(result.status,'confirmed');assert.equal(f.state.writes.length,1);
});
for(const status of [400,404,409,422])test(`definite rejection ${status} clears reference`,async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f);f.clients.alarms.save=async()=>{throw Object.assign(Error('rejected'),{status});};await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage}));assert.equal(f.memory.size,0);
});
test('malformed success remains unknown instead of claiming persistence',async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f);f.clients.alarms.save=async()=>({record:{...plan.after,rowVersion:'2'},revisionRowVersion:'6'});await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage}),e=>!!e.pending);assert.equal(f.memory.size,1);
});
test('read-back requires desired content AND exact next row version AND advanced revision',async()=>{
 const f=templatePolicyFixture(),{plan}=await planFor(f),r=await templatePolicyReference(f.context,plan);
 assert.equal(await classifyTemplatePolicyPending(r,'5',plan.after,'1'),'unknown');assert.equal(await classifyTemplatePolicyPending(r,'4',plan.after,'1'),'unknown');assert.equal(await classifyTemplatePolicyPending(r,'6',plan.after,'1'),'confirmed');
 assert.equal(await classifyTemplatePolicyPending(r,'7',plan.after,'2'),'advanced');assert.equal(await classifyTemplatePolicyPending(r,'6',null,'0'),'advanced');assert.equal(await classifyTemplatePolicyPending(r,'5',null,'0'),'unknown');
});
test('history read-back uses original point after remap and rejects concurrent revision movement',async()=>{
 const f=templatePolicyFixture(),source=await read(f),plan=previewTemplateHistory(source,defaultHistoryPolicy(),f.context),r=await templatePolicyReference(f.context,plan);
 await saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage});f.device.pointBindings=[];
 assert.equal((await inspectTemplatePolicyPending(r,f.context,{clients:f.clients})).status,'confirmed');
 const base=f.clients.equipment.draft;let n=0;f.clients.equipment.draft=async()=>{const v=await base();if(++n===2)v.revisionRowVersion='7';return v;};await assert.rejects(inspectTemplatePolicyPending(r,f.context,{clients:f.clients}),/版本已变化/);
 await assert.rejects(inspectTemplatePolicyPending(r,{...f.context,actorUserId:'other'},{clients:f.clients}),/不属于/);
});
test('scope changes do not merge actors or revision preview capabilities',()=>{
 const f=templatePolicyFixture();assert.notEqual(templatePolicyScope(f.context),templatePolicyScope({...f.context,revisionId:'other'}));
});
test('blocked sessionStorage getter fails closed without escaping the storage guard',async()=>{
 const f=templatePolicyFixture(),{plan}=await planFor(f),r=await templatePolicyReference(f.context,plan),original=Object.getOwnPropertyDescriptor(globalThis,'sessionStorage');
 try{Object.defineProperty(globalThis,'sessionStorage',{configurable:true,get(){throw Error('blocked');}});assert.equal(readTemplatePolicyPending(f.context),null);assert.equal(persistTemplatePolicyPending(f.context,r),false);assert.doesNotThrow(()=>clearTemplatePolicyPending(f.context,r));}
 finally{if(original)Object.defineProperty(globalThis,'sessionStorage',original);else delete globalThis.sessionStorage;}
});
test('read-back supports final uint64 versions without numeric rounding',async()=>{
 const f=templatePolicyFixture(),s=await read(f);s.revisionRowVersion='18446744073709551614';s.point.rowVersion='18446744073709551614';
 const p=previewTemplateHistory(s,defaultHistoryPolicy(),f.context),r=await templatePolicyReference(f.context,p);
 assert.equal(await classifyTemplatePolicyPending(r,'18446744073709551615',p.after,'18446744073709551615'),'confirmed');
});
test('cancellation after source recheck but before sending leaves no mutation',async()=>{
 const f=templatePolicyFixture(),{source,plan}=await planFor(f),controller=new AbortController(),base=f.clients.channels.list;
 f.clients.channels.list=async(...args)=>{const result=await base(...args);controller.abort();return result;};
 await assert.rejects(saveTemplatePolicy(plan,source,f.context,{clients:f.clients,storage:f.storage,signal:controller.signal}));assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
});
