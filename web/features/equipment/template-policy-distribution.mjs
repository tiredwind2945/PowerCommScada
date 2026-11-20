import {maximumAlarmRules} from '../alarms/capacity.mjs';
import {canonical,templatePolicyScope,templatePolicySourceKey,readTemplatePolicySource,templatePolicyClients} from './template-policy-source.mjs';
import {previewTemplatePolicyReuse,readTemplatePolicyReuseSource,saveTemplatePolicyReuse} from './template-policy-reuse.mjs';
import {TemplatePolicyPreviewMillis} from './template-policy-model.mjs';
export const MaximumPolicyDistributionTargets=10;
const seals=new WeakMap();
const freeze=v=>{if(v&&typeof v==='object'){Object.values(v).forEach(freeze);Object.freeze(v);}return v;};
const observe=(fn,value)=>{try{fn?.(structuredClone(value));}catch{/* UI observers cannot change the persistence result. */}};
export async function readTemplatePolicyDistributionTargets(source,choices,context,{signal,clients=templatePolicyClients(context)}={}){
 if(!Array.isArray(choices)||!choices.length||choices.length>MaximumPolicyDistributionTargets||new Set(choices.map(c=>c.equipmentId)).size!==choices.length)throw new Error('请选择1～10台不同目标设备。');
 const targets=[];
 for(const choice of choices){
  if(typeof choice.replaceHistory!=='boolean')throw new Error('请明确每个目标已有历史策略的处理方式。');
  signal?.throwIfAborted();targets.push(await readTemplatePolicyReuseSource(context,source,choice.equipmentId,signal,clients));
 }
 return targets;
}
export function previewTemplatePolicyDistribution(source,targets,choices,selection,context,now=performance.now()){
 if(!Array.isArray(targets)||!Array.isArray(choices)||!targets.length||targets.length>MaximumPolicyDistributionTargets||choices.length!==targets.length||new Set(targets.map(t=>t.device.equipmentId)).size!==targets.length||new Set([source.point.id,...targets.map(t=>t.point.id)]).size!==targets.length+1)throw new Error('批次需1～10台不同设备，来源和各目标不得共用逻辑点。');
 if(!Number.isFinite(now)||source.scope!==templatePolicyScope(context)||!context.editable||!context.visible)throw new Error('当前上下文不可建立分发预览。');
 if(!['alarm','history'].includes(selection.mode))throw new Error('本轮只能选择一种单条策略。');
 let added=0;
 const items=targets.map((target,index)=>{
  const choice=choices[index];
  if(choice.equipmentId!==target.device.equipmentId||typeof choice.replaceHistory!=='boolean')throw new Error('目标清单与预览顺序或历史处理不一致。');
  const request={mode:selection.mode,sourceRuleId:selection.sourceRuleId,targetRuleId:'',newRuleId:choice.newRuleId};
  // Validate even preserved items through the same compatibility path.
  let review,reason='';
  if(selection.mode==='history'&&source.point.historyPolicy&&target.point.historyPolicy){
   if(canonical(source.point.historyPolicy)===canonical(target.point.historyPolicy))reason='目标已有相同历史策略';
   else if(!choice.replaceHistory)reason='保持目标已有历史策略';
  }
  if(reason){
   // Validate source and target semantics even when preserving an existing policy.
   previewTemplatePolicyReuse(source,{...target,point:{...target.point,historyPolicy:null}},request,context,now);
  }else try{review=previewTemplatePolicyReuse(source,target,request,context,now);}
  catch(error){if(error.code==='POLICY_DUPLICATE')reason='目标已有相同告警策略';else throw error;}
  if(!reason&&selection.mode==='alarm')added++;
  return {equipmentId:target.device.equipmentId,name:target.device.name,status:reason?'skipped':'ready',reason,replaceHistory:choice.replaceHistory,
   selection:request,plan:reason?null:review.plan,origin:reason?null:review.origin};
 });
 if(source.allRuleCount+added>maximumAlarmRules)throw new Error('整批新增告警将超过10000条预算，请缩小目标范围。');
 if(selection.mode==='alarm'){
  const ids=items.filter(i=>i.status==='ready').map(i=>i.plan.targetId),known=[...source.rules,...targets.flatMap(t=>t.rules)].map(r=>r.rule.ruleId);
  if(new Set(ids).size!==ids.length||ids.some(id=>known.includes(id)))throw new Error('新规则ID重复或已在已读取策略中存在，请重新生成整批预览。');
 }
 const value=freeze({mode:selection.mode,revisionRowVersion:source.revisionRowVersion,sourceEquipmentId:source.device.equipmentId,sourceName:source.device.name,roleId:source.role.roleId,items});
 seals.set(value,{scope:templatePolicyScope(context),created:now,content:canonical(value),source:structuredClone(source),targets:structuredClone(targets),started:false});
 return value;
}
function sealFor(review,context,now){
 const seal=seals.get(review),elapsed=now-(seal?.created??NaN);
 if(!seal||!context.editable||!context.visible||seal.scope!==templatePolicyScope(context)||seal.content!==canonical(review)||!Number.isFinite(elapsed)||elapsed<0||elapsed>=TemplatePolicyPreviewMillis)throw new Error('整批策略预览已失效，请重新读取并预览。');
 return seal;
}
export function assertTemplatePolicyDistribution(review,context,now=performance.now()){
 const seal=sealFor(review,context,now);if(seal.started)throw new Error('本批次已启动，请核对结果后重新建立清单。');return review;
}
const advanced=(snapshot,revision,added)=>({...structuredClone(snapshot),revisionRowVersion:revision,allRuleCount:snapshot.allRuleCount+added});
export async function executeTemplatePolicyDistribution(review,context,{signal,clients=templatePolicyClients(context),storage,onProgress,onPending}={}){
 assertTemplatePolicyDistribution(review,context);const seal=seals.get(review);seal.started=true;
 const report={mode:review.mode,revisionRowVersion:review.revisionRowVersion,pending:null,error:null,
  items:review.items.map(i=>({equipmentId:i.equipmentId,name:i.name,targetId:i.plan?.targetId||'',status:i.status==='skipped'?'skipped':'notSubmitted',message:i.reason}))};
 let version=review.revisionRowVersion,added=0;
 observe(onProgress,report);
 for(let i=0;i<review.items.length;i++){
  const item=review.items[i];if(item.status==='skipped')continue;
  try{
   sealFor(review,context,performance.now());signal?.throwIfAborted();
   const expectedSource=advanced(seal.source,version,added),expectedTarget=advanced(seal.targets[i],version,added);
   const source=await readTemplatePolicySource(context,expectedSource.device,review.roleId,version,signal,clients);
   if(templatePolicySourceKey(source)!==templatePolicySourceKey(expectedSource))throw new Error('来源内容或可见策略范围已变化，停止后续提交。');
   const target=await readTemplatePolicyReuseSource(context,source,item.equipmentId,signal,clients);
   if(templatePolicySourceKey(target)!==templatePolicySourceKey(expectedTarget))throw new Error('目标内容或可见策略范围已变化，停止后续提交。');
   sealFor(review,context,performance.now());
   const current=previewTemplatePolicyReuse(source,target,item.selection,context,seal.created);
   const receipt=await saveTemplatePolicyReuse(current,source,target,context,{signal,clients,storage,onPending:r=>observe(onPending,r)});
   version=receipt.revisionRowVersion;if(review.mode==='alarm')added++;
   report.revisionRowVersion=version;report.items[i].status='confirmed';report.items[i].message='本条草稿已保存';
   observe(onProgress,report);
  }catch(error){
   report.items[i].status=error.pending?'unknown':'rejected';report.items[i].message=error.message;
   report.pending=error.pending||null;report.error={message:error.message,status:error.status||0};break;
  }
 }
 observe(onProgress,report);return report;
}
