import test from 'node:test';
import assert from 'node:assert/strict';
import {templatePolicyDistributionFixture} from '../../tests/fixtures/template-policy-distribution.mjs';
import {readTemplatePolicySource,canonical} from '../features/equipment/template-policy-source.mjs';
import {readTemplatePolicyDistributionTargets,previewTemplatePolicyDistribution,assertTemplatePolicyDistribution,executeTemplatePolicyDistribution} from '../features/equipment/template-policy-distribution.mjs';
import {previewTemplatePolicyReuse} from '../features/equipment/template-policy-reuse.mjs';
import {inspectTemplatePolicyPending} from '../features/equipment/template-policy-save.mjs';
import {readTemplatePolicyPending} from '../features/equipment/template-policy-pending.mjs';
const alarm={mode:'alarm',sourceRuleId:'source-alarm'};
const prepare=async(f,selection=alarm,now)=>{
 const source=await readTemplatePolicySource(f.context,f.sourceDevice,'alarm',f.state.version,undefined,f.clients);
 const targets=await readTemplatePolicyDistributionTargets(source,f.choices,f.context,{clients:f.clients});
 return {source,targets,review:previewTemplatePolicyDistribution(source,targets,f.choices,selection,f.context,now)};
};
const run=(f,review,options={})=>executeTemplatePolicyDistribution(review,f.context,{clients:f.clients,storage:f.storage,...options});
test('distribution freezes full ordered preview with distinct target IDs, actual bindings and explicit polarity before any write',async()=>{
 const f=templatePolicyDistributionFixture(),before=canonical(f.state),{review}=await prepare(f);
 assert.equal(review.items.length,3);assert.deepEqual(review.items.map(i=>i.plan.targetId),['distributed-1','distributed-2','distributed-3']);assert.ok(review.items.every(i=>i.plan.after.rule.booleanValue===false));assert.equal(review.items[1].plan.after.rule.bindingId,'target-input-2');assert.ok(Object.isFrozen(review.items[0].plan.after));assert.equal(canonical(f.state),before);
});
test('bounded target reader rejects zero, more than ten, duplicate choices and unspecified history handling',async()=>{
 const f=templatePolicyDistributionFixture(),{source}=await prepare(f);
 for(const c of [[],Array(11).fill(f.choices[0]),[f.choices[0],f.choices[0]],[{equipmentId:'water'}]])await assert.rejects(readTemplatePolicyDistributionTargets(source,c,f.context,{clients:f.clients}));assert.equal(f.state.writes.length,0);
});
test('target role/type/version gaps and shared logical points reject the whole preflight',async()=>{
 const f=templatePolicyDistributionFixture();f.extra[1].type='analog';await assert.rejects(prepare(f));assert.equal(f.state.writes.length,0);
 const g=templatePolicyDistributionFixture(),p=await prepare(g);p.targets[1].point.id=p.targets[0].point.id;assert.throws(()=>previewTemplatePolicyDistribution(p.source,p.targets,g.choices,alarm,g.context),/共用逻辑点/);
});
test('three independent alarm saves advance only known own revisions and counts; source and directory remain untouched',async()=>{
 const f=templatePolicyDistributionFixture(),beforeSource=canonical(f.state.rules[0]),beforeDirectory=canonical(f.state.directory),{review}=await prepare(f),r=await run(f,review);
 assert.deepEqual(r.items.map(i=>i.status),['confirmed','confirmed','confirmed']);assert.equal(r.revisionRowVersion,'8');assert.deepEqual(f.state.writes.map(w=>w.expectedRev),['5','6','7']);assert.equal(f.state.rules.length,4);assert.equal(canonical(f.state.rules[0]),beforeSource);assert.equal(canonical(f.state.directory),beforeDirectory);assert.equal(f.memory.size,0);
});
test('history defaults to preserving existing target policy and permits only explicitly chosen replacements',async()=>{
 const f=templatePolicyDistributionFixture();f.state.point.historyPolicy={...f.sourcePoint.historyPolicy,periodicMillis:2000};f.extra[0].historyPolicy={...f.sourcePoint.historyPolicy,periodicMillis:3000};f.choices[1].replaceHistory=true;
 const originalInputs=f.allPoints().map(p=>canonical(p.inputs)),{review}=await prepare(f,{mode:'history'}),r=await run(f,review);
 assert.deepEqual(r.items.map(i=>i.status),['skipped','confirmed','confirmed']);assert.equal(f.state.point.historyPolicy.periodicMillis,2000);assert.equal(f.extra[0].historyPolicy.periodicMillis,1000);assert.equal(f.extra[1].historyPolicy.periodicMillis,1000);assert.equal(f.sourcePoint.rowVersion,'3');assert.deepEqual(f.allPoints().map(p=>canonical(p.inputs)),originalInputs);assert.equal(f.state.writes.length,2);
});
test('identical alarms skip without allocating another rule or advancing revision',async()=>{
 const f=templatePolicyDistributionFixture(),p=await prepare(f),first=previewTemplatePolicyReuse(p.source,p.targets[0],{...alarm,newRuleId:'existing'},f.context);
 f.state.rules.push({rule:first.plan.after.rule,enabled:true,rowVersion:'1'});const {review}=await prepare(f),r=await run(f,review);assert.deepEqual(r.items.map(i=>i.status),['skipped','confirmed','confirmed']);assert.equal(r.revisionRowVersion,'7');assert.equal(f.state.rules.length,4);
});
test('all matching histories are a read-only skipped batch and empty source cannot clear targets',async()=>{
 const f=templatePolicyDistributionFixture();for(const p of f.allPoints())p.historyPolicy=structuredClone(f.sourcePoint.historyPolicy);
 const {review}=await prepare(f,{mode:'history'}),r=await run(f,review);assert.ok(r.items.every(i=>i.status==='skipped'));assert.equal(r.revisionRowVersion,'5');assert.equal(f.state.writes.length,0);
 f.sourcePoint.historyPolicy=null;await assert.rejects(prepare(f,{mode:'history'}));assert.equal(f.state.writes.length,0);
});
test('aggregate rule budget refuses the entire batch even if an individual first target fits',async()=>{
 const f=templatePolicyDistributionFixture(),{source,targets}=await prepare(f);source.allRuleCount=9999;targets.forEach(t=>t.allRuleCount=9999);assert.throws(()=>previewTemplatePolicyDistribution(source,targets,f.choices,alarm,f.context),/整批新增/);assert.equal(f.state.writes.length,0);
});
test('preserved history items still validate target semantics rather than hiding incompatible inputs',async()=>{
 const f=templatePolicyDistributionFixture(),{source,targets}=await prepare(f);targets[0].point.historyPolicy=structuredClone(source.point.historyPolicy);targets[0].point.unit='V';assert.throws(()=>previewTemplatePolicyDistribution(source,targets,f.choices,{mode:'history'},f.context));
});
test('private batch capability rejects clones, actor/grant changes, hidden contexts, expiry and clock rollback',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f,alarm,100);
 assert.throws(()=>assertTemplatePolicyDistribution(structuredClone(review),f.context,101));assert.equal(assertTemplatePolicyDistribution(review,f.context,101),review);
 for(const patch of [{epoch:2},{actorUserId:'another'},{visible:false},{editable:false},{refreshVersion:3}])assert.throws(()=>assertTemplatePolicyDistribution(review,{...f.context,...patch},101));assert.throws(()=>assertTemplatePolicyDistribution(review,f.context,120100));assert.throws(()=>assertTemplatePolicyDistribution(review,f.context,99));
});
test('same fixed batch cannot be started twice or concurrently',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),first=run(f,review);await assert.rejects(run(f,review),/已启动/);await first;await assert.rejects(run(f,review),/已启动/);assert.equal(f.state.writes.length,3);
});
for(const status of [400,409,422])test(`first definitive failure ${status} retains earlier success and never submits later targets`,async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),base=f.clients.alarms.save;let calls=0;f.clients.alarms.save=async(...args)=>{if(++calls===2)throw Object.assign(Error('rejected'),{status});return base(...args);};
 const r=await run(f,review);assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(r.revisionRowVersion,'6');assert.equal(f.state.writes.length,1);assert.equal(calls,2);assert.equal(f.memory.size,0);
});
test('committed but unknown second target leaves precise pending reference; read-back never resumes third target',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),base=f.clients.alarms.save;let calls=0;f.clients.alarms.save=async(...args)=>{const r=await base(...args);if(++calls===2)throw Object.assign(Error('lost response'),{status:503});return r;};
 const r=await run(f,review);assert.deepEqual(r.items.map(i=>i.status),['confirmed','unknown','notSubmitted']);assert.equal(r.revisionRowVersion,'6');assert.equal(f.state.version,'7');const ref=readTemplatePolicyPending(f.context,f.storage);assert.equal(ref.targetId,'distributed-2');assert.equal(ref.expectedRevision,'6');assert.equal(ref.expectedRowVersion,'0');
 f.state.directory.equipment=[];assert.equal((await inspectTemplatePolicyPending(ref,f.context,{clients:f.clients})).status,'confirmed');assert.equal(f.state.writes.length,2);await assert.rejects(run(f,review),/已启动/);
});
test('uncommitted unknown target remains unknown until external revision advance, without automatic retry',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),base=f.clients.alarms.save;let calls=0;f.clients.alarms.save=async(...args)=>{if(++calls===2)throw Object.assign(Error('network'),{status:0});return base(...args);};
 const r=await run(f,review);assert.equal(r.items[1].status,'unknown');const ref=r.pending;assert.equal((await inspectTemplatePolicyPending(ref,f.context,{clients:f.clients})).status,'unknown');f.state.version='7';assert.equal((await inspectTemplatePolicyPending(ref,f.context,{clients:f.clients})).status,'advanced');assert.equal(calls,2);assert.equal(f.state.writes.length,1);
});
test('external revision between targets is not mistaken for a known own save',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f);let changed=false;const r=await run(f,review,{onProgress:r=>{if(!changed&&r.items[0].status==='confirmed'){changed=true;f.state.version='7';}}});assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(f.state.writes.length,1);
});
test('same-version source, target or visible-count changes also stop the remaining batch',async()=>{
 for(const change of [f=>f.sourceRule.guidance='changed',f=>f.extra[0].name='changed',f=>f.state.rules.push({rule:{...f.sourceRule,ruleId:'external'},enabled:true,rowVersion:'1'})]){
  const f=templatePolicyDistributionFixture(),{review}=await prepare(f);let changed=false;const r=await run(f,review,{onProgress:r=>{if(!changed&&r.items[0].status==='confirmed'){changed=true;change(f);}}});assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(f.state.writes.length,1);
 }
});
test('source read revocation between targets never uses a cached source to continue',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f);const r=await run(f,review,{onProgress:r=>{if(r.items[0].status==='confirmed')f.clients.points.list=async()=>{throw Object.assign(Error('revoked'),{status:403});};}});assert.equal(r.error.status,403);assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(f.memory.size,0);assert.equal(f.state.writes.length,1);
});
test('cancellation after a successful target preserves that target and stops later writes',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),controller=new AbortController();const r=await run(f,review,{signal:controller.signal,onProgress:r=>{if(r.items[0].status==='confirmed')controller.abort();}});assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(f.state.writes.length,1);
});
test('own per-target preview rebuild cannot extend the original batch monotonic deadline',async()=>{
 const f=templatePolicyDistributionFixture(),original=globalThis.performance;let now=100;
 try{Object.defineProperty(globalThis,'performance',{configurable:true,value:{now:()=>now}});const {review}=await prepare(f);const r=await run(f,review,{onProgress:r=>{if(r.items[0].status==='confirmed')now=120100;}});assert.deepEqual(r.items.map(i=>i.status),['confirmed','rejected','notSubmitted']);assert.equal(f.state.writes.length,1);}
 finally{Object.defineProperty(globalThis,'performance',{configurable:true,value:original});}
});
test('UI observer failures do not misclassify a committed target or cause a retry',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),r=await run(f,review,{onProgress(){throw Error('render');},onPending(){throw Error('render');}});assert.ok(r.items.every(i=>i.status==='confirmed'));assert.equal(f.state.writes.length,3);assert.equal(f.memory.size,0);
});
test('unavailable pending storage refuses the first write and leaves all subsequent targets unsubmitted',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),r=await run(f,review,{storage:{getItem(){throw Error('blocked');}}});assert.deepEqual(r.items.map(i=>i.status),['rejected','notSubmitted','notSubmitted']);assert.equal(f.state.writes.length,0);
});
test('all new rule IDs are unique and cannot reuse an already-read source rule ID',async()=>{
 const f=templatePolicyDistributionFixture(),{source,targets}=await prepare(f);
 for(const choices of [f.choices.map(c=>({...c,newRuleId:'same-id'})),f.choices.map((c,i)=>({...c,newRuleId:i===0?'source-alarm':c.newRuleId}))])assert.throws(()=>previewTemplatePolicyDistribution(source,targets,choices,alarm,f.context),/新规则ID/);assert.equal(f.state.writes.length,0);
});
test('a new batch cannot replace an older unresolved target reference',async()=>{
 const f=templatePolicyDistributionFixture(),{review}=await prepare(f),base=f.clients.alarms.save;f.clients.alarms.save=async(...args)=>{const result=await base(...args);throw Object.assign(Error('unknown'),{status:503});};
 const first=await run(f,review),pending=readTemplatePolicyPending(f.context,f.storage);assert.equal(first.items[0].status,'unknown');f.clients.alarms.save=base;
 f.choices=f.choices.map(c=>({...c,newRuleId:'retry-'+c.newRuleId}));const fresh=await prepare(f),next=await run(f,fresh.review);assert.equal(next.items[0].status,'skipped');assert.equal(next.items[1].status,'rejected');assert.deepEqual(readTemplatePolicyPending(f.context,f.storage),pending);assert.equal(f.state.writes.length,1);
});
