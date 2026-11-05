import {EngineeringStaging} from './EngineeringStaging.jsx';
import React,{useEffect,useRef,useState,useMemo} from 'react';
import {createInspectionClient} from '../../features/project/inspection-client.mjs';
export function EngineeringInspection({context,loaded,dirty,disabled,onBusy,onCommitted}){
 const {projectId}=context.project;const revisionId=loaded.revisionId;
 const key=`engineering-inspection:${context.actorUserId}:${projectId}:${revisionId}`;
 const [stagingBusy,setStagingBusy]=useState(false);
 const [task,setTask]=useState(null),[taskId,setTaskId]=useState(''),[busy,setBusy]=useState(false),[unknown,setUnknown]=useState(false),[message,setMessage]=useState('');
 const current=useRef(true),running=useRef(false),paused=useRef(false),blocked=useRef(disabled||dirty);blocked.current=disabled||dirty||stagingBusy;
 const client=useMemo(()=>createInspectionClient({projectId,revisionId,actorUserId:context.actorUserId,csrfToken:context.csrfToken,isCurrent:()=>current.current}),[projectId,revisionId,context.actorUserId,context.csrfToken]);
 useEffect(()=>()=>{current.current=false;paused.current=true;},[]);
 function accept(t){setTask(t);setTaskId(t.taskId);setUnknown(false);}
 function failure(error){if(error.status===401||error.status===403)setTask(null);setUnknown(true);setMessage(`${error.message} 请核查原任务后继续。`);if(error.status===401)context.onSessionExpired?.();}
 async function execute(fn){if(running.current)return;running.current=true;setBusy(true);onBusy?.(true);try{await fn();}catch(e){if(current.current)failure(e);}finally{running.current=false;if(current.current){setBusy(false);onBusy?.(false);}}}
 async function reconcile(id=taskId){await execute(async()=>{const t=await client.read(id);if(current.current){accept(t);setMessage('已读取原任务进度，点击继续检查可推进。');}});}
 useEffect(()=>{try{const saved=localStorage.getItem(key);if(saved){const pending=JSON.parse(saved),id=pending.taskId;if(!/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/.test(id))throw Error('本地任务标识损坏');setTaskId(id);setUnknown(true);void reconcile(id);}}catch(e){setUnknown(true);setMessage(e.message);}},[key]);
 const stale=!!task&&(task.setupRowVersion!==loaded.setupRowVersion||task.revisionRowVersion!==loaded.revisionRowVersion);
 async function run(start){paused.current=false;await execute(async()=>{
  let t=task;
  if(start){const id='inspect-'+crypto.randomUUID();localStorage.setItem(key,JSON.stringify({taskId:id,expectedSetupRowVersion:loaded.setupRowVersion,expectedRevisionRowVersion:loaded.revisionRowVersion}));setTaskId(id);setUnknown(true);
   t=await client.start({taskId:id,expectedSetupRowVersion:loaded.setupRowVersion,expectedRevisionRowVersion:loaded.revisionRowVersion});if(!current.current)return;accept(t);
  }
  while(current.current&&!paused.current&&!blocked.current&&t.state==='pending'){
   setUnknown(true);t=await client.step(t.taskId,t.rowVersion);if(!current.current)return;accept(t);
  }
  if(current.current)setMessage(t.state==='completed'?`资料检查结束，共 ${t.rowCount} 行、${t.errorCount} 条问题；尚未生成点位。`:t.state==='failed'?'资料超过10万行预算，请调整后新建检查任务。':'已暂停，可稍后继续。');
 });}
 async function retryStart(){await execute(async()=>{const prior=JSON.parse(localStorage.getItem(key)||'null');if(!prior||prior.taskId!==taskId||prior.expectedSetupRowVersion!==loaded.setupRowVersion||prior.expectedRevisionRowVersion!==loaded.revisionRowVersion)throw Error('原请求版本无法核验，请联系维护人员核查任务');const t=await client.start(prior);if(current.current){accept(t);setMessage('原请求已核验，可继续检查。');}});}
 async function cancel(){await execute(async()=>{setUnknown(true);const t=await client.cancel(taskId,task.rowVersion);if(current.current){accept(t);setMessage('检查任务已取消，资料保持已保存。');}});}
 const editable=!disabled&&!dirty&&!busy&&!stagingBusy;
  return <><section className="ps-card" aria-label="分批检查采集资料"><h2>分批检查资料</h2><p>先逐份检查表格结构，再检查104输入类型、地址和重复来源，刷新后可继续。每份点表需明确表头和工作表；通道需填写节点、站点及设备编码。检查不生成或发布点位。</p>
  <button type="button" disabled={!editable||unknown||!loaded.setup.sources.some(s=>s.files.length)||!!task&&task.state==='pending'} onClick={()=>void run(true)}>开始分批检查</button>
  {task?.state==='pending'&&<><button type="button" disabled={!editable||unknown||stale} onClick={()=>void run(false)}>继续检查</button><button type="button" disabled={!busy} onClick={()=>{paused.current=true;setMessage('当前检查步骤完成后暂停。');}}>暂停检查</button><button type="button" disabled={disabled||busy||stagingBusy||unknown} onClick={()=>void cancel()}>取消检查任务</button></>}
  {taskId&&<button type="button" disabled={busy||disabled||stagingBusy} onClick={()=>void reconcile()}>核查原任务</button>}
  {unknown&&!task&&taskId&&<button type="button" disabled={!editable} onClick={()=>void retryStart()}>重试原检查请求</button>}
  {dirty&&<p>资料有未保存修改，请先保存。</p>}{stale&&<p role="alert">资料版本已变化。旧任务结果仅供查阅，请取消旧任务后重新检查。</p>}
  {task&&!task.validation&&<p>历史任务仅检查表格结构；请新建任务检查104输入。</p>}
  {task?.validation&&<p role="status">{task.validation.completed?'104输入检查已结束，请核对问题列表。':task.reports.length===task.totalFiles&&task.state==='pending'?'表格结构检查已结束，等待104输入检查。':'104输入检查尚未完成。'}</p>}
  {task&&<p role="status">已检查 {task.reports.length}/{task.totalFiles} 份 · {task.rowCount} 行 · {task.errorCount} 条问题</p>}
  {message&&<p role={unknown?'alert':'status'}>{message}</p>}
  {task?.reports.filter(r=>r.errorCount||r.excludedRows).map(r=><details key={r.fileId}><summary>{r.name}：{r.errorCount} 条问题，{r.excludedRows} 行在设置范围外</summary>{r.issues.map((e,i)=><p key={i}>第 {e.row} 行：{e.message}</p>)}{r.errorCount>r.issues.length&&<p>仅展示前 {r.issues.length} 条问题。</p>}</details>)}
 </section><EngineeringStaging key={key} context={context} loaded={loaded} inspection={task} onCommitted={onCommitted} dirty={dirty} disabled={disabled||busy} onBusy={value=>{setStagingBusy(value);onBusy?.(value);}}/></>;
}
