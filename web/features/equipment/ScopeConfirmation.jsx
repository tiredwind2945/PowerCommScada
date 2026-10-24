import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createEquipmentScopeClient,newScopeOperation,readScopePending,saveScopePending,clearScopePending} from './scope-client.mjs';
export function ScopeConfirmation({context,initialPlanId='',disabled=false}){
  const [planId,setPlanId]=useState(initialPlanId),[plan,setPlan]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState('输入工程人员提供的范围计划ID，核对实际新增覆盖后确认。'),[pending,setPending]=useState(()=>readScopePending({...context,revisionId:''}));
  const ref=useRef(0),active=useRef(null),callbacks=useRef(context);callbacks.current=context;
  const client=useMemo(()=>createEquipmentScopeClient(context),[context.projectId,context.csrfToken]);
  const scope={...context,revisionId:''};
  useEffect(()=>{ref.current++;active.current?.abort();setPlan(null);setPlanId(initialPlanId);setPending(readScopePending(scope));return()=>{ref.current++;active.current?.abort();};},[client,initialPlanId,context.visible]);
  async function run(action){active.current?.abort();active.current=new AbortController();const n=++ref.current;setBusy(true);try{await action(active.current.signal,n);}catch(error){if(n===ref.current){setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{if(n===ref.current)setBusy(false);}}
  function read(){void run(async(signal,n)=>{const value=await client.readPlan(planId,signal);if(n===ref.current){setPlan(value);setMessage('核对新增主体、动作与资源。确认不会自动发布工程。');}});}
  function confirm(){if(!plan||pending)return;const operationId=newScopeOperation();if(!saveScopePending(scope,{operationId,kind:'confirmation'})){setMessage('无法保留操作引用，请先查证已有操作。');return;}setPending({operationId,kind:'confirmation'});void run(async(signal,n)=>{
    try{const value=await client.confirm(plan,operationId,signal);clearScopePending(scope,operationId);if(n===ref.current){setPending(null);setPlan(value);setMessage('范围计划已确认；发布时仍将复核当前授权、版本及期限。');}}
    catch(error){if(error.status>0&&error.status<500){clearScopePending(scope,operationId);if(n===ref.current)setPending(null);}throw error;}
  });}
  function verify(){void run(async(signal,n)=>{const value=await client.operation(pending.operationId,signal);clearScopePending(scope,pending.operationId);if(n===ref.current){setPending(null);setPlan(null);setMessage(`已查证原操作 ${value.operationId}，请重新读取计划。`);}});}
  if(!context.projectId||context.visible===false)return null;
  return <section className="pc-equipment-card" aria-label="范围扩张确认"><h3>范围扩张确认</h3><p>仅确认本次新增可读覆盖；控制、配置和导出不继承。</p><label>范围计划ID<input aria-label="范围计划ID" value={planId} onChange={event=>{setPlanId(event.target.value);setPlan(null);}} disabled={disabled||busy||!!pending} maxLength="64"/></label><button type="button" onClick={read} disabled={disabled||busy||!planId||!!pending}>读取范围计划</button><p role="status">{message}</p>{pending&&<p>结果待查证：<code>{pending.operationId}</code> <button type="button" disabled={busy} onClick={verify}>查询原确认操作</button></p>}{plan&&<><p>修订 {plan.revisionId} · 安全版本 {plan.scopeGraphVersion} · 截止 {plan.expiresAt}</p><table><thead><tr><th>主体</th><th>动作</th><th>资源</th></tr></thead><tbody>{(plan.expansions||[]).map((item,index)=><tr key={index}><td>{item.subjectId}</td><td>{item.permission}</td><td>{item.resourceType} / {item.resourceId}</td></tr>)}</tbody></table><p>{plan.expansionRequired?'该计划将扩大可读范围。':'该计划没有新增授权覆盖。'}</p><button type="button" disabled={disabled||busy||!!pending||Date.parse(plan.expiresAt)<=Date.now()} onClick={confirm}>确认上述范围变更</button></>}</section>;
}
