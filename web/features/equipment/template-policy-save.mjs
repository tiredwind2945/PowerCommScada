import {readTemplatePolicySource,templatePolicyClients,canonical} from './template-policy-source.mjs';
import {assertTemplatePolicyPreview,pointPolicyValue} from './template-policy-model.mjs';
import {templatePolicyReference,persistTemplatePolicyPending,clearTemplatePolicyPending,classifyTemplatePolicyPending} from './template-policy-pending.mjs';
import {findRecord} from '../alarms/source.mjs';

export async function saveTemplatePolicy(plan,snapshot,context,{signal,clients=templatePolicyClients(context),storage,onPending=()=>{}}={}){
 assertTemplatePolicyPreview(plan,snapshot,context);
 signal?.throwIfAborted();
 const fresh=await readTemplatePolicySource(context,snapshot.device,plan.roleId,plan.revisionRowVersion,signal,clients);
 assertTemplatePolicyPreview(plan,fresh,context);
 const reference=await templatePolicyReference(context,plan);
 signal?.throwIfAborted();assertTemplatePolicyPreview(plan,fresh,context);
 if(!persistTemplatePolicyPending(context,reference,storage))throw new Error('无法保留待核验引用，或本工程已有结果未知的策略保存。');
 onPending(reference);
 let sent=false;
 try{
  signal?.throwIfAborted();sent=true;
  const expected=String(BigInt(plan.expectedRowVersion)+1n),revision=String(BigInt(plan.revisionRowVersion)+1n);
  if(plan.mode==='alarm'){
   const result=await clients.alarms.save(plan.after.rule,plan.after.enabled,plan.expectedRowVersion,plan.revisionRowVersion,signal);
   if(result.record.rowVersion!==expected||result.revisionRowVersion!==revision||canonical({rule:result.record.rule,enabled:result.record.enabled})!==canonical(plan.after))throw new Error('保存返回内容不匹配，必须核对原目标。');
  }else{
   const candidate={...structuredClone(fresh.point),historyPolicy:structuredClone(plan.after.historyPolicy)};
   const result=await clients.points.save(context.revisionId,plan.revisionRowVersion,candidate,true,signal);
   if(result.rowVersion!==expected||canonical(pointPolicyValue(result))!==canonical(plan.after))throw new Error('保存返回内容不匹配，必须核对原目标。');
  }
  clearTemplatePolicyPending(context,reference,storage);onPending(null);
  return {mode:plan.mode,targetId:plan.targetId,revisionRowVersion:revision};
 }catch(error){
  // Auth errors can occur after a write; retain the reference until read-back.
  if(!sent||[400,404,409,422].includes(error.status)){
   clearTemplatePolicyPending(context,reference,storage);onPending(null);
  }else error.pending=reference;
  throw error;
 }
}
export async function inspectTemplatePolicyPending(reference,context,{signal,clients=templatePolicyClients(context)}={}){
 if(['projectId','revisionId','actorUserId'].some(key=>reference[key]!==context[key]))throw new Error('待核验引用不属于当前操作者或工程。');
 const directory=await clients.equipment.draft(signal),version=directory.revisionRowVersion;
 let target=null,rowVersion='0';
 if(reference.mode==='alarm'){
  const alarms=await clients.alarms.draft(signal);
  if(alarms.revisionRowVersion!==version)throw new Error('核验时草稿发生变化，请重新读取。');
  const record=alarms.rules.find(record=>record.rule.ruleId===reference.targetId);
  if(record){target={rule:record.rule,enabled:record.enabled};rowVersion=record.rowVersion;}
 }else{
  const point=await findRecord((cursor,signal)=>clients.points.list(context.revisionId,{afterPointId:cursor},signal),'points','nextAfterPointId',reference.targetId,version,signal,true);
  if(point){target=pointPolicyValue(point);rowVersion=point.rowVersion;}
 }
 const latest=await clients.equipment.draft(signal);signal?.throwIfAborted();
 if(latest.revisionRowVersion!==version)throw new Error('核验期间版本已变化，请重新读取。');
 return {status:await classifyTemplatePolicyPending(reference,version,target,rowVersion),revisionRowVersion:version,target,rowVersion};
}
