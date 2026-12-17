import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ChartLine,ClockCounterClockwise,FileArrowDown,FileText,Printer} from '@phosphor-icons/react';
import {createReportClient,reportKinds,reportStates,supportsReports} from './client.mjs';
import {ReportTable} from './ReportTable.jsx';
import './reports.css';
import './report-prototype.css';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
const displayTime=value=>value?new Intl.DateTimeFormat('sv-SE',{timeZone:'Asia/Shanghai',year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',second:'2-digit',hour12:false}).format(new Date(value)):'尚未开始';
const today=(daysAgo=0)=>new Date(Date.now()+8*3600000-daysAgo*86400000).toISOString().slice(0,10);
const reportGroups=[
 {label:'测点报表',kinds:['hourly','statistics'],Icon:ChartLine},
 {label:'事件明细',kinds:['alarms','soe'],Icon:ClockCounterClockwise},
];
const usesHourlyValues=kind=>kind==='hourly'||kind==='statistics';
const timeBasis=kind=>usesHourlyValues(kind)?'接收/计算时间':'原接收时间';
function dateRangeError(from,through){
 const isoDate=/^\d{4}-\d{2}-\d{2}$/;
 if(!isoDate.test(from)||!isoDate.test(through)||from<'1970-01-01'||through<'1970-01-01')
  return '请选择 1970 至 9999 年之间的开始和结束日期。';
 if(from>through)return '结束日期须在开始日期当天或之后。';
 if(Date.parse(through)-Date.parse(from)>30*86400000)return '报表最多覆盖 31 天，包含开始和结束当天。';
 return '';
}
const errors={REPORT_TIME_BUDGET:'生成超过120秒，请缩小日期或点位范围',REPORT_SCAN_ROWS_LIMIT:'扫描超过500万行，请缩小范围',REPORT_SCAN_BYTES_LIMIT:'累计读取超过2GiB，请缩小范围',REPORT_RESULT_BUDGET:'结果超过行数或内存预算，请缩小范围',REPORT_FILE_BUDGET:'Excel超过文件或单元格预算，请缩小范围',REPORT_PERMISSION_CHANGED:'所选点位或计算依赖的读取权限已变化',REPORT_CANCELLED_OR_REVOKED:'任务已取消或读取范围发生变化',REPORT_REVISION_CHANGED:'已发布版本变化，请重新生成',REPORT_RESTORE_INTERRUPTED:'恢复后的未完成任务已中断，请重新生成'};
export function Reports({context}){
 if(context.visible===false||!supportsReports(context.business))return null;
 return <ReportWorkspace key={`${context.business}:${context.actorUserId || ''}:${context.projectId || ''}`} context={context}/>;
}
function ReportWorkspace({context}){
 const [projectId,setProjectId]=useState(context.projectId||''),[kind,setKind]=useState('hourly'),[selectedOnly,setSelectedOnly]=useState(true),[fromDate,setFrom]=useState(today()),[throughDate,setThrough]=useState(today()),[tolerance,setTolerance]=useState(5),[text,setText]=useState(''),[search,setSearch]=useState(''),[page,setPage]=useState(null),[after,setAfter]=useState(''),[selected,setSelected]=useState([]),[tasks,setTasks]=useState(null),[listAfter,setListAfter]=useState(''),[nextTask,setNextTask]=useState(null),[task,setTask]=useState(null),[rows,setRows]=useState([]),[offset,setOffset]=useState(0),[message,setMessage]=useState(''),[busy,setBusy]=useState(false),[unknown,setUnknown]=useState(''),[printData,setPrintData]=useState(null),[refresh,setRefresh]=useState(0);
 const [dateError,setDateError]=useState(''),[confirmDelete,setConfirmDelete]=useState(false),[taskListOpen,setTaskListOpen]=useState(false);
 const life=useRef(0),mounted=useRef(true),pointPicker=useRef(null);
 const client=useMemo(()=>createReportClient({...context,projectId}),[projectId,context.csrfToken]);
 const hourlyValues=usesHourlyValues(kind);
 const group=reportGroups.find(item=>item.kinds.includes(kind));
 const pendingKey=`pc-report-pending:${context.actorUserId||''}:${projectId}`;
 useEffect(()=>subscribeAuthorityInvalidation(()=>{++life.current;setBusy(false);setConfirmDelete(false);setTask(null);setRows([]);setPrintData(null);setTasks(null);setSelected([]);setPage(null);setMessage('授权范围已变化，请重新读取。');setRefresh(x=>x+1);}),[]);
 useEffect(()=>{mounted.current=true;return()=>{mounted.current=false;++life.current;};},[]);
 useEffect(()=>{let stop=false;const controller=new AbortController();if(projectId)return;void client.projects(kind,controller.signal).then(r=>{if(stop)return;if(!r.projects.length&&!r.nextAfterProjectId)throw Error('当前没有可用于报表的已发布工程。');if(r.projects.length!==1||r.nextAfterProjectId)throw Error('工程上下文不唯一，请联系管理员核查。');setProjectId(r.projects[0].projectId);context.onProjectChanged?.(r.projects[0].projectId);}).catch(e=>{if(!stop)setMessage(e.message);});return()=>{stop=true;controller.abort();};},[projectId,client,kind]);
 useEffect(()=>{if(!projectId)return;const controller=new AbortController();let stop=false;setPage(null);void client.points(kind,{q:search,afterPointId:after,selectedOnly:selectedOnly&&hourlyValues},controller.signal).then(r=>{if(!stop)setPage(r);}).catch(e=>{if(!stop)setPage({points:[],error:e.message});});return()=>{stop=true;controller.abort();};},[client,kind,projectId,search,after,refresh,selectedOnly,hourlyValues]);
 useEffect(()=>{if(!projectId)return;let stop=false;const controller=new AbortController();void client.list(listAfter,controller.signal).then(r=>{if(!stop){setTasks(r.tasks);setNextTask(r.nextAfter);}}).catch(e=>{if(!stop)setMessage(e.message);});try{const pending=localStorage.getItem(pendingKey);if(pending)setUnknown(pending);}catch{}return()=>{stop=true;controller.abort();};},[client,projectId,refresh,listAfter,pendingKey]);
 useEffect(()=>{if(!task||!['queued','running'].includes(task.state))return;let stop=false;const controller=new AbortController();let inflight=false;const timer=setInterval(async()=>{if(inflight)return;inflight=true;try{const next=await client.task(task.operationId,controller.signal);if(!stop){setTask(next);if(!['queued','running'].includes(next.state))setRefresh(x=>x+1);}}catch(e){if(!stop){setRows([]);setMessage(e.message);if(e.status===401||e.status===403){setTask(null);setTasks(null);}clearInterval(timer);}}finally{inflight=false;}},2000);return()=>{stop=true;clearInterval(timer);controller.abort();};},[client,task?.operationId,task?.state]);
 useEffect(()=>{setRows([]);if(task?.state!=='completed')return;let stop=false;const controller=new AbortController();void client.rows(task.operationId,offset,controller.signal).then(r=>{if(!stop)setRows(r.rows);}).catch(e=>{if(!stop)setMessage(e.message);});return()=>{stop=true;controller.abort();};},[client,task?.operationId,task?.state,offset,refresh]);
 useEffect(()=>{const before=()=>{if(!printData)document.body.classList.add('pc-report-print-blocked');};const after=()=>{document.body.classList.remove('pc-report-print-blocked','pc-report-printing');setPrintData(null);};addEventListener('beforeprint',before);addEventListener('afterprint',after);return()=>{removeEventListener('beforeprint',before);removeEventListener('afterprint',after);document.body.classList.remove('pc-report-printing','pc-report-print-blocked');};},[printData]);
 async function action(fn){const epoch=++life.current;setBusy(true);setMessage('');try{await fn(()=>mounted.current&&life.current===epoch);}catch(e){if(mounted.current&&life.current===epoch){setMessage(e.message);if(e.status===401||e.status===403){setRows([]);setPrintData(null);setTasks(null);setTask(null);if(e.status===401)context.onSessionExpired?.();}}}finally{if(mounted.current&&life.current===epoch)setBusy(false);}}
 function changeKind(nextKind){
  if(nextKind===kind)return;
  setKind(nextKind);
  setAfter('');
  pointPicker.current?.removeAttribute('open');
  if(!hourlyValues||!usesHourlyValues(nextKind)){
   setSelected([]);
   setText('');
   setSearch('');
  }
  setPrintData(null);
 }
 function selectKind(nextKind){
  if(nextKind===kind)return;
  changeKind(nextKind);
  setTask(null);
  setRows([]);
  setOffset(0);
 }
 function setDatePreset(fromDaysAgo,throughDaysAgo){
  setFrom(today(fromDaysAgo));
  setThrough(today(throughDaysAgo));
  setDateError('');
 }
 function openTask(nextTask){
  changeKind(nextTask.kind);
  if(task?.operationId!==nextTask.operationId||offset!==0)setRows([]);
  setTask(nextTask);
  setOffset(0);
 }
 function clearPending(){
  localStorage.removeItem(pendingKey);
  setUnknown('');
 }
 function searchPoints(){
  setAfter('');
  setSearch(text.trim());
 }
 async function generate(valid){
  const invalidDates=dateRangeError(fromDate,throughDate);
  setDateError(invalidDates);
  if(invalidDates)return;
  const toleranceMinutes=Number(tolerance);
  if(hourlyValues&&(!Number.isInteger(toleranceMinutes)||toleranceMinutes<1||toleranceMinutes>60)){
   setMessage('请将前值容差设置为 1 至 60 分钟的整数。');
   return;
  }
  pointPicker.current?.removeAttribute('open');
  const operationId=crypto.randomUUID();
  localStorage.setItem(pendingKey,operationId);
  setUnknown(operationId);
  try{
   const result=await client.create({operationId,kind,fromDate,throughDate,pointIds:selected.map(p=>p.pointId),
    ...(hourlyValues?{toleranceMinutes}:{})});
   if(!valid())return;
   clearPending();
   openTask(result);
   setRefresh(x=>x+1);
  }catch(e){
   // This response is sent by the parser before a task can be created.
   if(valid()&&e.status===400&&e.code==='REPORT_INVALID')clearPending();
   throw e;
  }
 }
 async function checkUnknown(valid){try{const result=await client.task(unknown);if(!valid())return;openTask(result);clearPending();setRefresh(x=>x+1);}catch(e){if(e.status===404&&valid()){clearPending();setMessage('原号查询确认未创建任务，可重新生成。');}else throw e;}}
 async function print(valid){
  const result=await client.print(task.operationId);
  if(!valid())return;
  setPrintData(result);
  await new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)));
  if(valid()){document.body.classList.add('pc-report-printing');window.print();}
 }
 async function download(valid){
  const blob=await client.download(task.operationId);
  if(!valid())return;
  const url=URL.createObjectURL(blob),link=document.createElement('a');
  link.href=url;
  link.download=`${reportKinds[task.kind]}-${task.fromDate}.xlsx`;
  link.click();
  setTimeout(()=>URL.revokeObjectURL(url),1000);
 }
 function deleteReport(){
  const operationId=task.operationId;
  setConfirmDelete(false);
  void action(async valid=>{
   const result=await client.change(operationId,'delete');
   if(valid()){setTask(result);setRows([]);setRefresh(x=>x+1);}
  });
 }
 return <section className="pc-reports oc-page hr-page hr-report pc-module-page" aria-label="运行报表">
 <header className="pc-module-header hr-report-header">
  <nav className="pc-tabs" aria-label="报表类别">
   {reportGroups.map(({label,kinds,Icon})=><button key={label} type="button" disabled={busy}
    aria-pressed={kinds.includes(kind)} className="pc-tab" onClick={()=>{if(!kinds.includes(kind))selectKind(kinds[0]);}}>
    <Icon aria-hidden="true"/>{label}
   </button>)}
  </nav>
  <button type="button" className="pc-control" aria-haspopup="dialog" onClick={()=>setTaskListOpen(true)}>我的报表</button>
 </header>
 <div className="pc-module-body pc-module-body--inset">
 {message&&<p role="alert">{message}</p>}{unknown&&<p role="status">任务提交结果待核验：{unknown} <button disabled={busy} onClick={()=>action(checkUnknown)}>查询原任务</button></p>}
 <form className="hr-filter-card" noValidate onSubmit={e=>{
  e.preventDefault();
  if(!busy&&!unknown&&selected.length&&projectId)void action(generate);
 }}>
 <div className="hr-filter-grid">
  <label>报表类型<select className="pc-control" value={kind} disabled={busy} onChange={event=>selectKind(event.target.value)}>
   {group.kinds.map(type=><option key={type} value={type}>{reportKinds[type]}</option>)}
  </select></label>
  <label>开始日期<input required type="date" min="1970-01-01" max="9999-12-31" value={fromDate}
   aria-invalid={!!dateError} aria-describedby={dateError?'report-date-error':undefined}
   onChange={e=>{setFrom(e.target.value);setDateError('');}}/></label>
  <label>结束日期<input required type="date" value={throughDate} min={fromDate||'1970-01-01'} max="9999-12-31"
   aria-invalid={!!dateError} aria-describedby={dateError?'report-date-error':undefined}
   onChange={e=>{setThrough(e.target.value);setDateError('');}}/></label>
  <div className="hr-point-field"><span>选择点位</span><details className="pc-report-picker" ref={pointPicker}>
   <summary>{selected.length?`已选择 ${selected.length} 个点位`:'请选择点位'}</summary>
   <fieldset disabled={busy||!!unknown}><legend>点位选择</legend>
    {hourlyValues&&<label><input type="checkbox" checked={selectedOnly} onChange={e=>{
     setAfter('');setSelectedOnly(e.target.checked);
    }}/>只看已配置留史的点</label>}
    <div className="pc-report-search">
     <input aria-label="搜索点位" value={text} onChange={e=>setText(e.target.value)} maxLength={128}
      onKeyDown={e=>{if(e.key==='Enter'&&!e.nativeEvent.isComposing){e.preventDefault();searchPoints();}}}/>
     <button type="button" onClick={searchPoints}>搜索</button>
     <button type="button" disabled={!selected.length} onClick={()=>setSelected([])}>清空选择</button>
    </div>
    {page?.points.length>0?<div className="pc-report-points">{page.points.map(p=>{
     const checked=selected.some(s=>s.pointId===p.pointId);
     const history=p.historySelected===true?'已配置留史':p.historySelected===false?'当前未配置留史':'';
     return <label key={p.pointId}>
      <input type="checkbox" checked={checked} disabled={selected.length>=100&&!checked}
       onChange={e=>setSelected(old=>e.target.checked?[...old,p]:old.filter(s=>s.pointId!==p.pointId))}/>
      <span>{p.name||p.pointId}<small>{[p.pointId,p.unit,history].filter(Boolean).join(' · ')}</small></span>
     </label>;
    })}</div>:<p role={page?.error?'alert':'status'}>{
     page?.error||(!projectId?'等待可用工程…':!page?'正在读取点位…':page.nextAfterPointId?'本页没有匹配点位，可继续下一页。':
      hourlyValues&&selectedOnly?'没有符合条件的留史点位，可取消“只看已配置留史的点”。':
      search?'没有匹配点位，请修改搜索词。':'没有可用于此报表的点位。')
    }</p>}
    <button type="button" disabled={!after} onClick={()=>setAfter('')}>首页</button>
    <button type="button" disabled={!page?.nextAfterPointId} onClick={()=>setAfter(page.nextAfterPointId)}>下一页</button>
   </fieldset>
  </details></div>
 <button className="oc-primary hr-submit" type="submit" disabled={busy||!!unknown||!selected.length||!projectId}><FileText size={16}/>生成报表</button></div>

 {dateError&&<p id="report-date-error" role="alert">{dateError}</p>}
 <div className="hr-filter-options">
  <div className="hr-date-presets" role="group" aria-label="日期快捷选项">
   <button type="button" className="pc-control pc-control--compact" disabled={busy}
    aria-pressed={fromDate===today(1)&&throughDate===today(1)} onClick={()=>setDatePreset(1,1)}>昨天</button>
   <button type="button" className="pc-control pc-control--compact" disabled={busy}
    aria-pressed={fromDate===today(6)&&throughDate===today()} onClick={()=>setDatePreset(6,0)}>近 7 天</button>
   <span className="hr-filter-limit">每份最多 100 点、31 天</span>
  </div>
 {hourlyValues&&<details className="hr-advanced">
  <summary>取值设置</summary>
  <label>前值容差（分钟）<input required type="number" min="1" max="60" value={tolerance} onChange={e=>setTolerance(e.target.value)}/></label>
  <p>每小时取前值，最近坏值不跳过。{kind==='statistics'&&'有效格数不代表采集完整率。'}</p>
 </details>}
 </div></form>
 {task&&<section className="hr-task-result" aria-label="报表结果">
  <div className="oc-list-head hr-result-heading">
   <div><h2>{reportKinds[task.kind]}</h2><span role="status">{reportStates[task.state]}</span></div>
   {task.state==='completed'&&<div className="hr-actions">
    <button type="button" className="oc-button" disabled={busy} onClick={()=>action(download)}><FileArrowDown size={16} aria-hidden="true"/>导出 Excel</button>
    <button type="button" className="oc-button" disabled={busy||task.rowCount>2000} onClick={()=>action(print)}><Printer size={16} aria-hidden="true"/>打印</button>
   </div>}
  </div>
  <p>{task.fromDate} 至 {task.throughDate} · {task.partialPeriod?'截至生成时刻':'完整日期范围'} · 共 {task.rowCount} 行</p>
  <details className="hr-task-meta">
   <summary>任务详情</summary>
   <p>原号：{task.operationId} · 生成：{displayTime(task.generatedAt)} · 工程版本：{task.frozen?.revisionId} · 算法：{task.algorithmVersion} · {timeBasis(task.kind)}</p>
   {!['queued','running','deleted'].includes(task.state)&&<button type="button" disabled={busy} onClick={()=>setConfirmDelete(true)}>删除此报表</button>}
  </details>
  {task.errorCode&&<p role="alert">{errors[task.errorCode]||task.errorCode}。</p>}
  {task.kind!=='alarms'&&task.state==='completed'&&task.algorithmVersion!=='central-report-v3'&&
   <p>{task.kind==='statistics'&&task.algorithmVersion==='central-report-v1'
    ?'此报表保留旧版统计口径。重新生成可查看修正后的格数和历史清理影响。'
    :'此报表保留生成时的结果。重新生成可查看当前历史保留范围和清理影响。'}</p>}
  {['queued','running'].includes(task.state)&&<button type="button" disabled={busy} onClick={()=>action(async valid=>{
   const result=await client.change(task.operationId,'cancel');
   if(valid()){setTask(result);setRefresh(x=>x+1);}
  })}>取消生成</button>}
  {task.state==='completed'&&(task.rowCount>0?<>
   {task.rowCount>2000&&<p>超过 2000 行，请下载 Excel 打印。</p>}
   <div className="pc-report-results" role="region" aria-label="报表结果，可横向滚动" tabIndex="0">
    <ReportTable rows={rows} kind={task.kind}/>
   </div>
   <TablePagination label="报表结果分页" itemLabel="行" pageNumber={Math.floor(offset/100)+1} pageSize={100}
    totalCount={task.rowCount} totalPages={Math.ceil(task.rowCount/100)} disabled={busy}
    onPage={value=>setOffset(((value==='last'?Math.ceil(task.rowCount/100):value)-1)*100)}/>
  </>:<p role="status">{usesHourlyValues(task.kind)?'所选日期范围没有可展示的记录。':'所选时段内没有匹配事件。'}</p>)}
 </section>}
 </div>
 {taskListOpen&&<Dialog title="我的报表" onClose={()=>setTaskListOpen(false)} wide footer={<>
  <button type="button" className="eg-button" disabled={busy} onClick={()=>setRefresh(value=>value+1)}>刷新任务</button>
  <button type="button" className="eg-button" disabled={!listAfter} onClick={()=>setListAfter('')}>任务首页</button>
  <button type="button" className="eg-button" disabled={!nextTask} onClick={()=>setListAfter(nextTask)}>下一页</button>
 </>}>
  {tasks?.length>0?<ul className="hr-report-tasks">{tasks.map(item=><li key={item.operationId}>
   <button type="button" className="eg-button" disabled={busy} aria-current={task?.operationId===item.operationId||undefined}
    title={item.operationId} onClick={()=>{openTask(item);setTaskListOpen(false);}}>
    {reportKinds[item.kind]} · {item.fromDate} 至 {item.throughDate} · {reportStates[item.state]}
    <small>{item.createdAt?`提交于 ${displayTime(item.createdAt)} · `:''}任务号尾段 {item.operationId.slice(-8)}</small>
   </button>
  </li>)}</ul>:<p role="status">{tasks===null?(message||'正在读取报表任务…'):
   nextTask?'本页没有可查看的报表，可继续下一页。':'暂无报表任务。'}</p>}
 </Dialog>}
 {task&&confirmDelete&&<Dialog title="删除报表" onClose={()=>setConfirmDelete(false)} footer={<>
  <button type="button" className="eg-button" onClick={()=>setConfirmDelete(false)}>取消</button>
  <button type="button" className="eg-button danger" onClick={deleteReport}>确认删除</button>
 </>}>
  <p>{reportKinds[task.kind]} · {task.fromDate} 至 {task.throughDate} · 任务号尾段 {task.operationId.slice(-8)}</p>
  <p>删除后，此报表的结果和附件将无法读取。</p>
 </Dialog>}
 {printData&&<div className="pc-report-print">
  <h1>{reportKinds[printData.task.kind]}</h1>
  <p>{printData.task.fromDate} 至 {printData.task.throughDate} · 北京时间 · {timeBasis(printData.task.kind)} · {printData.task.partialPeriod?'截至生成时刻':'完整日期范围'}</p>
  <p>生成：{displayTime(printData.task.generatedAt)} · {printData.task.algorithmVersion} · {printData.task.frozen?.revisionId}</p>
  {usesHourlyValues(printData.task.kind)?<p>每小时取前值，容差 {printData.task.toleranceMinutes} 分钟。{printData.task.kind==='statistics'&&'有效格数不代表采集完整率。'}</p>:
   <p>按原接收时间筛选事件，保留原始源时标、质量和来源。</p>}
  {[...new Set(printData.rows.map(r=>r.pointId))].map(pointId=><section className="pc-report-print-group" key={pointId}>
   <h2>{printData.rows.find(r=>r.pointId===pointId)?.name||pointId}</h2>
   <ReportTable rows={printData.rows.filter(r=>r.pointId===pointId)} kind={printData.task.kind} printing/>
  </section>)}
 </div>}
 </section>;
}
