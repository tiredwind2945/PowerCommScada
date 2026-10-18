import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createControlClient} from './client.mjs';
import {actionLabels,sceneCommandId,validId} from './model.mjs';
export function SceneRuntime({context,page}){
 const [accessDenied,setAccessDenied]=useState(false);
 const [selected,setSelected]=useState(''),[run,setRun]=useState(null),[confirm,setConfirm]=useState(false),[busy,setBusy]=useState(false),[message,setMessage]=useState('');
 const key=`powercomm.control.scene.${context.actorUserId}.${context.projectId}`,serial=useRef(0),abort=useRef(null),visible=useRef(false);
 visible.current=!!context.visible&&!context.preview&&!globalThis.document?.hidden;
 const client=useMemo(()=>createControlClient(context),[context.projectId,context.csrfToken]);
 const automatic=(page?.targetSet.scenes||[]).filter(s=>s.trigger),scenes=(page?.targetSet.scenes||[]).filter(s=>!s.trigger),scene=scenes.find(s=>s.sceneId===(run?.sceneId||selected));
 const eligible=!accessDenied&&page?.enabled&&scene?.enabled&&scene.steps.every(s=>{const t=page.targetSet.targets.find(t=>t.targetId===s.targetId),r=page.runtime.find(r=>r.targetId===s.targetId);return t?.enabled&&t.equipmentId&&t.executionMode==='simulation'&&r?.current&&r.availableActions.includes('control.request');});
 useEffect(()=>{setAccessDenied(false);serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);setSelected('');setRun(null);try{const value=JSON.parse(sessionStorage.getItem(key)||'null');if(value&&value.schemaVersion===1&&validId(value.configRevision)&&sceneCommandId(value.sceneId,value.runId,value.stepIndex)&&typeof value.deadline==='string'){setRun(value);setMessage('已恢复原运行标识；必须人工查证，不会自动续跑。');}}catch{setMessage('场景会话存储不可用，不能申请执行。');}return()=>{serial.current++;abort.current?.abort();};},[key,client]);
 useEffect(()=>{setAccessDenied(false);},[page]);
 useEffect(()=>{if(!context.visible){serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);}},[context.visible]);
 function persist(value){try{sessionStorage.setItem(key,JSON.stringify(value));setRun(value);return true;}catch{setMessage('无法保存原运行标识，已停止申请。');return false;}}
 function prepare(){if(!visible.current||busy||!eligible)return;setConfirm(true);}
 async function execute(){
  if(!visible.current||busy||!confirm||!eligible)return;
  setConfirm(false);const n=++serial.current;abort.current=new AbortController();setBusy(true);
  let current=run||{schemaVersion:1,sceneId:scene.sceneId,runId:crypto.randomUUID().replaceAll('-',''),stepIndex:0,configRevision:page.targetSet.revisionId,deadline:new Date(Date.now()+120000).toISOString(),submitted:false};
  if(current.configRevision!==page.targetSet.revisionId){setMessage('发布版本已变化，原场景不能继续，请查证已提交命令。');setBusy(false);return;}
  try{
   while(current.stepIndex<scene.steps.length&&n===serial.current&&visible.current){
    const id=sceneCommandId(current.sceneId,current.runId,current.stepIndex);
    let command;
    if(current.submitted){
     [command]=await client.commands(id,abort.current.signal);
    }else{
     current={...current,submitted:true};if(!persist(current))return;
     command=await client.sceneStep({schemaVersion:1,projectId:context.projectId,sceneId:current.sceneId,runId:current.runId,stepIndex:current.stepIndex,configRevision:current.configRevision,deadline:current.deadline},abort.current.signal);
    }
    if(n!==serial.current)return;
    if(command.status!=='protocol_completed'||command.archived){setMessage(`第 ${current.stepIndex+1} 步已暂停（${command.status}）。请在命令列表审批或查证，后续步骤尚未申请。`);return;}
    if(current.stepIndex+1===scene.steps.length){sessionStorage.removeItem(key);setRun(null);setMessage('场景各步骤已模拟执行完成；不代表现场设备反馈验证。');return;}
    current={...current,stepIndex:current.stepIndex+1,submitted:false};if(!persist(current))return;
   }
  }catch(e){if(n===serial.current){setMessage(e.status===404?'原步骤尚无提交证据，保持暂停；不会自动补发。':`${e.message||'结果待查证'}。已停止后续步骤。`);if(e.status===401||e.status===403)setAccessDenied(true);if(e.status===401)context.onSessionExpired?.();}}
  finally{if(n===serial.current)setBusy(false);}
 }
 if(accessDenied)return <section aria-label="手动场景联动"><p role="status">授权已失效，场景内容已清除；刷新当前控制目录后重试。</p></section>;
 return <section aria-label="场景联动">{automatic.length>0&&<><h3>自动场景</h3><p>由服务端按已发布条件触发，执行记录见命令列表。关闭页面不影响自动场景。</p><ul>{automatic.map(s=><li key={s.sceneId}>{s.name} · {s.enabled?'启用':'停用'} · {{pointBoolean:'开关条件',pointHigh:'高于阈值',pointLow:'低于阈值',alarmActivated:'告警激活'}[s.trigger.kind]} {s.trigger.kind==='alarmActivated'?s.trigger.ruleId:s.trigger.value} · {s.trigger.pointId} · 执行身份 {s.trigger.systemId}</li>)}</ul></>}{(scenes.length>0||run)&&<><h3>手动场景联动</h3><p>仅执行已发布、显式启用的设备动作序列。中途失败或结果未知会暂停；页面退出、重启均不自动续跑。</p>
 <label>指定场景<select aria-label="指定场景" value={run?.sceneId||selected} disabled={busy||!!run} onChange={e=>{setSelected(e.target.value);setConfirm(false);}}><option value="">请选择场景</option>{scenes.map(s=><option key={s.sceneId} value={s.sceneId}>{s.name} · {s.enabled?'启用':'停用'}</option>)}</select></label>
 {scene&&<ol>{scene.steps.map((s,i)=>{const t=page.targetSet.targets.find(t=>t.targetId===s.targetId);return <li key={i}>{t?.equipmentId} · {actionLabels[t?.action]} {s.parameter.value} · {t?.approvalRequired?'另一身份审批':'直接授权'}</li>;})}</ol>}
 <p role="status">{message}</p>{run&&<p>原运行 {run.runId} · 第 {run.stepIndex+1} 步 · 命令 {sceneCommandId(run.sceneId,run.runId,run.stepIndex)}</p>}
 {run&&<button type="button" disabled={busy} onClick={()=>{try{sessionStorage.removeItem(key);setRun(null);setConfirm(false);setMessage(`本次场景已结束，后续步骤不再申请。已提交命令不撤回，仍须查证或取消：${sceneCommandId(run.sceneId,run.runId,run.stepIndex)}`);}catch{setMessage('原运行标识未能清除，请保留并查证。');}}}>结束本次场景（不撤回已提交命令）</button>}
 <button type="button" disabled={busy||!eligible||!visible.current} onClick={prepare}>{run?'核对原步骤并继续':'核对并申请场景'}</button>
 {confirm&&<div role="dialog" aria-label="确认手动场景"><p>确认按以上顺序申请模拟控制？本序列可能部分完成，已完成动作不会回滚；每步仍核验授权、审批、质量和版本。</p><button type="button" disabled={busy} onClick={()=>void execute()}>确认执行场景</button><button type="button" onClick={()=>setConfirm(false)}>取消</button></div>}
 </>}{!automatic.length&&!scenes.length&&<p>尚无已发布场景。</p>}</section>;
}
