import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createControlClient} from './client.mjs';
import {actionLabels,sceneCommandId,validId,uncertainError} from './model.mjs';
import {createSceneRun,sceneExecutable,sceneRunStorageKey,runScene} from './scene-run.mjs';
import {commandStatusLabel} from './presentation.mjs';
import {publishedLightingScenes} from './intent.mjs';
import {persistPendingCommand,clearPendingCommand} from './pending.mjs';
export function SceneRuntime({context,page,onCommand,sceneId='',equipmentIds,blocked=false,onPendingChange}){
 const [accessDenied,setAccessDenied]=useState(false);
 const [selected,setSelected]=useState(''),[run,setRun]=useState(null),[confirm,setConfirm]=useState(false),[busy,setBusy]=useState(false),[message,setMessage]=useState('');
 const key=sceneRunStorageKey(context),serial=useRef(0),abort=useRef(null),visible=useRef(false),latestPage=useRef(page),callbacks=useRef({onCommand,context});latestPage.current=page;callbacks.current={onCommand,context};
 visible.current=!!context.visible&&!context.preview&&!globalThis.document?.hidden;
 const client=useMemo(()=>createControlClient(context),[context.projectId,context.csrfToken]);
 const automatic=equipmentIds?[]:(page?.targetSet.scenes||[]).filter(s=>s.trigger),scenes=equipmentIds?publishedLightingScenes(page,equipmentIds):(page?.targetSet.scenes||[]).filter(s=>!s.trigger),scene=scenes.find(s=>s.sceneId===(run?.sceneId||selected));
 const eligible=!blocked&&!accessDenied&&validId(context.actorUserId)&&sceneExecutable(page,scene);
 useEffect(()=>{setAccessDenied(false);serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);setSelected('');setRun(null);try{const value=JSON.parse(sessionStorage.getItem(key)||'null');if(value&&value.schemaVersion===1&&validId(value.configRevision)&&sceneCommandId(value.sceneId,value.runId,value.stepIndex)&&typeof value.deadline==='string'&&Number.isFinite(Date.parse(value.deadline))&&typeof value.submitted==='boolean'){setRun(value);setMessage('已恢复原运行标识；必须人工查证，不会自动续跑。');}}catch{setMessage('场景会话存储不可用，不能申请执行。');}return()=>{serial.current++;abort.current?.abort();};},[key,client]);
 useEffect(()=>{setAccessDenied(false);},[page]);
 useEffect(()=>{setConfirm(false);setSelected(scenes.some(scene=>scene.sceneId===sceneId)?sceneId:'');},[sceneId,page?.targetSet.revisionId,JSON.stringify(scenes),JSON.stringify(equipmentIds)]);
 useEffect(()=>{if(!context.visible){serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);}},[context.visible]);
 useEffect(()=>{serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);setMessage(previous=>previous?'工程已刷新；场景暂停，须人工核对原步骤后继续。':previous);},[context.refreshVersion]);
 useEffect(()=>{const change=()=>{visible.current=!!callbacks.current.context.visible&&!callbacks.current.context.preview&&!document.hidden;if(document.hidden){serial.current++;abort.current?.abort();setBusy(false);setConfirm(false);setMessage('页面已隐藏，场景暂停；须人工核对原步骤后继续。');}};globalThis.document?.addEventListener('visibilitychange',change);return()=>globalThis.document?.removeEventListener('visibilitychange',change);},[key]);
 function persist(value){try{sessionStorage.setItem(key,JSON.stringify(value));setRun(value);return true;}catch{setMessage('无法保存原运行标识，已停止申请。');return false;}}
 function prepare(){if(!visible.current||busy||!eligible)return;setConfirm(true);}
 async function execute(){
  if(!visible.current||busy||!confirm||!eligible)return;
  try{const stored=JSON.parse(sessionStorage.getItem(key)||'null');if((stored?.runId||'')!==(run?.runId||'')){setConfirm(false);setMessage('场景状态已变化，请重新打开后核查原运行。');return;}}catch{setConfirm(false);setMessage('无法读取原场景运行标识。');return;}
  setConfirm(false);const n=++serial.current;abort.current=new AbortController();setBusy(true);
  const current=run||createSceneRun(scene.sceneId,page.targetSet.revisionId);
  if(current.configRevision!==page.targetSet.revisionId){setMessage('发布版本已变化，原场景不能继续，请查证已提交命令。');setBusy(false);return;}
  try{
   const revision=page.targetSet.revisionId,sceneSnapshot=JSON.stringify(scene);
   const guardedClient={...client,async sceneStep(input,signal){
    const id=sceneCommandId(input.sceneId,input.runId,input.stepIndex);
    if(!persistPendingCommand(context,id))throw Object.assign(new Error('无法保留原场景命令，或仍有待查证命令。'),{status:409});
    onPendingChange?.({projectId:context.projectId,actorUserId:context.actorUserId,commandId:id});
    try{const command=await client.sceneStep(input,signal);clearPendingCommand(context,id);onPendingChange?.(null);return command;}
    catch(error){if(!uncertainError(error)){clearPendingCommand(context,id);onPendingChange?.(null);}throw error;}
   }};
   const result=await runScene({initial:{...current,projectId:context.projectId},scene,targets:page.targetSet.targets,client:guardedClient,signal:abort.current.signal,
    isCurrent:()=>n===serial.current&&visible.current&&latestPage.current?.targetSet.revisionId===revision&&JSON.stringify(latestPage.current?.targetSet.scenes?.find(item=>item.sceneId===scene.sceneId))===sceneSnapshot,
    persist,onCommand:command=>callbacks.current.onCommand?.(command)});
   if(n!==serial.current)return;
   if(result.kind==='completed'){sessionStorage.removeItem(key);setRun(null);setMessage(scene.steps.every(step=>page.targetSet.targets.find(target=>target.targetId===step.targetId)?.executionMode==='simulation')?'场景各步骤已模拟执行完成；不代表现场设备反馈验证。':'场景各步骤的协议回执与独立反馈条件已匹配；不证明命令与设备动作的因果。');}
   else if(result.kind==='expired')setMessage('本次场景期限已到，后续步骤停止；请查证已提交原命令。');
   else if(result.kind!=='storage')setMessage(`第 ${result.run.stepIndex+1} 步已暂停${result.command?`（${commandStatusLabel(result.command)}）`:''}。审批、异常或页面变化后须人工核对继续，后续步骤尚未申请。`);
  }catch(e){if(n===serial.current){setMessage(e.status===404?'原步骤尚无提交证据，保持暂停；不会自动补发。':`${e.message||'结果待查证'}。已停止后续步骤。`);if(e.status===401||e.status===403)setAccessDenied(true);if(e.status===401)context.onSessionExpired?.();}}
  finally{if(n===serial.current)setBusy(false);}
 }
 if(accessDenied)return <section aria-label="手动场景联动"><p role="status">授权已失效，场景内容已清除；刷新当前控制目录后重试。</p></section>;
 return <section aria-label="场景联动">{automatic.length>0&&<><h3>自动场景</h3><p>由服务端按已发布条件触发，执行记录见命令列表。关闭页面不影响自动场景。</p><ul>{automatic.map(s=><li key={s.sceneId}>{s.name} · {s.enabled?'启用':'停用'} · {{pointBoolean:'开关条件',pointHigh:'高于阈值',pointLow:'低于阈值',alarmActivated:'告警激活'}[s.trigger.kind]} {s.trigger.kind==='alarmActivated'?s.trigger.ruleId:s.trigger.value} · {s.trigger.pointId} · 执行身份 {s.trigger.systemId}</li>)}</ul></>}{(scenes.length>0||run)&&<><h3>手动场景联动</h3><p>仅执行已发布、显式启用的设备动作序列。中途失败或结果未知会暂停；页面退出、重启均不自动续跑。</p>
 <label>指定场景<select aria-label="指定场景" value={run?.sceneId||selected} disabled={busy||!!run} onChange={e=>{setSelected(e.target.value);setConfirm(false);}}><option value="">请选择场景</option>{scenes.map(s=><option key={s.sceneId} value={s.sceneId}>{s.name} · {s.enabled?'启用':'停用'}</option>)}</select></label>
 {scene&&<ol>{scene.steps.map((s,i)=>{const t=page.targetSet.targets.find(t=>t.targetId===s.targetId);return <li key={i}>{t?.equipmentId} · {actionLabels[t?.action]} {s.parameter.value} · {t?.executionMode==='protocol'?'协议执行 · 独立反馈':'模拟执行'} · {t?.approvalRequired?'另一身份审批':'直接授权'}</li>;})}</ol>}
 <p role="status">{message}</p>{blocked&&<p role="status">尚有受理结果待查证的原命令，核验前不能申请场景。</p>}{sceneId&&!scenes.some(scene=>scene.sceneId===sceneId)&&<p role="status">所选场景已不在当前授权照明目录，请刷新后重新选择。</p>}{run&&<p>原运行 {run.runId} · 第 {run.stepIndex+1} 步 · 命令 {sceneCommandId(run.sceneId,run.runId,run.stepIndex)}{!scene?' · 原场景不在当前范围，后续步骤暂停，请按原命令查证。':''}</p>}
 {run&&<button type="button" disabled={busy} onClick={()=>{try{sessionStorage.removeItem(key);setRun(null);setConfirm(false);setMessage(`本次场景已结束，后续步骤不再申请。已提交命令不撤回，仍须查证或取消：${sceneCommandId(run.sceneId,run.runId,run.stepIndex)}`);}catch{setMessage('原运行标识未能清除，请保留并查证。');}}}>结束本次场景（不撤回已提交命令）</button>}
 <button type="button" disabled={busy||!eligible||!visible.current} onClick={prepare}>{run?'核对原步骤并继续':'核对并申请场景'}</button>
 {confirm&&<div role="dialog" aria-label="确认手动场景"><p>确认按以上顺序申请{scene?.steps.some(step=>page.targetSet.targets.find(target=>target.targetId===step.targetId)?.executionMode==='protocol')?'协议':'模拟'}控制？页面可见时等待前步反馈再申请下一步；审批、隐藏、刷新或异常后暂停。序列可能部分完成，已完成动作不会回滚；每步仍核验授权、审批、质量和版本。</p><button type="button" disabled={busy} onClick={()=>void execute()}>确认执行场景</button><button type="button" onClick={()=>setConfirm(false)}>取消</button></div>}
 </>}{!automatic.length&&!scenes.length&&<p>尚无已发布场景。</p>}</section>;
}
