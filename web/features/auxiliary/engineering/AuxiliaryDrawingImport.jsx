import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createSetupClient} from '../../project/setup-client.mjs';
import {createEngineeringSetupCommands,engineeringSetupFields} from '../../project/engineering-setup-commands.mjs';
import {createEquipmentClient} from '../../equipment/client.mjs';
import {CadEngineeringPanel} from '../../screens/engineering/CadEngineeringPanel.jsx';
import {HelpTooltip} from '../../../shared/ui/Tooltip.jsx';
import '../../../shared/ui/engineering-task.css';
import './drawing-import.css';
import {drawingFolderSelection,appendDrawingFolder} from './drawing-folder.mjs';

export function AuxiliaryDrawingImport({context,onClose,onPendingChange,onSaved}){
 const alive=useRef(true),working=useRef(false),callbacks=useRef({context,onPendingChange,onSaved});callbacks.current={context,onPendingChange,onSaved};
 const [state,setState]=useState(null),[directory,setDirectory]=useState(null),[station,setStation]=useState(''),[selection,setSelection]=useState(null);
 const [busy,setBusy]=useState(false),[editorPending,setEditorPending]=useState(false),[unknown,setUnknown]=useState(false),[failure,setFailure]=useState(false),[message,setMessage]=useState('正在读取当前站点…');
 const [report,setReport]=useState(null),[editor,setEditor]=useState(false),[editorKey,setEditorKey]=useState(0);
 const current=()=>alive.current&&callbacks.current.context.projectId===context.projectId&&callbacks.current.context.revisionId===context.revisionId&&callbacks.current.context.epoch===context.epoch&&callbacks.current.context.actorUserId===context.actorUserId;
 const client=useMemo(()=>context.setupClient||createSetupClient({...context,isCurrent:current}),[context.setupClient,context.projectId,context.revisionId,context.actorUserId,context.csrfToken,context.epoch]);
 const commands=useMemo(()=>createEngineeringSetupCommands({client,isCurrent:current}),[client]);
 const locked=busy||editorPending||unknown||context.locked;
 useEffect(()=>{callbacks.current.onPendingChange?.(busy||editorPending||unknown||!!selection);},[busy,editorPending,unknown,selection]);
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;callbacks.current.onPendingChange?.(false);};},[]);
 function error(e){if(!current())return;setFailure(true);setMessage(e.message||'图纸处理未完成。');setUnknown(!!client.pendingOperation()||!!e.operationId);if([401,403].includes(e.status)){setDirectory(null);setReport(null);setEditor(false);}if(e.status===401)callbacks.current.context.onSessionExpired?.();}
 async function read(){
  const [info,devices]=await Promise.all([client.read(context.revisionId),createEquipmentClient(context).draft()]);
  if(!current())return;
  if(info.revisionRowVersion!==devices.revisionRowVersion)throw Error('读取期间工程版本变化，请刷新。');
  setState(info);setDirectory(devices.directory);setStation(old=>devices.directory.stations.some(s=>s.stationId===old)?old:devices.directory.stations.length===1?devices.directory.stations[0].stationId:'');
  setUnknown(!!client.pendingOperation());return info;
 }
 useEffect(()=>{if(context.revisionId)void read().then(()=>{if(current())setMessage('');}).catch(error);},[client,context.revisionId]);
 function select(files){try{setSelection(drawingFolderSelection(files));setReport(null);setEditor(false);setFailure(false);setMessage('');}catch(e){error(e);}}
 async function generate(){
  if(locked||working.current||!state||!station)return;working.current=true;setBusy(true);setFailure(false);setEditor(false);setReport(null);
  try{
   let info=state;
   if(selection){const setup=await appendDrawingFolder(info,selection.selected,client,current,setMessage);setMessage('正在保存图纸原件…');({state:info}=await commands.save(info,setup));if(!current())return;setState(info);setSelection(null);}
   setMessage('正在提取轮廓与识别设备标签，请稍候…');
   const fields={...engineeringSetupFields(info),stationId:station};
   const plan=await client.plan({...fields,stage:'locations'});if(!current())return;
   setReport(plan);
   if(!plan.ready)throw Error(plan.issues.map(i=>i.message).slice(0,3).join('；'));
   setMessage('正在保存当前站平面图与位置候选…');
   const saved=await commands.generate(fields,plan,'locations');if(!current())return;setState(saved.state);
   setMessage('平面图已保存到草稿。自动匹配位置待复核，发布后用于运行监控。');setEditorKey(k=>k+1);setEditor(true);callbacks.current.onSaved?.(saved.state);
  }catch(e){error(e);}finally{working.current=false;if(current())setBusy(false);}
 }
 async function recover(){
  if(working.current)return;working.current=true;setBusy(true);
  try{const recovered=await commands.recover();if(!current())return;await read();setUnknown(false);setSelection(null);setFailure(false);setMessage('原操作和草稿已核验，请继续检查平面图。');setEditor(true);setEditorKey(k=>k+1);if(recovered)callbacks.current.onSaved?.(recovered.state);}catch(e){error(e);}finally{working.current=false;if(current())setBusy(false);}
 }
 if(!context.revisionId)return <section className="pc-task-host"><p>请先创建当前工程的编辑草稿，再导入图纸。</p><button type="button" onClick={context.onStartEditing}>修改工程配置</button><button type="button" onClick={onClose}>返回采集配置</button></section>;
 return <section className="pc-task-host aux-drawing-import" aria-label="站点平面图">
  <div className="pc-task-toolbar"><button type="button" disabled={busy||editorPending||unknown} onClick={onClose}>返回采集配置</button><h2>站点平面图</h2><HelpTooltip label="图纸生成说明" content="选择当前站的PDF文件夹，自动筛选建筑平面并保留相对比例。唯一编号或名称匹配为待复核位置，歧义设备不自动落位；原件、人工位置及点绑定保持。"/></div>
  <div className="ps-toolbar"><label>当前站<select aria-label="图纸所属站点" disabled={locked||!directory} value={station} onChange={e=>{setStation(e.target.value);setReport(null);setEditor(false);}}><option value="">选择站点</option>{directory?.stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}</select></label>
   <label>选择图纸文件夹<input aria-label="选择图纸文件夹" type="file" webkitdirectory="" multiple disabled={locked||!state} onChange={e=>{select([...e.target.files]);e.target.value='';}}/></label>
   <label>选择PDF文件<input aria-label="选择PDF文件" type="file" accept=".pdf" multiple disabled={locked||!state} onChange={e=>{select([...e.target.files]);e.target.value='';}}/></label>
   <button type="button" className="pc-control pc-control--primary" disabled={locked||!station||!state||(!selection&&!state.setup?.drawings.some(f=>f.format==='pdf'))} onClick={()=>void generate()}>生成平面图并匹配已有设备</button>
   {selection&&<button type="button" disabled={locked} onClick={()=>setSelection(null)}>取消选择</button>}
   {!selection&&state&&<button type="button" disabled={locked} onClick={()=>{setEditor(true);setEditorKey(k=>k+1);}}>查看已有平面图</button>}
  </div>
  {selection&&<details open><summary>已选择 {selection.selected.length} 份PDF · 忽略 {selection.ignored.length} 个其他文件</summary><ul>{selection.selected.map(f=><li key={f.name}>{f.webkitRelativePath||f.name}</li>)}</ul></details>}
  {message&&<p className="pc-task-feedback" role={failure?'alert':'status'}>{message}</p>}
  {unknown&&<button type="button" disabled={busy} onClick={()=>void recover()}>核验原操作</button>}
  {report?.locationAnalysis&&<><div className="pc-task-counts"><span>平面图 {report.locationAnalysis.pages.length}</span><span>自动匹配 {report.locationAnalysis.matched}</span><span>保留位置 {report.locationAnalysis.preserved}</span><span>待定位 {report.locationAnalysis.pending}</span></div>
   {report.warnings?.map((w,i)=><p key={i} role="status">{w.message}</p>)}
   <details><summary>设备匹配结果（{report.locationAnalysis.equipment.length}）</summary><div className="ps-map-table"><table><thead><tr><th>已有设备</th><th>绑定点数</th><th>位置结果</th><th>图纸标签</th></tr></thead><tbody>{report.locationAnalysis.equipment.map(d=><tr key={d.equipmentId}><td>{d.name}</td><td>{d.pointCount}</td><td>{{matched:'自动匹配 · 待复核',preserved:'保留已有位置',ambiguous:'多处匹配 · 待定位',unmatched:'无唯一标签 · 待定位'}[d.status]}</td><td>{d.label||'—'}</td></tr>)}</tbody></table></div></details></>}
  {editor&&<CadEngineeringPanel key={editorKey} context={{...context,business:'auxiliary',placement:true,openReference:{screenId:report?.locationAnalysis?.pages[0]?.screenId||''},locked:busy||unknown||context.locked}} onPendingChange={setEditorPending} onSaved={async()=>{try{const info=await read();if(info)callbacks.current.onSaved?.(info);}catch(e){error(e);}}}/>}
 </section>;
}
