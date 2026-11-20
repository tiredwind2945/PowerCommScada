import {maximumAlarmRules} from '../alarms/capacity.mjs';
import {createRule,validateRule,numericKind,ruleSchemaVersion} from '../alarms/model.mjs';
import {validateHistoryPolicy} from '../../shared/point-ui/model.mjs';
import {canonical,templatePolicySourceKey,templatePolicyScope} from './template-policy-source.mjs';
export const TemplatePolicyPreviewMillis=120000;
const seals=new WeakMap();
export const templateAlarmKinds=snapshot=>snapshot.source.kinds.filter(kind=>kind!=='compound');
export const editableTemplateAlarm=(snapshot,record)=>!record.rule.inhibition&&templateAlarmKinds(snapshot).includes(record.rule.kind);
export function newTemplateAlarm(snapshot,id){
 return {...createRule(snapshot.projectId,snapshot.revisionId),projectId:snapshot.projectId,configRevision:snapshot.revisionId,
 ...Object.fromEntries(['pointId','bindingId','channelId','nodeId'].map(key=>[key,snapshot.source[key]])),ruleId:id,ruleVersion:'v1',
 kind:'',severity:'',guidance:'',schemaVersion:3,booleanValue:'',doublePointValue:'on'};
}
export function chooseTemplateAlarmKind(rule,kind){
 return {...rule,kind,schemaVersion:ruleSchemaVersion({...rule,kind}),booleanValue:kind==='booleanEquals'?'':true,
 doublePointValue:kind==='doublePointEquals'?'':'on',
 threshold:numericKind(kind)?'':0,hysteresis:0};
}
const freeze=value=>{if(value&&typeof value==='object'){Object.values(value).forEach(freeze);Object.freeze(value);}return value;};
function preview(snapshot,context,mode,before,after,expectedRowVersion,targetId,now){
 if(snapshot.scope!==templatePolicyScope(context)||!context.visible||!context.editable)throw new Error('当前设备或授权上下文不可编辑。');
 if(!Number.isFinite(now))throw new Error('无法建立预览有效期。');
 const value=freeze({mode,targetId,expectedRowVersion,revisionRowVersion:snapshot.revisionRowVersion,
  roleId:snapshot.role.roleId,equipmentId:snapshot.device.equipmentId,before:structuredClone(before),after:structuredClone(after)});
 seals.set(value,{scope:snapshot.scope,source:templatePolicySourceKey(snapshot),created:now,content:canonical(value)});
 return value;
}
export function previewTemplateAlarm(snapshot,rule,enabled,context,now=performance.now()){
 if(!templateAlarmKinds(snapshot).includes(rule.kind)||rule.inhibition||ruleSchemaVersion(rule)!==3||!rule.severity||typeof enabled!=='boolean')throw new Error('此入口只编辑有明确等级的普通状态、质量或数值规则。');
 for(const key of ['pointId','bindingId','channelId','nodeId'])if(rule[key]!==snapshot.source[key])throw new Error('告警来源与当前角色不匹配。');
 if(rule.projectId!==context.projectId||rule.configRevision!==context.revisionId)throw new Error('告警范围与工程草稿不匹配。');
 const errors=validateRule(rule);if(errors.length)throw new Error(errors[0]);
 if(rule.kind==='booleanEquals'&&rule.booleanValue!==snapshot.role.activeValue)throw new Error('告警触发原值与模板角色有效极性不同，请明确核对。');
 const old=snapshot.rules.find(item=>item.rule.ruleId===rule.ruleId);
 if(old&&!editableTemplateAlarm(snapshot,old))throw new Error('原规则含其他语义，请到告警配置页编辑。');
 if(!old&&snapshot.allRuleCount>=maximumAlarmRules)throw new Error('告警规则已达到10000条预算。');
 const before=old?{rule:old.rule,enabled:old.enabled}:null,after={rule,enabled};
 if(canonical(before)===canonical(after))throw new Error('告警策略没有变化。');
 return preview(snapshot,context,'alarm',before,after,old?.rowVersion||'0',rule.ruleId,now);
}
export const pointPolicyValue=point=>point?{id:point.id,name:point.name,type:point.type,unit:point.unit,inputs:structuredClone(point.inputs),historyPolicy:structuredClone(point.historyPolicy??null)}:null;
export function previewTemplateHistory(snapshot,policy,context,now=performance.now()){
 const error=validateHistoryPolicy(policy,snapshot.point.type);if(error)throw new Error(error);
 const before=pointPolicyValue(snapshot.point),after={...structuredClone(before),historyPolicy:structuredClone(policy)};
 if(canonical(before)===canonical(after))throw new Error('历史策略没有变化。');
 return preview(snapshot,context,'history',before,after,snapshot.point.rowVersion,snapshot.point.id,now);
}
export function assertTemplatePolicyPreview(value,snapshot,context,now=performance.now()){
 const seal=seals.get(value),elapsed=now-(seal?.created??NaN);
 if(!seal||!context.editable||!context.visible||seal.scope!==templatePolicyScope(context)||seal.source!==templatePolicySourceKey(snapshot)||
  !Number.isFinite(elapsed)||elapsed<0||elapsed>=TemplatePolicyPreviewMillis||seal.content!==canonical(value))throw new Error('策略预览已失效，请重新读取并预览。');
 return value;
}
