import test from 'node:test';
import assert from 'node:assert/strict';
import {templatePolicyReuseFixture} from '../../tests/fixtures/template-policy-reuse.mjs';
import {readTemplatePolicySource,templatePolicyPeers,canonical} from '../features/equipment/template-policy-source.mjs';
import {readTemplatePolicyReuseSource,reusableTemplateAlarms,previewTemplatePolicyReuse,assertTemplatePolicyReuse,saveTemplatePolicyReuse} from '../features/equipment/template-policy-reuse.mjs';
import {readTemplatePolicyPending} from '../features/equipment/template-policy-pending.mjs';
import {inspectTemplatePolicyPending} from '../features/equipment/template-policy-save.mjs';
const snapshots=async(f,roleId='alarm')=>{
 const target=await readTemplatePolicySource(f.context,f.device,roleId,f.state.version,undefined,f.clients);
 const source=await readTemplatePolicyReuseSource(f.context,target,f.sourceDevice.equipmentId,undefined,f.clients);return {source,target};
};
const selection={mode:'alarm',sourceRuleId:'source-alarm',newRuleId:'target-alarm',targetRuleId:''};

test('same-template peers use explicit saved versions and roles; exclude self, legacy, other templates and unmapped roles',()=>{
 const f=templatePolicyReuseFixture(),extra=structuredClone(f.sourceDevice);extra.equipmentId='invalid';delete extra.cardTemplate;
 f.state.directory.equipment.push(extra);assert.deepEqual(templatePolicyPeers(f.state.directory,f.device,'alarm'),[{equipmentId:'source-device',name:'已配置水浸设备'}]);
 extra.cardTemplate={...f.sourceDevice.cardTemplate,version:1};extra.category='aux.water.v1';assert.equal(templatePolicyPeers(f.state.directory,f.device,'alarm').length,1);
 assert.equal(templatePolicyPeers(f.state.directory,f.device,'other-role').length,0);
});
test('copy preview binds both devices and maps effective Boolean meaning onto explicit target polarity',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),before=canonical(f.state),review=previewTemplatePolicyReuse(source,target,selection,f.context);
 assert.equal(review.origin.sourceActiveValue,true);assert.equal(review.origin.targetActiveValue,false);assert.equal(review.origin.polarityChanged,true);
 assert.equal(review.plan.after.rule.booleanValue,false);assert.equal(review.plan.after.rule.pointId,'alarm-point');assert.equal(review.plan.after.rule.bindingId,'source-binding');assert.equal(review.plan.after.rule.ruleId,'target-alarm');assert.equal(review.plan.expectedRowVersion,'0');assert.equal(canonical(f.state),before);assert.ok(Object.isFrozen(review.origin.policy.rule));
});
test('history reuse copies policy only, preserving complete target metadata and all source data',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),review=previewTemplatePolicyReuse(source,target,{mode:'history'},f.context),p=review.plan;
 assert.deepEqual(p.after.historyPolicy,f.sourcePoint.historyPolicy);assert.equal(p.before.historyPolicy,null);assert.equal(p.after.id,f.state.point.id);assert.equal(p.after.name,f.state.point.name);assert.deepEqual(p.after.inputs,f.state.point.inputs);assert.notEqual(p.after.inputs[0].bindingId,f.sourcePoint.inputs[0].bindingId);
});
test('replacing an explicitly selected target rule preserves target ID and ruleVersion, other rules untouched',async()=>{
 const f=templatePolicyReuseFixture();const existing={...structuredClone(f.sourceRule),ruleId:'existing-target',ruleVersion:'target-v9',pointId:'alarm-point',bindingId:'source-binding',booleanValue:false,severity:'warning'};
 f.state.rules.push({rule:existing,enabled:false,rowVersion:'9007199254740993'});
 const {source,target}=await snapshots(f),review=previewTemplatePolicyReuse(source,target,{...selection,targetRuleId:existing.ruleId},f.context);
 assert.equal(review.plan.expectedRowVersion,'9007199254740993');assert.equal(review.plan.targetId,existing.ruleId);assert.equal(review.plan.after.rule.ruleVersion,'target-v9');assert.equal(review.plan.after.enabled,true);assert.equal(f.state.rules[1].rule.severity,'warning');
});
test('reuse refuses self, shared point, cross project/revision, template version/role/type/unit/source-semantics mismatch',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f);
 for(const mutate of [s=>s.device.equipmentId=target.device.equipmentId,s=>s.point.id=target.point.id,s=>s.projectId='other',s=>s.revisionId='other',s=>s.revisionRowVersion='6',s=>s.device.cardTemplate.version=1,s=>s.device.cardTemplate.templateId='smoke',s=>s.role.roleId='fault',s=>s.point.type='analog',s=>s.point.unit='V',s=>s.source.kinds=['qualityAbnormal']]){
  const s=structuredClone(source);mutate(s);assert.throws(()=>previewTemplatePolicyReuse(s,target,selection,f.context));
 }
});
test('only graded ordinary rules with exact actual source and correct source polarity are reusable',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f);
 for(const mutate of [r=>delete r.severity,r=>r.inhibition={ruleId:'gate'},r=>r.kind='compound',r=>r.nodeId='other',r=>r.bindingId='other',r=>r.booleanValue=false]){
  const s=structuredClone(source);mutate(s.rules[0].rule);assert.equal(reusableTemplateAlarms(s).length,0);assert.throws(()=>previewTemplatePolicyReuse(s,target,selection,f.context));
 }
});
test('unknown source rule, forged target selection or colliding local new rule ID never gets a candidate',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f);
 for(const patch of [{sourceRuleId:''},{sourceRuleId:'absent'},{targetRuleId:'source-alarm'},{newRuleId:''},{mode:'all'}])assert.throws(()=>previewTemplatePolicyReuse(source,target,{...selection,...patch},f.context));
 target.rules=[{rule:{...f.sourceRule,ruleId:'target-alarm'},enabled:true,rowVersion:'1'}];assert.throws(()=>previewTemplatePolicyReuse(source,target,selection,f.context),/已存在/);
});
test('existing equal target strategy and empty source history do not create duplicate rules or remove policies',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),first=previewTemplatePolicyReuse(source,target,selection,f.context);
 target.rules=[{rule:first.plan.after.rule,enabled:true,rowVersion:'1'}];
 assert.throws(()=>previewTemplatePolicyReuse(source,target,{...selection,newRuleId:'another'},f.context),/相同策略/);
 assert.throws(()=>previewTemplatePolicyReuse(source,target,{...selection,targetRuleId:'target-alarm'},f.context),/没有变化/);
 source.point.historyPolicy=null;assert.throws(()=>previewTemplatePolicyReuse(source,target,{mode:'history'},f.context),/不据此清除/);
});
test('history reuse of identical policy is a no-op and invalid copied policy is rejected',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f);target.point.historyPolicy=structuredClone(source.point.historyPolicy);assert.throws(()=>previewTemplatePolicyReuse(source,target,{mode:'history'},f.context),/没有变化/);
 source.point.historyPolicy.floatDeadband=1;assert.throws(()=>previewTemplatePolicyReuse(source,target,{mode:'history'},f.context));
});
test('numeric reuse preserves integer or float kind through valid level-role reads and target save',async()=>{
 for(const kind of ['integerHigh','analogHigh']){
  const f=templatePolicyReuseFixture();
  for(const d of [f.device,f.sourceDevice]){d.category='aux.level.v2';d.slots[0].allowedPointTypes=['analog'];d.slots[0].unit='m';d.cardTemplate={schemaVersion:1,templateId:'level',version:2,roles:[{roleId:'level',slotId:d.slots[0].slotId}]};}
  for(const point of [f.state.point,f.sourcePoint]){point.type='analog';point.unit='m';point.inputs[0].typeId=kind==='integerHigh'?11:13;}
  Object.assign(f.sourceRule,{kind,threshold:2.5,hysteresis:.5});
  const {source,target}=await snapshots(f,'level'),r=previewTemplatePolicyReuse(source,target,selection,f.context);
  assert.equal(r.plan.after.rule.kind,kind);assert.equal(r.plan.after.rule.threshold,2.5);assert.equal(r.plan.after.rule.hysteresis,.5);
  await saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage});assert.equal(f.state.writes[0].rule.kind,kind);assert.equal(f.state.writes[0].rule.pointId,f.state.point.id);
 }
});
test('disabled source alarm remains explicitly disabled in target candidate',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f);source.rules[0].enabled=false;assert.equal(previewTemplatePolicyReuse(source,target,selection,f.context).plan.after.enabled,false);
});
test('private reuse seal rejects cloned review, changed source strategy/device/channel or changed target',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context,100);
 assert.equal(assertTemplatePolicyReuse(r,source,target,f.context,101),r);assert.throws(()=>assertTemplatePolicyReuse(structuredClone(r),source,target,f.context,101));
 for(const mutate of [s=>s.rules[0].rule.severity='critical',s=>s.point.inputs[0].ioa++,s=>s.device.name='changed',s=>s.channel.settings.remoteAddress='127.0.0.2',s=>s.rules[0].rowVersion='5']){
  const s=structuredClone(source);mutate(s);assert.throws(()=>assertTemplatePolicyReuse(r,s,target,f.context,101));
 }
 const changed=structuredClone(target);changed.point.name='renamed';assert.throws(()=>assertTemplatePolicyReuse(r,source,changed,f.context,101));
});
test('reuse review cannot survive grant/actor/visibility/refresh changes or monotonic expiry/rollback',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context,100);
 for(const patch of [{epoch:2},{actorUserId:'other'},{visible:false},{editable:false},{refreshVersion:1}])assert.throws(()=>assertTemplatePolicyReuse(r,source,target,{...f.context,...patch},101));
 assert.throws(()=>assertTemplatePolicyReuse(r,source,target,f.context,120100));assert.throws(()=>assertTemplatePolicyReuse(r,source,target,f.context,99));
});
test('one reuse save rechecks source then target, submits target-only old CAS and preserves source/directory',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context),sourceBefore=canonical(f.state.rules[0]),directoryBefore=canonical(f.state.directory);
 const receipt=await saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage});assert.equal(receipt.revisionRowVersion,'6');assert.equal(f.state.writes.length,1);assert.equal(f.state.writes[0].expectedRev,'5');assert.equal(f.state.writes[0].rule.pointId,'alarm-point');assert.equal(f.state.writes[0].rule.booleanValue,false);
 assert.equal(canonical(f.state.rules.find(r=>r.rule.ruleId==='source-alarm')),sourceBefore);assert.equal(canonical(f.state.directory),directoryBefore);assert.equal(f.memory.size,0);
});
test('history reuse writes only target history, source policy and exact source row version remain unchanged',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,{mode:'history'},f.context),sourceBefore=canonical(f.sourcePoint);
 await saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage});assert.equal(canonical(f.sourcePoint),sourceBefore);assert.deepEqual(f.state.point.historyPolicy,f.sourcePoint.historyPolicy);assert.equal(f.state.point.rowVersion,'2');assert.equal(f.sourcePoint.rowVersion,'3');assert.equal(f.state.writes.length,1);
});
test('changed source common revision, role binding or policy content blocks saving and creates no pending reference',async()=>{
 for(const mutate of [f=>f.state.version='6',f=>f.sourceDevice.cardTemplate.roles[0].activeValue=false,f=>f.sourceDevice.pointBindings=[],f=>f.state.rules[0].rule.guidance='changed']){
  const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context);mutate(f);
  await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage}));assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
 }
});
test('target changed after source read is still caught by original pre-save target recheck',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context),base=f.clients.points.list;let calls=0;
 f.clients.points.list=async(...args)=>{if(++calls===2)f.state.point.name='concurrent-edit';return base(...args);};await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage}));assert.equal(f.state.writes.length,0);
});
for(const status of [401,403])test(`source permission denial ${status} cannot fall back to cached policy`,async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context);f.clients.points.list=async()=>{throw Object.assign(Error('denied'),{status});};
 await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage}),e=>e.status===status);assert.equal(f.state.writes.length,0);assert.equal(f.memory.size,0);
});
test('source removed, other-version source and absent role are refused on authorized directory read',async()=>{
 for(const mutate of [f=>f.state.directory.equipment.pop(),f=>{f.sourceDevice.category='aux.water.v1';f.sourceDevice.cardTemplate.version=1;},f=>f.sourceDevice.cardTemplate.roles=[]]){
  const f=templatePolicyReuseFixture(),{target}=await snapshots(f);mutate(f);await assert.rejects(readTemplatePolicyReuseSource(f.context,target,'source-device',undefined,f.clients));
 }
});
test('unknown committed reuse retains original target digest only and reconciles without source or resend',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context),save=f.clients.alarms.save;
 f.clients.alarms.save=async(...args)=>{await save(...args);throw Object.assign(Error('unknown'),{status:503});};
 await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage}),e=>!!e.pending);
 const reference=readTemplatePolicyPending(f.context,f.storage),stored=[...f.memory.values()][0];assert.equal(reference.targetId,'target-alarm');assert.ok(!stored.includes('按流程核对来源设备'));assert.ok(!stored.includes('source-device'));assert.ok(!stored.includes('source-alarm'));
 f.state.directory.equipment=[];f.state.rules=f.state.rules.filter(r=>r.rule.ruleId==='target-alarm');assert.equal((await inspectTemplatePolicyPending(reference,f.context,{clients:f.clients})).status,'confirmed');assert.equal(f.state.writes.length,1);
});
test('cancellation and unavailable storage prevent reuse writes',async()=>{
 const f=templatePolicyReuseFixture(),{source,target}=await snapshots(f),r=previewTemplatePolicyReuse(source,target,selection,f.context),c=new AbortController();c.abort();
 await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:f.storage,signal:c.signal}));
 await assert.rejects(saveTemplatePolicyReuse(r,source,target,f.context,{clients:f.clients,storage:{getItem(){throw Error('blocked');}}}));assert.equal(f.state.writes.length,0);
});
