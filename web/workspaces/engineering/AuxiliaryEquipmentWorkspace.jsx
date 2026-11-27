import React,{useEffect,useMemo,useRef,useState} from 'react';
import {Check,Devices,MapPin,Plus,MagnifyingGlass,ArrowRight,ArrowsClockwise,FilePdf} from '@phosphor-icons/react';
import {EquipmentWorkspace} from './EquipmentWorkspace.jsx';
import {CadEngineeringPanel} from '../../features/screens/engineering/CadEngineeringPanel.jsx';
import {cardDefinitions,cardDefinitionForCategory} from '../../features/auxiliary/device-cards/definitions.mjs';
import {auxiliaryAsset} from '../../features/auxiliary/native-assets.mjs';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {auxiliarySections,sectionForModule} from '../../features/auxiliary/v2/navigation.mjs';
import {monitoringProfile} from '../../features/auxiliary/monitoring.mjs';
import {compatiblePoints,bindPoint,equipmentLocation,pointTypes} from '../../features/equipment/model.mjs';
import {EquipmentUnknownSave} from '../../features/equipment/EquipmentUI.jsx';
import {equipmentConfigurationState,equipmentFilterState,filteredEquipmentSelection,saveEquipmentAndLocation} from './auxiliary-equipment-workspace.mjs';
import {acquisitionPointLabel,readEquipmentPointSources} from './auxiliary-equipment-sources.mjs';
import {removeCadEquipment} from '../../features/screens/engineering/cad-engineering.mjs';
import {PdfLocationDialog} from '../../features/auxiliary/engineering/PdfLocationDialog.jsx';
import {matchAuxiliaryEquipment,applyAuxiliaryMatches,auxiliaryMatchSummary} from '../../features/auxiliary/engineering/point-equipment-matching.mjs';
import {EquipmentMatchDialog} from '../../features/auxiliary/engineering/EquipmentMatchDialog.jsx';
import {AuxiliaryBuildPath} from '../../features/auxiliary/engineering/AuxiliaryBuildPath.jsx';
import './auxiliary-equipment-workspace.css';

export function AuxiliaryEquipmentWorkspace({context}){
 const coordination=useRef({saving:false,changed:false,equipment:false,location:false}),latest=useRef(context);latest.current=context;
 const pending=(kind,value)=>{coordination.current[kind]=value;latest.current.onPendingChange?.(coordination.current.equipment||coordination.current.location||coordination.current.pdf);};
 const modelContext={...context,hideEquipmentCode:true,onPendingChange:value=>pending('equipment',value),onChanged:revision=>{if(coordination.current.saving)coordination.current.changed=true;else latest.current.onChanged?.(revision);}};
 return <EquipmentWorkspace context={modelContext} renderWorkspace={(model,advanced)=><EquipmentEditor context={context} model={model} advanced={advanced} coordination={coordination} onLocationPending={value=>pending('location',value)} onPdfPending={value=>pending('pdf',value)}/>}/>;
}
const deviceIcons={air:'air-conditioner',fan:'fan',sensor:'environment',water:'drop',smoke:'fire',manual:'fire',door:'door',infrared:'security',light:'lighting',pump:'drop',level:'drop',levelMm:'drop',sf6:'chart',pd:'chart',oil:'environment',ups:'power'};
function DeviceIcon({device,size=23}){const name=deviceIcons[cardDefinitionForCategory(device.category)?.id];return name?<img className="ae-device-icon" src={auxiliaryAsset(name+'.svg')} width={size} height={size} alt=""/>:<Devices size={size}/>;}
function EquipmentEditor({context,model:m,advanced,coordination,onLocationPending,onPdfPending}){
 const [tab,setTab]=useState(context.initialTab==='location'?'location':'config'),[query,setQuery]=useState(''),[module,setModule]=useState('all'),[filter,setFilter]=useState('all'),[userFiltered,setUserFiltered]=useState(false);
 const [location,setLocation]=useState({loaded:false,dirty:false,busy:false,blocked:false}),[saving,setSaving]=useState(false),[feedback,setFeedback]=useState(''),[advancedOpen,setAdvancedOpen]=useState(false);
 const [pdfOpen,setPdfOpen]=useState(false),[pdfLocation,setPdfLocation]=useState({key:0,screenId:''});
 const [matchReview,setMatchReview]=useState(null),[publishIntent,setPublishIntent]=useState(null);
 const [buildReview,setBuildReview]=useState('');
 const scope=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,context.epoch,context.csrfToken]);
 const latestScope=useRef(scope);latestScope.current=scope;
 useEffect(()=>{setMatchReview(null);setPublishIntent(null);},[scope,context.visible]);
 const pointRequest=useRef(''),locationRef=useRef(null),alive=useRef(true),working=useRef(false),tabRefs=useRef([]),resettingReference=useRef(false);
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;};},[]);
 useEffect(()=>{if(context.openReference?.equipmentId){resettingReference.current=true;setUserFiltered(false);m.setSelection({list:'equipment',id:context.openReference.equipmentId});setQuery('');setModule('all');setFilter('all');}if(context.initialTab){setTab(context.initialTab);setBuildReview('');}},[context.openReference?.nonce,context.initialTab]);
 const directory=m.directory,selectedDevice=m.selection?.list==='equipment'?m.selected:null;
 const locatedIds=new Set(location.locatedIds||[]),provisionalIds=new Set(location.provisionalIds||[]),knownLocations=location.loaded&&!location.failure;
 const filterState=equipmentFilterState(directory,{query,module,filter,locatedIds,provisionalIds,locationsKnown:knownLocations}),matches=filterState.items;
 const selectionLocked=pdfOpen||!!matchReview||!!publishIntent||saving||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const device=selectedDevice;
 const configurationFor=d=>equipmentConfigurationState(d,{locatedIds,provisionalIds,locationsKnown:knownLocations}),deviceState=device&&configurationFor(device);
 const totalCounts=directory?equipmentFilterState(directory,{locatedIds,provisionalIds,locationsKnown:knownLocations}).counts:null;
 const matchIds=JSON.stringify(matches.map(d=>d.equipmentId));
 useEffect(()=>{
  if(resettingReference.current){resettingReference.current=false;return;}
  if(!directory||selectionLocked||m.dirty||location.dirty||m.selection&&m.selection.list!=='equipment')return;
  if(!m.selection&&context.openReference?.equipmentId&&!userFiltered)return;
  const id=filteredEquipmentSelection(matches,m.selection?.id);
  if(id!==(m.selection?.id||''))m.setSelection(id?{list:'equipment',id}:null);
 },[matchIds,m.selection?.id,m.selection?.list,directory,selectionLocked,m.dirty,location.dirty,userFiltered,context.openReference?.nonce]);
 const [sourceInfo,setSourceInfo]=useState(null),[sourceAttempt,setSourceAttempt]=useState(0);
 const sourceKey=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,context.epoch,context.csrfToken,context.refreshVersion,context.readOnly,m.page?.revisionRowVersion,device?.equipmentId,device?.pointBindings.map(b=>b.pointId)]);
 useEffect(()=>{
  setSourceInfo(null);if(!context.visible||!device||!m.page?.revisionRowVersion)return;
  const controller=new AbortController();let stopped=false;
  readEquipmentPointSources({context,device,revisionRowVersion:m.page.revisionRowVersion,signal:controller.signal}).then(result=>{
   if(!stopped)setSourceInfo({...result,key:sourceKey});
  }).catch(error=>{if(!stopped){setSourceInfo({key:sourceKey,error:'采集来源读取失败，请重新读取。'});if(error.status===401)context.onSessionExpired?.();}});
  return()=>{stopped=true;controller.abort();};
 },[sourceKey,sourceAttempt,context.visible]);
 const sourceCatalog=context.visible&&sourceInfo?.key===sourceKey?sourceInfo:null;
 const displayPoints=[...new Map([...(sourceCatalog?.points||[]),...(m.pointVersion===m.page?.revisionRowVersion?m.points:[])].map(p=>[p.id,p])).values()];
 const pointLabel=point=>acquisitionPointLabel(point,sourceCatalog?.channelNames);
 const pointsKey=JSON.stringify([scope,context.refreshVersion,m.page?.revisionRowVersion]);
 useEffect(()=>{if(context.visible&&!context.readOnly&&directory&&m.page?.revisionRowVersion&&!m.busy&&(pointRequest.current?.key!==pointsKey||pointRequest.current?.page!==m.page)){pointRequest.current={key:pointsKey,page:m.page};void m.checkAllPoints();}},[directory,m.page,pointsKey,m.busy,context.readOnly,context.visible]);
 const completePoints=!!m.pointVersion&&m.pointVersion===m.page?.revisionRowVersion&&!m.pointCursor;
 const matching=useMemo(()=>matchAuxiliaryEquipment(directory,m.points,{complete:completePoints}),[directory,m.points,completePoints]);
 const operationBlocked=pdfOpen||saving||m.busy||location.busy||m.conflict||!!m.unknown||location.blocked||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const blocked=operationBlocked||!!matchReview||!!publishIntent;
 const editable=m.editable&&!blocked,dirty=m.dirty||location.dirty;
 const matchCurrent=context.visible&&!context.locked&&matchReview?.scope===scope&&matching.complete&&matching.signature===matchReview?.report.signature;
 function applyMatches(ids){if(!m.editable||operationBlocked||!matchCurrent)return;try{const next=applyAuxiliaryMatches(directory,m.points,matchReview.report,ids);m.update(()=>next);setMatchReview(null);setFeedback(`已应用 ${ids.length} 台设备的业务类型与角色，请保存草稿后检查并启用。`);}catch(error){setFeedback(error.message);setMatchReview(null);}}
 const pdfReason=context.readOnly?'开始编辑后可从 PDF 生成':dirty?'请先保存设备配置与位置修改':blocked?'请先处理当前操作或重新读取位置':!m.editable?'当前不可编辑':'';
 function openPdf(){if(pdfReason)return;setFeedback('');setPdfOpen(true);}
 async function pdfChanged(analysis){await m.load();if(!alive.current)return;const row=analysis?.equipment.find(d=>d.status==='matched');if(row)m.setSelection({list:'equipment',id:row.equipmentId});else if(analysis)m.setSelection(null);setPdfLocation(old=>({key:old.key+1,screenId:row?.screenId||analysis?.pages[0]?.screenId||''}));setFeedback(analysis?'平面图和自动匹配位置已保存到草稿，请继续核对与精调，发布后生效。':'图纸草稿已更新，请核对设备位置。');context.onChanged?.(context.revisionId);}
 const moduleLabel=d=>auxiliarySections.find(s=>s.id===sectionForModule(moduleFor(d)))?.label||'在线监测';
 function select(d){if(selectionLocked)return;m.setSelection({list:'equipment',id:d.equipmentId});}
 function switchTab(next){setTab(next);setAdvancedOpen(false);setBuildReview('');}
 function changeFilters(values){
  if(selectionLocked)return;
  const next=equipmentFilterState(directory,{query,module,filter,locatedIds,provisionalIds,locationsKnown:knownLocations,...values});
  const id=filteredEquipmentSelection(next.items,m.selection?.list==='equipment'?m.selection.id:'');
  m.setSelection(id?{list:'equipment',id}:null);setUserFiltered(true);setAdvancedOpen(false);
  if(Object.hasOwn(values,'query'))setQuery(values.query);if(Object.hasOwn(values,'module'))setModule(values.module);if(Object.hasOwn(values,'filter'))setFilter(values.filter);
 }
 function selectFromMap(id){if(selectionLocked)return;if(!matches.some(d=>d.equipmentId===id))changeFilters({query:'',module:'all',filter:'all'});m.setSelection({list:'equipment',id});}
 function tabKeys(event,index){if(!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;event.preventDefault();const next=event.key==='Home'?0:event.key==='End'?1:1-index;switchTab(next?'location':'config');tabRefs.current[next]?.focus();}
 async function save(){
  if(working.current||blocked||!dirty||context.readOnly)return false;working.current=true;coordination.current.saving=true;setSaving(true);setFeedback('正在保存草稿…');
  try{
   const result=await saveEquipmentAndLocation({equipmentDirty:m.dirty,locationDirty:location.dirty,saveEquipment:m.save,saveLocation:version=>locationRef.current?.save(version||m.page?.revisionRowVersion)});
   if(!alive.current)return;
   if(result.locationSaved){await m.load();setFeedback('设备配置与位置已保存到草稿，发布后生效。');}
   else if(result.equipmentSaved&&location.dirty)setFeedback('设备配置已保存；位置尚未保存，请处理位置页中的提示后继续。');
   else if(result.equipmentSaved){await locationRef.current?.load();setFeedback('设备配置已保存到草稿，发布后生效。');}
   else setFeedback('保存尚未完成，请核对下方提示。');
   return (!m.dirty||result.equipmentSaved)&&(!location.dirty||result.locationSaved);
  }catch(error){if(alive.current)setFeedback(error.message||'保存未完成，请核对当前版本。');}finally{working.current=false;coordination.current.saving=false;if(coordination.current.changed){coordination.current.changed=false;context.onChanged?.(context.revisionId);}if(alive.current)setSaving(false);}
 }
 async function checkAndEnable(){
  if(blocked||!context.canPublish||!location.loaded||location.failure)return;
  const clickedScope=scope;
  if(dirty&&!await save())return;
  if(alive.current&&latestScope.current===clickedScope)setPublishIntent(clickedScope);
 }
 async function advanceBuild(step){
  if(!editable||!directory||!completePoints||(step===4&&!knownLocations))return;
  if(dirty&&!await save())return;
  if(!alive.current||latestScope.current!==scope)return;
  if(step===3)switchTab('location');
  else setBuildReview(scope);
 }
 useEffect(()=>{
  if(!publishIntent)return;
  if(publishIntent!==scope||!context.visible||context.readOnly||m.conflict||m.unknown||location.blocked||location.failure){setPublishIntent(null);return;}
  if(saving||m.busy||location.busy||dirty||!location.loaded)return;
  setPublishIntent(null);
  if(context.canPublish)context.onPublish?.(context.revisionId);
  else setFeedback('当前无法启用，请核对编辑权限及其他未完成操作。');
 },[publishIntent,scope,context.visible,context.readOnly,context.canPublish,context.onPublish,saving,m.busy,location.busy,dirty,location.loaded,location.blocked,location.failure,m.conflict,m.unknown]);
 useEffect(()=>{if(!dirty&&!location.blocked&&!pdfOpen)return;const warn=event=>{event.preventDefault();event.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty,location.blocked,pdfOpen]);
 const matchingSummary=auxiliaryMatchSummary(matching);
 const buildPath=context.buildPath&&!context.readOnly;
 const buildStep=tab==='config'?3:buildReview===scope?5:4;
 const planCount=location.screenChoices?.length||0;
 const nextBuildDisabled=!editable||!directory||!completePoints||(buildStep>3&&!knownLocations);
 const nextBuildLabel=buildStep===3?(dirty?'保存并进入设备位置':'继续到设备位置')
   :buildStep===4?(planCount?(dirty?'保存并进入启用检查':'继续到启用检查'):'暂不配置图纸，继续'): '检查并启用';
 const status=context.readOnly?'已发布配置 · 只读':saving?'正在保存…':m.unknown||location.blocked?'结果待核验':dirty?'有未保存修改':'当前草稿';
 return <section className="ae-workspace" aria-label="设备配置与位置">
  {buildPath&&<AuxiliaryBuildPath step={buildStep}
    canOpen={step=>step<buildStep&&!blocked&&(step>2||(!dirty&&context.canOpenBuildSetup))}
    onStep={step=>step<3?context.openBuildSetup?.(context.revisionId,step):switchTab(step===3?'config':'location')}
    action={<button type="button" className="ae-primary" disabled={nextBuildDisabled||(buildStep===5&&!context.canPublish)}
      onClick={()=>void (buildStep===5?checkAndEnable():advanceBuild(buildStep))}>{nextBuildLabel}<ArrowRight size={17}/></button>}>
    {buildStep===3?(completePoints?'核对自动匹配和人工待核对项，保存后可在平面图上定位。':'先读取完整点表，再核对设备类型和业务测点。')
      :buildStep===4?(knownLocations?(planCount?`已读取 ${planCount} 张位置图，${provisionalIds.size} 台设备的位置待核对。`:'用「从 PDF 快速生成」导入图纸，也可稍后补充。'):location.failure?'请在位置页重新读取并核对位置图。':'正在核对位置图，读取完成后可继续。')
      :`当前草稿含 ${directory?.equipment.length??'—'} 台设备、${planCount} 张位置图。未定位 ${totalCounts?.unplaced??'—'} 台，位置待核对 ${provisionalIds.size} 台。启用完成后进入本站监控。`}
  </AuxiliaryBuildPath>}
  <div className="ae-tabsbar"><div role="tablist" aria-label="设备工作区">{[['config','设备配置',Devices],['location','设备位置',MapPin]].map(([id,label,Icon],i)=><button ref={el=>tabRefs.current[i]=el} key={id} id={`ae-${id}-tab`} type="button" role="tab" aria-selected={tab===id} aria-controls={`ae-${id}-panel`} tabIndex={tab===id?0:-1} disabled={buildPath&&saving} onKeyDown={e=>tabKeys(e,i)} onClick={()=>switchTab(id)}><Icon size={18}/>{label}</button>)}</div>
   <div className="ae-metrics" aria-label="设备配置统计"><span>设备 <b>{directory?.equipment.length??'—'}</b></span><span>待配置 <b className="ae-amber">{totalCounts?.pending??'—'}</b></span><span>未定位 <b>{totalCounts?.unplaced??'—'}</b></span></div>
   <div className="ae-save"><span className={dirty?'ae-amber':''} role="status">{status}</span>{context.readOnly?<button type="button" className="ae-primary" disabled={blocked||!context.canStartEditing} onClick={context.onStartEditing}>开始编辑</button>:<><button type="button" disabled={blocked||!dirty||!m.editable} onClick={()=>void save()}><Check size={17}/>保存草稿</button>{!buildPath&&context.onPublish&&<button type="button" className="ae-primary" disabled={blocked||!context.canPublish||!location.loaded||!!location.failure} title="保存当前修改，检查并发布整个工程草稿" onClick={()=>void checkAndEnable()}>检查并启用<ArrowRight size={17}/></button>}</>}</div>
  </div>
  {!context.readOnly&&(!buildPath||buildStep===3)&&directory&&(!completePoints||matching.candidates.length>0||matching.unmatched.length>0)&&<div className="ae-matching"><span>{completePoints?`必需测点齐全 ${matchingSummary.ready} 台，可部分匹配 ${matchingSummary.partial} 台，需人工核对 ${matchingSummary.unmatched} 台`:m.busy?'正在核对当前草稿点表':'点表尚未核对完整'}<small>{completePoints?'保留已有采集绑定与设备位置':m.busy?'读取完成后显示匹配结果':m.message||'点表未完整读取，请重新核对'}</small></span>{completePoints?<button disabled={blocked||!m.editable||!matching.candidates.length&&!matching.unmatched.length} onClick={()=>setMatchReview({scope,report:matching})}>核对自动匹配</button>:<button disabled={blocked||!m.editable} onClick={()=>void m.checkAllPoints()}>重新核对点表</button>}</div>}
  {(feedback||m.conflict||m.unknown)&&<p className="ae-feedback" role="status">{feedback||m.message}</p>}
  {m.unknown&&<EquipmentUnknownSave operationId={m.unknown.operationId} busy={m.busy} onVerify={()=>{setFeedback('');void m.verify();}}/>}
  {(!directory||m.conflict)&&<div className="ae-empty" role="status"><p>{m.message||'正在读取设备目录…'}</p><button disabled={m.busy||!!m.unknown||!context.revisionId} onClick={()=>void m.load()}>重新读取设备目录</button></div>}
  {directory&&<div className="ae-body"><aside className="ae-list" aria-label="设备列表"><div className="ae-list-heading"><h2>设备列表 <small>{matches.length}</small></h2><button type="button" className="ae-icon" aria-label="添加设备" disabled={!editable||!directory.stations.length} onClick={()=>{m.create('equipment');setQuery('');setModule('all');setFilter('all');switchTab('config');}}><Plus size={18}/></button></div>
   <label className="ae-search"><MagnifyingGlass size={17}/><input aria-label="搜索设备" placeholder="搜索名称或房间" value={query} disabled={selectionLocked} onChange={e=>changeFilters({query:e.target.value})}/></label>
   <select className="ae-module" aria-label="按子模块筛选" value={module} disabled={selectionLocked} onChange={e=>changeFilters({module:e.target.value})}><option value="all">全部子模块</option>{auxiliarySections.map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select>
   <div className="ae-filters">{[['all','全部'],['pending','待配置'],['unplaced','未定位']].map(([id,label])=><button key={id} type="button" aria-label={label} aria-pressed={filter===id} title={id==='all'?'当前搜索和子模块下的全部设备':id==='pending'?'基础配置未完成或尚未在平面图上定位的设备':'尚未在当前版本任意位置图放置的设备；与房间归属分别判断'} disabled={selectionLocked||id==='unplaced'&&!knownLocations} onClick={()=>changeFilters({filter:id})}>{label}<span className="ae-filter-count" aria-hidden="true">{filterState.counts[id]??'—'}</span></button>)}</div>
   <div className="ae-device-scroll">{matches.map(d=>{const state=configurationFor(d);return <button type="button" className="ae-device" key={d.equipmentId} aria-pressed={device?.equipmentId===d.equipmentId} disabled={saving||m.policyDirty||!!m.policyReference||m.scopeDirty} onClick={()=>select(d)}><DeviceIcon device={d}/><span><strong>{d.name}</strong><small>{moduleLabel(d)} · {directory.areas.find(a=>a.areaId===d.areaId)?.name||'未分配房间'}</small></span><i className={`ae-dot ${state.kind}`} role="img" aria-label={state.label} title={state.detail}/></button>;})}{!matches.length&&<div className="ae-empty"><p>{filterState.emptyMessage}</p><button onClick={()=>changeFilters({query:'',module:'all',filter:'all'})}>清除筛选</button>{!directory.stations.length&&<button disabled={!editable} onClick={()=>{m.create('stations');setAdvancedOpen(true);}}>新建站点</button>}</div>}</div>
   <div className="ae-list-foot"><span title="基础配置已核对，且已在平面图上定位"><i className="ae-dot ready"/>配置完整</span><span title="包含基础配置未完成或未定位的设备"><i className="ae-dot pending"/>待配置</span>{!knownLocations&&<span><i className="ae-dot unknown"/>待核验</span>}</div>
  </aside><div className="ae-detail">
   {device&&<header className="ae-device-heading"><div className="ae-symbol"><DeviceIcon device={device} size={28}/></div><div><h2>{device.name}</h2><p>{moduleLabel(device)}</p></div><span className={`ae-badge ${deviceState.kind}`} title={deviceState.detail}>{deviceState.label}</span><button className="ae-link ae-crosslink" type="button" onClick={()=>switchTab(tab==='config'?'location':'config')}>{tab==='config'?<><MapPin size={16}/>在位置图中查看</>:<><Devices size={16}/>返回设备配置</>}<ArrowRight size={16}/></button></header>}
   <section id="ae-config-panel" role="tabpanel" aria-labelledby="ae-config-tab" hidden={tab!=='config'} className="ae-config">
    {device?<><section className="ae-form-section"><div className="ae-section-heading"><h3>基本信息</h3><span>所属站点：{directory.stations.find(s=>s.stationId===device.stationId)?.name}</span></div><div className="ae-fields">
     <label className="ae-field-name">设备名称<input value={device.name} maxLength={128} disabled={!editable} onChange={e=>m.patch({name:e.target.value})}/></label>
     <label>设备类型<select value={cardDefinitionForCategory(device.category)?.id||''} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring} onChange={e=>m.chooseCardType(e.target.value)}><option value="">{monitoringProfile(device.auxiliaryMonitoring?.profileId)?.label||'通用设备'}</option>{cardDefinitions.map(t=><option key={t.id} value={t.id}>{t.name}</option>)}</select></label>
     <label>所属子模块<select value={sectionForModule(moduleFor(device))} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring||!!cardDefinitionForCategory(device.category)} onChange={e=>m.patch({category:e.target.value})}>{auxiliarySections.filter(s=>!s.deferred).map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select></label>
    </div>{m.typeChange&&<div className="ae-type-preview"><p>类型调整：{m.typeChange.name}，新增 {m.typeChange.added.length} 个角色槽，原绑定和属性保留。</p><button disabled={!editable} onClick={m.applyTypeChange}>应用类型调整</button></div>}
    <div className="ae-position-summary"><MapPin size={20}/><div>{equipmentLocation(directory,device)}<small>{knownLocations?(locatedIds.has(device.equipmentId)?'已在平面图上定位':'尚未在平面图上定位'):location.failure?'位置读取失败，尚未核验':'正在核验位置图'}</small></div><button type="button" className="ae-link" onClick={()=>switchTab('location')}>{locatedIds.has(device.equipmentId)?'调整位置':'去定位'}<ArrowRight size={16}/></button></div></section>
    <section className="ae-form-section"><div className="ae-section-heading"><h3>测点绑定 <small>{device.pointBindings.length} / {device.slots.length}</small></h3><button className="ae-link" disabled={blocked||context.readOnly} onClick={()=>void (device.auxiliaryMonitoring?m.checkMonitoringSources():m.checkAllPoints())}><Check size={16}/>检查绑定</button></div>
     <div className="ae-point-tools"><span>根据设备类型配置所需测点，复用已有采集点。</span>{!context.readOnly&&<button className="ae-link" disabled={blocked} onClick={()=>void m.loadPoints(!!m.pointCursor)}><ArrowsClockwise size={15}/>{m.pointCursor?'读取下一页测点':'读取采集点'}</button>}</div>
     <div className="ae-table"><table><thead><tr><th>测点角色</th><th>类型 / 单位</th><th>关联采集点</th><th>检查结果</th></tr></thead><tbody>{device.slots.map(slot=>{const binding=device.pointBindings.find(b=>b.slotId===slot.slotId),points=compatiblePoints(slot,displayPoints),boundPoint=displayPoints.find(p=>p.id===binding?.pointId);return <tr key={slot.slotId}><td>{slot.name} {slot.required&&<small>必填</small>}</td><td>{slot.allowedPointTypes.map(t=>pointTypes[t]).join(' / ')}{slot.unit&&` / ${slot.unit}`}</td><td><select aria-label={`绑定${slot.name}`} disabled={!editable||m.pointVersion!==m.page?.revisionRowVersion} value={binding?.pointId||''} onChange={e=>m.modifyEquipment(d=>({...bindPoint(d,slot.slotId,e.target.value),configurationStatus:'pending'}))}><option value="">请选择采集点</option>{binding&&!points.some(p=>p.id===binding.pointId)&&<option value={binding.pointId}>{pointLabel(boundPoint)}</option>}{points.map(p=><option key={p.id} value={p.id} title={p.name}>{pointLabel(p)}</option>)}</select></td><td>{binding?(points.some(p=>p.id===binding.pointId)?'已核验':'已绑定 · 待核验'):'待绑定'}</td></tr>;})}</tbody></table>{!device.slots.length&&<p className="ae-empty">当前设备尚未定义测点角色，可选择设备类型或在高级配置中添加。</p>}</div>
     {sourceCatalog?.error&&<p className="ae-note" role="status">{sourceCatalog.error} <button className="ae-link" onClick={()=>setSourceAttempt(n=>n+1)}>重新读取采集来源</button></p>}
     {!context.readOnly&&<label className="ae-ready"><input type="checkbox" disabled={!editable} checked={device.configurationStatus==='ready'} onChange={e=>m.patch({configurationStatus:e.target.checked?'ready':'pending'})}/>已核对必填属性与测点绑定</label>}
     {m.message&&<p className="ae-note" role="status">{m.message}</p>}
    </section></>:<div className="ae-empty" role="status">{matches.length?'请选择列表中的设备':filterState.emptyMessage}</div>}
    {(device||['stations','areas'].includes(m.selection?.list))&&<details className="ae-advanced" open={advancedOpen} onToggle={e=>setAdvancedOpen(e.currentTarget.open)}><summary>高级配置 <span>站点、区域、设备属性与专用配置</span></summary>{advancedOpen&&<div className="ae-advanced-content">{advanced}</div>}</details>}
   </section>
   <section id="ae-location-panel" role="tabpanel" aria-labelledby="ae-location-tab" hidden={tab!=='location'} className="ae-location">
    <CadEngineeringPanel key={pdfLocation.key} context={{...context,...(pdfLocation.screenId?{openReference:{...context.openReference,screenId:pdfLocation.screenId}}:{}),placement:true,canCoordinateSave:context.editable&&!context.readOnly&&!context.locked,locked:context.readOnly||pdfOpen||saving||!m.editable,sharedEquipmentSelection:true,sharedEquipmentId:device?.equipmentId||'',onEquipmentSelected:selectFromMap}} workspaceRef={locationRef} onPendingChange={onLocationPending} onWorkspaceState={setLocation} onSaved={()=>{coordination.current.changed=true;}} renderWorkspace={loc=><LocationEditor loc={loc} device={device} directory={directory} editable={editable} onRoomChange={areaId=>m.patch({areaId})} onPdf={openPdf} pdfReason={pdfReason}/>}/>
   </section>
  </div></div>}
  <footer className="ae-foot"><span>{context.readOnly?'当前已发布版本':'保存草稿后，需发布才在运行页生效'}{context.openReference?.equipmentId&&context.onReturn&&<button disabled={dirty||blocked} onClick={context.onReturn}>返回设备详情</button>}</span><details><summary>版本与恢复</summary><p>{m.page?.revisionId} · 修订 {m.page?.revisionRowVersion} · 目录 {m.page?.rowVersion}</p><button disabled={blocked||m.dirty||location.dirty} onClick={()=>{void m.load();void locationRef.current?.load();}}>刷新配置与位置</button>{m.dirty&&<button disabled={saving||m.busy} onClick={()=>void m.load()}>放弃设备配置修改</button>}</details></footer>
  {pdfOpen&&<PdfLocationDialog context={context} stationId={device?.stationId||directory?.stations[0]?.stationId} onClose={()=>setPdfOpen(false)} onChanged={pdfChanged} onPendingChange={onPdfPending}/>}
  {matchReview&&<EquipmentMatchDialog review={matchReview.report} disabled={!matchCurrent||!m.editable||operationBlocked} onClose={()=>setMatchReview(null)} onApply={applyMatches}/>}
 </section>;
}
function LocationEditor({loc:l,device,directory,editable,onRoomChange,onPdf,pdfReason}){
 const elsewhere=l.deviceScreenId&&l.deviceScreenId!==l.scene?.screenId;
 return <div className="ae-location-editor"><div className="ae-map-workspace"><div className="ae-map-toolbar"><label>位置图<select aria-label="配置位置画面" value={l.scene?.screenId||l.screenId} disabled={l.busy||l.dirty||l.blocked} onChange={e=>l.setScreenId(e.target.value)}><option value="">选择位置图</option>{l.screenChoices.map(s=><option key={s.screenId} value={s.screenId}>{s.name}</option>)}</select></label><button className="ae-pdf-button" type="button" disabled={!!pdfReason} title={pdfReason||'从 PDF 平面图生成位置底图并匹配已有设备'} onClick={onPdf}><FilePdf size={16}/>从 PDF 生成</button><label>缩放<select aria-label="底图缩放" value={l.zoom} onChange={e=>l.setZoom(e.target.value)}><option value="fit">适应画布</option>{[.5,.75,1,1.5].map(n=><option key={n} value={String(n)}>{n*100}%</option>)}</select></label></div>
  {l.scene?l.mapCanvas:l.failure||l.busy?<div className="ae-empty" role="status">{l.message}</div>:<div className="ae-pdf-empty"><FilePdf size={44}/><h3>先建立位置底图，再精确定位设备</h3><p>从 PDF 平面图生成楼层底图和大致设备位置，<br/>生成后可拖动设备或输入坐标继续调整。</p><button className="ae-primary" disabled={!!pdfReason} title={pdfReason} onClick={onPdf}><FilePdf size={17}/>从 PDF 快速生成</button><small>{pdfReason||'保留已有设备、人工位置和测点绑定'}</small></div>}
  <div className="ae-map-foot"><span>{l.scene?`${l.located.size} 台设备已定位`:'请先从工程图纸生成位置底图'}</span><label><input type="checkbox" checked={l.showLabels} onChange={e=>l.setShowLabels(e.target.checked)}/>显示编号</label></div>
 </div><aside className="ae-position-card"><h3>设备位置</h3><span className="ae-note">{device?.name||'请选择设备'}</span>{l.scene?.elements.some(e=>e.equipmentId===device?.equipmentId&&e.placementStatus==='provisional')&&<p className="ae-note ae-amber" role="status">图纸自动匹配 · 位置待复核。核对后点击“定位 / 移动设备”确认。</p>}<label>所属房间<select value={device?.areaId||''} disabled={!editable||!device} onChange={e=>onRoomChange(e.target.value)}><option value="">未分配房间</option>{directory.areas.filter(a=>a.stationId===device?.stationId).map(a=><option key={a.areaId} value={a.areaId}>{a.name}</option>)}</select></label><p className="ae-note">房间归属和图上位置随草稿一起保存。</p>
  <div className="ae-coordinates"><label>定位 X<input aria-label="定位 X" type="number" min="0" max={l.scene?.width||10000} disabled={l.locked||!device||!l.scene} value={l.position.x} onChange={e=>l.setPosition({...l.position,x:Number(e.target.value)})}/></label><label>定位 Y<input aria-label="定位 Y" type="number" min="0" max={l.scene?.height||10000} disabled={l.locked||!device||!l.scene} value={l.position.y} onChange={e=>l.setPosition({...l.position,y:Number(e.target.value)})}/></label></div>
  <button className="ae-primary" disabled={l.locked||elsewhere||!device||!l.scene||!l.directory?.equipment.some(d=>d.equipmentId===device.equipmentId)} onClick={()=>l.place(device.equipmentId,l.position)}><MapPin size={17}/>定位 / 移动设备</button>
  <button className="ae-danger" disabled={l.locked||!l.located.has(device?.equipmentId)} onClick={()=>l.change(removeCadEquipment(l.scene,device.equipmentId))}>移除当前位置</button>
  <p className="ae-note" role={l.failure?'alert':'status'}>{elsewhere?'当前设备位于其他位置图，请先保存当前修改，再选择对应位置图。':l.message}</p><button disabled={l.busy} onClick={()=>void l.load()}>{l.dirty?'放弃位置修改并重新核对':'重新读取并核对位置'}</button>
 </aside></div>;
}
