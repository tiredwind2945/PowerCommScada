import {templateIdentity} from './project-templates.mjs';
import {canonical,templatePolicyScope,templatePolicySourceKey,readTemplatePolicySource,templatePolicyClients} from './template-policy-source.mjs';
import {previewTemplateAlarm,previewTemplateHistory,assertTemplatePolicyPreview,editableTemplateAlarm} from './template-policy-model.mjs';
import {validateRule,ruleSchemaVersion} from '../alarms/model.mjs';
import {saveTemplatePolicy} from './template-policy-save.mjs';
const reviews=new WeakMap();
const sourceFields=['pointId','bindingId','channelId','nodeId'];
const freeze=v=>{if(v&&typeof v==='object'){Object.values(v).forEach(freeze);Object.freeze(v);}return v;};
function compatible(source,target,context){
 const scope=templatePolicyScope(context),a=templateIdentity(source.device),b=templateIdentity(target.device);
 if(!context.editable||!context.visible||[source,target].some(s=>s.scope!==scope||s.projectId!==context.projectId||s.revisionId!==context.revisionId)||source.revisionRowVersion!==target.revisionRowVersion)throw new Error('来源与目标不在当前同版本授权草稿，请重新读取。');
 if(source.device.equipmentId===target.device.equipmentId||source.point.id===target.point.id)throw new Error('源与目标不能是同一设备或共用同一逻辑点，请直接编辑原策略。');
 if(!a||!b||a.templateId!==b.templateId||a.version!==b.version||source.role.roleId!==target.role.roleId)throw new Error('仅可复用同模板版本的相同角色策略。');
 if(source.point.type!==target.point.type||source.point.unit!==target.point.unit||canonical(source.source.kinds)!==canonical(target.source.kinds))throw new Error('源与目标的点类型、单位或整数/浮点来源语义不同。');
}
export function reusableTemplateAlarms(source){
 return source.rules.filter(r=>editableTemplateAlarm(source,r)&&ruleSchemaVersion(r.rule)===3&&!validateRule(r.rule).length&&sourceFields.every(k=>r.rule[k]===source.source[k])&&(r.rule.kind!=='booleanEquals'||r.rule.booleanValue===source.role.activeValue));
}
export async function readTemplatePolicyReuseSource(context,target,equipmentId,signal,clients=templatePolicyClients(context)){
 signal?.throwIfAborted();
 const directory=await clients.equipment.draft(signal);signal?.throwIfAborted();
 if(directory.revisionRowVersion!==target.revisionRowVersion||canonical(directory.directory.equipment.find(d=>d.equipmentId===target.device.equipmentId))!==canonical(target.device))throw new Error('目标设备或草稿版本已变化，请重新读取角色策略。');
 const device=directory.directory.equipment.find(d=>d.equipmentId===equipmentId);
 if(!device)throw new Error('当前授权目录中没有所选来源设备。');
 const source=await readTemplatePolicySource(context,device,target.role.roleId,target.revisionRowVersion,signal,clients);
 compatible(source,target,context);return source;
}
const policySignature=(rule,enabled)=>canonical({enabled,rule:Object.fromEntries(Object.entries(rule).filter(([k])=>!['projectId','configRevision','ruleId','ruleVersion',...sourceFields].includes(k)))});
export function previewTemplatePolicyReuse(source,target,selection,context,now=performance.now()){
 compatible(source,target,context);
 let plan,sourceRule=null,polarityChanged=false;
 if(selection.mode==='alarm'){
  sourceRule=reusableTemplateAlarms(source).find(r=>r.rule.ruleId===selection.sourceRuleId);
  if(!sourceRule)throw new Error('请明确选择绑定正确、有等级且可复用的普通告警。');
  const existing=selection.targetRuleId?target.rules.find(r=>r.rule.ruleId===selection.targetRuleId):null;
  if(selection.targetRuleId&&(!existing||!editableTemplateAlarm(target,existing)||!sourceFields.every(k=>existing.rule[k]===target.source[k])))throw new Error('所选目标规则不属于当前角色的可编辑来源。');
  if(!existing&&target.rules.some(r=>r.rule.ruleId===selection.newRuleId))throw new Error('新规则ID已存在，请重新生成候选。');
  const candidate={...structuredClone(sourceRule.rule),projectId:target.projectId,configRevision:target.revisionId,
   ruleId:existing?.rule.ruleId||selection.newRuleId,ruleVersion:existing?.rule.ruleVersion||'v1',...Object.fromEntries(sourceFields.map(k=>[k,target.source[k]]))};
  if(candidate.kind==='booleanEquals'){candidate.booleanValue=target.role.activeValue;polarityChanged=candidate.booleanValue!==sourceRule.rule.booleanValue;}
  if(!existing&&target.rules.some(r=>policySignature(r.rule,r.enabled)===policySignature(candidate,sourceRule.enabled)))throw Object.assign(new Error('目标已存在相同策略，请核对原规则，不重复创建。'),{code:'POLICY_DUPLICATE'});
  plan=previewTemplateAlarm(target,candidate,sourceRule.enabled,context,now);
 }else if(selection.mode==='history'){
  if(!source.point.historyPolicy)throw new Error('来源未配置历史策略，不据此清除目标策略。');
  plan=previewTemplateHistory(target,source.point.historyPolicy,context,now);
 }else throw new Error('请选择单条告警或历史策略。');
 const origin={equipmentId:source.device.equipmentId,name:source.device.name,templateId:templateIdentity(source.device).templateId,templateVersion:templateIdentity(source.device).version,
  roleId:source.role.roleId,pointId:source.point.id,policyId:sourceRule?.rule.ruleId||source.point.id,
  sourceActiveValue:source.role.activeValue??null,targetActiveValue:target.role.activeValue??null,polarityChanged,
  policy:selection.mode==='alarm'?{rule:sourceRule.rule,enabled:sourceRule.enabled}:source.point.historyPolicy};
 const review=freeze({plan,origin:structuredClone(origin)});
 reviews.set(review,{source:templatePolicySourceKey(source),target:templatePolicySourceKey(target),scope:templatePolicyScope(context),content:canonical(review)});
 return review;
}
export function assertTemplatePolicyReuse(review,source,target,context,now=performance.now()){
 const seal=reviews.get(review);
 if(!seal||seal.source!==templatePolicySourceKey(source)||seal.target!==templatePolicySourceKey(target)||seal.scope!==templatePolicyScope(context)||seal.content!==canonical(review))throw new Error('复用预览已失效，请重新读取来源与目标。');
 compatible(source,target,context);assertTemplatePolicyPreview(review.plan,target,context,now);return review;
}
export async function saveTemplatePolicyReuse(review,source,target,context,{signal,clients=templatePolicyClients(context),...options}={}){
 assertTemplatePolicyReuse(review,source,target,context);signal?.throwIfAborted();
 const fresh=await readTemplatePolicyReuseSource(context,target,source.device.equipmentId,signal,clients);
 assertTemplatePolicyReuse(review,fresh,target,context);signal?.throwIfAborted();
 return saveTemplatePolicy(review.plan,target,context,{...options,signal,clients});
}
