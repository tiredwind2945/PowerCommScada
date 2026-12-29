import React,{useEffect,useMemo,useRef,useState} from 'react';
import {FilePdf,FolderOpen,UploadSimple,MapPin,Check,ArrowRight,Trash} from '@phosphor-icons/react';
import {Dialog} from '../../../shared/ui/engineering-ui.jsx';
import {Tooltip} from '../../../shared/ui/Tooltip.jsx';
import {createSetupClient} from '../../project/setup-client.mjs';
import {createEquipmentClient} from '../../equipment/client.mjs';
import {CadBackgroundSvg} from '../../screens/CadBackgroundSvg.jsx';
import {drawingFolderSelection} from './drawing-folder.mjs';
import {createPdfLocationWorkflow,locationPageKey} from './pdf-location-workflow.mjs';
import './pdf-location-dialog.css';

const statusLabels={matched:'自动定位',preserved:'保留已有位置',ambiguous:'位置有歧义 · 待定位',unmatched:'未匹配 · 待定位'};
export function PdfLocationDialog({context,stationId,onClose,onChanged,onPendingChange}){
 const latest=useRef({context,onChanged,onClose,onPendingChange});latest.current={context,onChanged,onClose,onPendingChange};
 const alive=useRef(true),working=useRef(false),changed=useRef(false),fileInput=useRef(null),folderInput=useRef(null);
 const [state,setState]=useState(null),[stations,setStations]=useState([]),[station,setStation]=useState(stationId||''),[selection,setSelection]=useState(null);
 const [preview,setPreview]=useState(null),[pageCatalog,setPageCatalog]=useState([]),[selectedPages,setSelectedPages]=useState([]),[activePage,setActivePage]=useState('');
 const [busy,setBusy]=useState(false),[unknown,setUnknown]=useState(false),[failure,setFailure]=useState(false),[message,setMessage]=useState('正在读取站点和图纸…');
 const current=()=>alive.current&&latest.current.context.visible!==false&&['projectId','revisionId','epoch','actorUserId','csrfToken'].every(k=>latest.current.context[k]===context[k]);
 const client=useMemo(()=>context.setupClient||createSetupClient({...context,isCurrent:current}),[context.setupClient,context.projectId,context.revisionId,context.epoch,context.actorUserId,context.csrfToken]);
 const workflow=useMemo(()=>createPdfLocationWorkflow({client,projectId:context.projectId,isCurrent:current,onProgress:setMessage,onSaved:info=>{changed.current=true;setState(info);setSelection(null);}}),[client]);
 const permitted=context.editable&&!context.readOnly&&!context.locked;
 const locked=busy||unknown||!permitted;
 const analysis=preview?.plan.locationAnalysis;
 const selectionChanged=!!preview&&JSON.stringify([...selectedPages].sort())!==JSON.stringify(analysis.pages.map(locationPageKey).sort());
 const page=(pageCatalog.find(p=>locationPageKey(p)===activePage)||pageCatalog[0]);
 const equipmentById=new Map(analysis?.equipment.map(device=>[device.equipmentId,device]));
 const floorNames=new Map(analysis?.pages.map(floor=>[floor.screenId,floor.name]));
 async function read(){
  const [info,devices]=await Promise.all([client.read(context.revisionId),createEquipmentClient(context).draft()]);
  if(!current())return;
  if(info.revisionRowVersion!==devices.revisionRowVersion)throw Error('工程读取期间版本已变化，请重新读取。');
  setState(info);setStations(devices.directory.stations);setStation(old=>devices.directory.stations.some(s=>s.stationId===old)?old:devices.directory.stations.length===1?devices.directory.stations[0].stationId:'');
  setUnknown(!!client.pendingOperation());return info;
 }
 function fail(error){if(!current())return;setFailure(true);setMessage(error.message||'图纸处理未完成。');setUnknown(!!client.pendingOperation()||!!error.operationId);if(error.status===401)latest.current.context.onSessionExpired?.();if([401,403].includes(error.status)){setState(null);setPreview(null);setPageCatalog([]);}}
 useEffect(()=>{alive.current=true;latest.current.onPendingChange?.(true);setBusy(true);void read().then(()=>{if(current())setMessage('');}).catch(fail).finally(()=>{if(current())setBusy(false);});return()=>{alive.current=false;latest.current.onPendingChange?.(false);};},[client]);
 function choose(files){if(locked)return;try{setSelection(drawingFolderSelection(files));setPreview(null);setPageCatalog([]);setFailure(false);setMessage('');}catch(error){setSelection(null);fail(error);}}
 function showPreview(result){
  const pages=result.plan.locationAnalysis.pages;
  setPreview(result);
  if(!result.fields.locationPages){
   setPageCatalog(pages);
   setSelectedPages(pages.map(locationPageKey));
   setActivePage(old=>pages.some(p=>locationPageKey(p)===old)?old:locationPageKey(pages[0]||{}));
  }else{
   setPageCatalog(old=>old.map(p=>pages.find(n=>locationPageKey(n)===locationPageKey(p))||p));
  }
 }
 async function plan(){
  if(locked||working.current||!state||!station)return;working.current=true;setBusy(true);setFailure(false);
  try{const result=await workflow.preview(state,{stationId:station,files:selection?.selected,...(analysis?{pages:pageCatalog.filter(p=>selectedPages.includes(locationPageKey(p)))}:{})});if(!current())return;
   showPreview(result);
   const roomsAssigned=result.plan.locationAnalysis.roomsAssigned;
   setMessage(result.plan.ready?(roomsAssigned?`确认生成后，将为 ${roomsAssigned} 台设备保存所属房间。`:'请核对平面图与设备匹配结果，确认后生成。'):result.plan.issues.map(i=>i.message).join('；'));setFailure(!result.plan.ready);
  }catch(error){fail(error);}finally{working.current=false;if(current())setBusy(false);}
 }
 async function close(result){if(working.current||unknown)return;working.current=true;setBusy(true);try{if(changed.current)await latest.current.onChanged?.(result);if(current())latest.current.onClose();}catch(error){fail(error);}finally{working.current=false;if(current())setBusy(false);}}
 async function generate(){
  if(locked||working.current||selectionChanged||!preview?.plan.ready)return;working.current=true;setBusy(true);setFailure(false);
  try{await workflow.generate(preview);if(!current())return;await latest.current.onChanged?.(analysis);if(current())latest.current.onClose();}
  catch(error){
   if(!current())return;
   if(error.updatedPreview){
    const result=error.updatedPreview;
    showPreview(result);
    setFailure(!result.plan.ready);
    setMessage(result.plan.ready?error.message:result.plan.issues.map(i=>i.message).join('；')||error.message);
   }else fail(error);
  }finally{working.current=false;if(current())setBusy(false);}
 }
 async function recover(){
  if(working.current)return;working.current=true;setBusy(true);try{const recovered=await workflow.recover();if(!current())return;changed.current=true;await read();if(!current())return;setUnknown(false);setSelection(null);setPreview(null);setPageCatalog([]);setFailure(false);setMessage(recovered?'原操作已核验，请重新预览或返回设备位置查看。':'草稿已重新读取，请重新预览。');}catch(error){fail(error);}finally{working.current=false;if(current())setBusy(false);}
 }
 const canPreview=!!state&&!!station&&(!!selection||state.setup?.drawings?.some(f=>f.format==='pdf'));
 return <Dialog title={<><FilePdf size={23}/>从 PDF 快速生成</>} className={`ae-pdf-dialog ${preview?'is-preview':''}`} wide={!!preview} busy={busy||unknown} onClose={()=>void close()} footer={<><span>生成后可直接检查并启用</span><div><button disabled={busy||unknown} onClick={()=>void close()}>取消</button>{preview&&!selectionChanged&&!failure?<button className="ae-primary" disabled={locked||!preview.plan.ready} onClick={()=>void generate()}>生成平面图<ArrowRight size={16}/></button>:<button className="ae-primary" disabled={locked||!canPreview||!!analysis&&!selectedPages.length} onClick={()=>void plan()}>{preview?'重新预览所选平面':'预览识别结果'}<ArrowRight size={16}/></button>}</div></>}>
  <p className="ae-pdf-intro">生成位置底图，按图纸设备标签或测点名称里的房间自动摆放设备。</p>
  <ol className="ae-pdf-steps">{['选择图纸','预览匹配','生成平面图'].map((text,i)=><li key={text} aria-current={(preview?1:0)===i?'step':undefined}><span>{i+1}</span>{text}</li>)}</ol>
  {!preview?<div className="ae-pdf-select">
   <label className="ae-pdf-station">图纸所属站点<select aria-label="图纸所属站点" disabled={locked||!state} value={station} onChange={e=>setStation(e.target.value)}><option value="">选择站点</option>{stations.map(s=><option key={s.stationId} value={s.stationId}>{s.name}</option>)}</select></label>
   <div className="ae-pdf-drop" onDragOver={e=>e.preventDefault()} onDrop={e=>{e.preventDefault();choose([...e.dataTransfer.files]);}}><UploadSimple size={36}/><h3>选择 PDF 平面图或图纸文件夹</h3><p>支持多份图纸，自动筛选建筑平面、识别房间与设备标签。</p><div><button disabled={locked||!state} onClick={()=>fileInput.current?.click()}><FilePdf size={17}/>选择 PDF 文件</button><button disabled={locked||!state} onClick={()=>folderInput.current?.click()}><FolderOpen size={17}/>选择文件夹</button></div><small>可将 PDF 文件拖到这里 · 最多 32 份，合计 128 MiB</small><input ref={fileInput} type="file" aria-label="选择PDF文件" accept=".pdf,application/pdf" multiple hidden disabled={locked} onChange={e=>{choose([...e.target.files]);e.target.value='';}}/><input ref={folderInput} type="file" aria-label="选择图纸文件夹" webkitdirectory="" multiple hidden disabled={locked} onChange={e=>{choose([...e.target.files]);e.target.value='';}}/></div>
   {selection?<div className="ae-pdf-files"><h3>已选择 {selection.selected.length} 份 PDF</h3>{selection.selected.map(f=><div key={f.name}><FilePdf size={21}/><span title={f.webkitRelativePath||f.name}>{f.webkitRelativePath||f.name}<small>{(f.size/1024/1024).toFixed(2)} MiB</small></span><button disabled={locked} aria-label={`移除${f.name}`} onClick={()=>{const rest=selection.selected.filter(x=>x!==f);if(rest.length)choose(rest);else setSelection(null);}}><Trash size={16}/></button></div>)}{selection.ignored.length>0&&<p>已忽略 {selection.ignored.length} 个非 PDF 文件。</p>}</div>:state?.setup?.drawings?.some(f=>f.format==='pdf')&&<p className="ae-pdf-existing">当前草稿已保存 {state.setup.drawings.filter(f=>f.format==='pdf').length} 份 PDF，可直接预览或选择图纸补充。</p>}
   <p className="ae-pdf-note">预览会将所选原件保存到草稿。确认生成后写入位置图，发布后用于运行监控。</p>
  </div>:<div className="ae-pdf-preview">
   <div className="ae-pdf-counts">{[[analysis.pages.length,'平面图'],[analysis.matched,'自动定位'],[analysis.preserved,'保留已有位置'],[analysis.pending,'未定位']].map(([n,label])=><div key={label}><b>{n}</b><span>{label}</span></div>)}</div>
   <div className="ae-pdf-preview-layout"><div className="ae-pdf-plan"><div className="ae-pdf-page-list" role="group" aria-label="识别出的平面图">{pageCatalog.map(p=><div className={`ae-pdf-page-option ${page?.screenId===p.screenId?'is-active':''}`} key={p.screenId}>
    <label className="ae-pdf-page-check" title={`纳入生成：${p.name}`}><input aria-label={`生成${p.name}`} type="checkbox" disabled={locked} checked={selectedPages.includes(locationPageKey(p))} onChange={e=>setSelectedPages(old=>e.target.checked?[...old,locationPageKey(p)]:old.filter(k=>k!==locationPageKey(p)))}/><span className="ae-pdf-page-mark" aria-hidden="true"><Check size={12} weight="bold"/></span></label>
    <Tooltip content={`预览：${p.name}`} asChild><button aria-pressed={page?.screenId===p.screenId} onClick={()=>setActivePage(locationPageKey(p))}>{p.name}</button></Tooltip>
   </div>)}</div>
    {page&&<><svg className="ae-pdf-map" role="img" aria-label={`${page.name}生成预览`} viewBox={`0 0 ${page.preview.width} ${page.preview.height}`}><CadBackgroundSvg background={page.preview.cadBackground} outlineOnly/>{page.preview.elements.filter(e=>e.equipmentId).map(e=>{
     const device=equipmentById.get(e.equipmentId),added=device?.status==='matched';
     return <circle key={e.id} cx={e.x+e.width/2} cy={e.y+e.height/2} r="11" fill={added?'#246257':'#14577b'} stroke={added?'#55d9bd':'#6fb3db'} strokeWidth="2"><title>{device?.name||e.text}</title></circle>;
    })}</svg><p className="ae-pdf-legend">{!selectedPages.includes(locationPageKey(page))&&<span>当前平面未选入本次生成</span>}<span>● 保留已有位置</span><span>● 自动定位</span></p></>}
   </div><aside className="ae-pdf-matches"><h3>设备匹配</h3><p>按设备标签或唯一房间自动定位。生成后可调整设备位置。</p><div className="ae-pdf-preserved"><Check size={18}/>已有人工位置和测点绑定保留</div><div className="ae-pdf-match-list">{[...analysis.equipment].sort((a,b)=>['matched','ambiguous','unmatched','preserved'].indexOf(a.status)-['matched','ambiguous','unmatched','preserved'].indexOf(b.status)).map(d=><div key={d.equipmentId}><MapPin size={17}/><span>{d.name}<small>{statusLabels[d.status]} · {d.pointCount} 个绑定点</small>{d.label&&<small>{[floorNames.get(d.screenId),`${d.matchMethod==='room'?'按房间':'按设备标签'} ${d.label}`].filter(Boolean).join(' · ')}</small>}</span></div>)}</div></aside></div>
   {selectionChanged&&<p className="ae-pdf-note">平面选择已变化，请重新预览以核对匹配数量和位置。</p>}
   <button className="ae-link" disabled={locked} onClick={()=>{setPreview(null);setPageCatalog([]);setMessage('');}}>重新选择图纸或站点</button>
   {preview.plan.warnings?.map((w,i)=><p className="ae-pdf-note" key={i}>{w.message}</p>)}
  </div>}
  {message&&<p className={`ae-pdf-message ${failure?'is-error':''}`} role={failure?'alert':'status'}>{message}</p>}{unknown&&<button disabled={busy} onClick={()=>void recover()}>核验原操作</button>}{failure&&!unknown&&!busy&&<button onClick={()=>void recover()}>重新读取草稿</button>}
 </Dialog>;
}
