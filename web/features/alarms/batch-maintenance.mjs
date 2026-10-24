import {validId,validateRule,validateState,sameAlarmRule} from './model.mjs';

export const maximumMaintenanceRules=50;
export const maintenanceReleaseCandidates=records=>records.filter(({state})=>state.shelving?.scope==='rule'&&state.shelvingActive===true);

// Freeze exactly the reviewed rules, including normal rules without occurrences.
export function prepareMaintenance(records,projectId,configRevision,durationSeconds,reason,operationId){
 if(!validId(projectId)||!validId(configRevision)||!Array.isArray(records)||!records.length||records.length>maximumMaintenanceRules)
  throw new Error('每批请选择1～50条规则，请缩小筛选范围。');
 if(!Number.isInteger(durationSeconds)||durationSeconds<0||durationSeconds>86400||typeof reason!=='string'||!reason.trim()||reason.length>512||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(reason))
  throw new Error('请填写有效检修原因及不超过24小时的期限。');
 const rules=new Set(),operations=new Set();
 const items=records.map(record=>{
  const {rule,state}=record;
  if(rule.sourceKind==='calculated')throw new Error('计算告警当前不支持搁置或规则检修，请移出清单。');
  if(validateRule(rule).length||!validateState(state)||rule.projectId!==projectId||rule.configRevision!==configRevision||rules.has(rule.ruleId))
   throw new Error('清单范围或状态无效，请刷新后重新选择。');
  if(durationSeconds>0&&(!state.synchronized||state.indeterminate))throw new Error('清单包含待同步或不确定规则，请刷新或调整筛选。');
  if(durationSeconds===0&&(state.shelving?.scope!=='rule'||state.shelvingActive!==true))throw new Error('批量解除仅包含当前规则检修，不能解除发生搁置。');
  const id=operationId(record);
  if(!validId(id)||operations.has(id))throw new Error('检修操作标识无效或重复。');
  rules.add(rule.ruleId);operations.add(id);
  return {...structuredClone(record),operationId:id};
 });
 return {projectId,configRevision,durationSeconds,reason,items};
}

// Cancellation ends the local wait even if a transport ignores AbortSignal.
// A dispatched request remains unknown; cancellation is never a rollback.
function cancellable(request,signal){
 return new Promise((resolve,reject)=>{
  const abort=()=>reject(new Error('操作已停止，请刷新核验在途请求。'));
  if(signal.aborted)return abort();
  signal.addEventListener('abort',abort,{once:true});
  Promise.resolve().then(()=>{signal.throwIfAborted();return request();}).then(resolve,reject).finally(()=>signal.removeEventListener('abort',abort));
 });
}
export async function maintainSequentially(batch,client,signal){
 const results=batch.items.map(item=>({ruleId:item.rule.ruleId,status:'notSubmitted'}));
 let error=null;
 for(let index=0;index<batch.items.length;index++){
  if(signal.aborted)break;
  const item=batch.items[index];
  try{
   const body=await cancellable(()=>client.shelve(item.rule.ruleId,item.rule.ruleId,item.operationId,item.state.rowVersion,batch.durationSeconds,batch.reason,signal,'rule'),signal);
   const state=body.record?.state,shelf=state?.shelving;
   if(body.projectId!==batch.projectId||body.configRevision!==batch.configRevision||!sameAlarmRule(item.rule,body.record?.rule)
      ||!validateState(state)||BigInt(state.rowVersion)<=BigInt(item.state.rowVersion)||shelf?.scope!=='rule'
      ||shelf.occurrenceId!==item.rule.ruleId||shelf.operationId!==item.operationId||shelf.reason!==batch.reason
      ||BigInt(shelf.until.seconds)-BigInt(shelf.time.seconds)!==BigInt(batch.durationSeconds))
    throw new Error('检修返回的规则、版本或操作不匹配，请刷新核验。');
   results[index]={...results[index],status:'applied',record:body.record};
  }catch(caught){
   error=caught;results[index].status=[400,401,403,404,409,422].includes(caught.status)?'rejected':'unknown';break;
  }
 }
 return {results,error};
}
