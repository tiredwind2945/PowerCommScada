import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {Check,Devices,MapPin,Plus,MagnifyingGlass,ArrowRight,ArrowsClockwise,FilePdf,CaretDown} from '@phosphor-icons/react';
import {EquipmentWorkspace} from './EquipmentWorkspace.jsx';
import {CadEngineeringPanel} from '../../features/screens/engineering/CadEngineeringPanel.jsx';
import {cardDefinitions,cardDefinitionForCategory} from '../../features/auxiliary/device-cards/definitions.mjs';
import {auxiliaryAsset} from '../../features/auxiliary/native-assets.mjs';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {auxiliarySections,sectionForModule} from '../../features/auxiliary/v2/navigation.mjs';
import {monitoringProfile} from '../../features/auxiliary/monitoring.mjs';
import {compatiblePoints,bindPoint,pointTypes,equipmentLocation} from '../../features/equipment/model.mjs';
import {EquipmentUnknownSave} from '../../features/equipment/EquipmentUI.jsx';
import {equipmentBindingState,equipmentRoom,equipmentPositionState,equipmentFilterState,filteredEquipmentSelection,nextPendingEquipment,saveEquipmentAndLocation} from './auxiliary-equipment-workspace.mjs';
import {acquisitionPointLabel,readEquipmentPointSources} from './auxiliary-equipment-sources.mjs';
import {confirmCadEquipmentPosition,removeCadEquipment} from '../../features/screens/engineering/cad-engineering.mjs';
import {PdfLocationDialog} from '../../features/auxiliary/engineering/PdfLocationDialog.jsx';
import {matchAuxiliaryEquipment,applyAuxiliaryMatches} from '../../features/auxiliary/engineering/point-equipment-matching.mjs';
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
const allDevices=['all','全部','当前搜索和子模块下的全部设备'];
const configurationFilters=[allDevices,['bound','已绑点','已关联至少一个采集点'],['unbound','未绑点','尚未关联采集点']];
const locationFilters=[allDevices,['assigned','已分配房间','设备目录中已有房间归属'],['unassigned','未分配房间','设备目录中尚未分配房间']];
const bindingLegend=[['ready','必需测点已绑齐'],['pending','未绑或部分绑点']];
const defaultFilter=tab=>tab==='location'?'unassigned':'unbound';
function DeviceIcon({device,size=23}){const name=deviceIcons[cardDefinitionForCategory(device.category)?.id];return name?<img className="ae-device-icon" src={auxiliaryAsset(name+'.svg')} width={size} height={size} alt=""/>:<Devices size={size}/>;}
function EquipmentEditor({context,model:m,advanced,coordination,onLocationPending,onPdfPending}){
 const [tab,setTab]=useState(context.initialTab==='location'?'location':'config'),[query,setQuery]=useState(''),[module,setModule]=useState('all'),[filter,setFilter]=useState(()=>defaultFilter(context.initialTab)),[userFiltered,setUserFiltered]=useState(false);
 const [location,setLocation]=useState({loaded:false,dirty:false,busy:false,blocked:false}),[saving,setSaving]=useState(false),[feedback,setFeedback]=useState(''),[advancedOpen,setAdvancedOpen]=useState(false);
 const [roomChoice,setRoomChoice]=useState(null);
 const [pdfOpen,setPdfOpen]=useState(false),[pdfLocation,setPdfLocation]=useState({key:0,screenId:''});
 const [matchReview,setMatchReview]=useState(null),[publishIntent,setPublishIntent]=useState(null);
 const [buildReview,setBuildReview]=useState(false);
 const [deferredMatch,setDeferredMatch]=useState(null);
 const scope=JSON.stringify([context.projectId,context.revisionId,context.actorUserId,context.epoch,context.csrfToken]);
 const latestScope=useRef(scope);latestScope.current=context.visible?scope:null;
 useEffect(()=>{setMatchReview(null);setPublishIntent(null);setBuildReview(false);},[scope,context.visible]);
 const pointRequest=useRef(''),locationRef=useRef(null),alive=useRef(true),working=useRef(false),tabRefs=useRef([]),resettingReference=useRef(false);
 const deviceList=useRef(null),nextEquipmentSelection=useRef('');
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;};},[]);
 useEffect(()=>{
  if(context.openReference?.equipmentId){resettingReference.current=true;setUserFiltered(false);m.setSelection({list:'equipment',id:context.openReference.equipmentId});setQuery('');setModule('all');setFilter('all');}
  else if(context.initialTab&&context.initialTab!==tab)setFilter(defaultFilter(context.initialTab));
  if(context.initialTab)setTab(context.initialTab);
 },[context.openReference?.nonce,context.initialTab]);
 const directory=m.directory,selectedDevice=m.selection?.list==='equipment'?m.selected:null;
 const locatedIds=new Set(location.locatedIds||[]),provisionalIds=new Set(location.provisionalIds||[]),knownLocations=location.loaded&&!location.failure;
 const positionEvidence={locatedIds,provisionalIds,locationsKnown:knownLocations};
 const filters=tab==='config'?configurationFilters:locationFilters;
 const requestedFilter=filters.some(([id])=>id===filter)?filter:defaultFilter(tab);
 const activeFilter=!userFiltered&&requestedFilter==='unbound'&&directory?.equipment.length&&
   directory.equipment.every(device=>device.pointBindings.length)?'all':requestedFilter;
 const filterState=equipmentFilterState(directory,{query,module,filter:activeFilter,...positionEvidence}),matches=filterState.items;
 useEffect(()=>{
  if(!userFiltered&&activeFilter==='all'&&filter==='unbound'&&tab==='config')setFilter('all');
 },[activeFilter,filter,userFiltered,tab]);
 const selectionLocked=pdfOpen||!!matchReview||!!publishIntent||saving||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const device=selectedDevice;
 useEffect(()=>{setRoomChoice(null);},[scope,tab,device?.equipmentId,activeFilter]);
 const stateFor=d=>tab==='config'?equipmentBindingState(d):equipmentPositionState(d,positionEvidence);
 const deviceState=device&&stateFor(device);
 const totalCounts=directory?equipmentFilterState(directory,positionEvidence).counts:null;
 const matchIds=JSON.stringify(matches.map(d=>d.equipmentId));
 useEffect(()=>{
  if(resettingReference.current){resettingReference.current=false;return;}
  if(!directory||selectionLocked||m.dirty||location.dirty||m.selection&&m.selection.list!=='equipment')return;
  if(!m.selection&&context.openReference?.equipmentId&&!userFiltered)return;
  const id=filteredEquipmentSelection(matches,m.selection?.id);
  if(id!==(m.selection?.id||''))m.setSelection(id?{list:'equipment',id}:null);
 },[matchIds,m.selection?.id,m.selection?.list,directory,selectionLocked,m.dirty,location.dirty,userFiltered,context.openReference?.nonce]);
 useEffect(()=>{
  if(nextEquipmentSelection.current&&nextEquipmentSelection.current===device?.equipmentId){
   deviceList.current?.querySelector('.ae-device[aria-pressed="true"]')?.scrollIntoView({block:'nearest'});
   nextEquipmentSelection.current='';
  }
 },[tab,device?.equipmentId]);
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
 const pointReview=m.matchingPointReview;
 useEffect(()=>{
  if(tab!=='config'||!context.visible||context.readOnly||!m.editable||!directory||!m.page) return;
  if(pointRequest.current?.key===m.matchingKey&&pointRequest.current?.page===m.page) return;
  pointRequest.current={key:m.matchingKey,page:m.page};
  void m.reviewMatchingPoints();
 },[tab,directory,m.page,m.matchingKey,m.editable,context.readOnly,context.visible]);
 const completePoints=!!pointReview&&!pointReview.cursor;
 const morePoints=!!pointReview?.cursor;
 const matching=useMemo(()=>matchAuxiliaryEquipment(directory,pointReview?.boundPoints||[],{complete:completePoints}),[directory,pointReview,completePoints]);
 const directoryEditBlocked=pdfOpen||saving||m.busy||m.conflict||!!m.unknown||location.blocked||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const operationBlocked=directoryEditBlocked||location.busy;
 const blocked=operationBlocked||!!matchReview||!!publishIntent;
 const editable=m.editable&&!blocked,dirty=m.dirty||location.dirty;
 const roomEditable=m.editable&&!context.locked&&!directoryEditBlocked&&!matchReview&&!publishIntent;
 const noLocationPlans=location.loaded&&!location.busy&&!location.failure&&!location.screenChoices?.length;
 useEffect(()=>{
  if(!noLocationPlans||!roomEditable||tab!=='location'||!roomChoice||roomChoice.equipmentId!==device?.equipmentId)return;
  if(equipmentRoom(directory,{...device,areaId:roomChoice.areaId}))m.patch({areaId:roomChoice.areaId});
  setRoomChoice(null);
 },[noLocationPlans,roomEditable,tab,roomChoice,directory,device]);
 const matchCurrent=context.visible&&!context.locked&&matchReview?.scope===scope&&matchReview.page===m.page
  &&matching.complete&&matching.signature===matchReview.report.signature;
 function openMatchReview(){
  if(!editable||!matching.complete)return;
  setMatchReview({scope,page:m.page,report:matching});
 }
 async function applyMatches(ids){
  if(!ids.length||working.current||!m.editable||operationBlocked||publishIntent||!matchCurrent)return;
  const {report}=matchReview;
  try{
   const next=applyAuxiliaryMatches(directory,pointReview.boundPoints,report,ids);
   m.update(()=>next);
   setMatchReview(null);
   const selected=new Set(ids);
   const remaining=report.unmatched.length+report.candidates.filter(row=>row.missing.length||!selected.has(row.equipmentId)).length;
   if(await save(next)&&alive.current&&latestScope.current===scope)enterBuildLocation(remaining);
  }catch(error){setFeedback(error.message);setMatchReview(null);}
 }
 const pdfReason=context.readOnly?'开始编辑后可从 PDF 生成':dirty?'请先保存设备配置与位置修改':blocked?'请先处理当前操作或重新读取位置':!m.editable?'当前不可编辑':'';
 function openPdf(){if(pdfReason)return;setFeedback('');setPdfOpen(true);}
 async function pdfChanged(analysis){
  await m.load();
  if(!alive.current||latestScope.current!==scope)return;
  const matched=analysis?.equipment.find(device=>device.status==='matched');
  const screenId=matched?.screenId||analysis?.pages[0]?.screenId||'';
  if(screenId){
   setQuery('');setModule('all');setFilter(defaultFilter('location'));
  }
  setPdfLocation(old=>({key:old.key+1,screenId}));
  setFeedback(analysis?'平面图和自动定位结果已保存到草稿。':'图纸草稿已更新。');
  context.onChanged?.(context.revisionId);
 }
 const moduleLabel=d=>auxiliarySections.find(s=>s.id===sectionForModule(moduleFor(d)))?.label||'在线监测';
 function select(d){if(selectionLocked)return;m.setSelection({list:'equipment',id:d.equipmentId});}
 function switchTab(next,keepDevice=false){
  if(next!==tab){
   if(next==='location'&&m.cancelMatchingReview())pointRequest.current=null;
   if(context.buildPath)context.onBuildTabChange?.(next);
   const initial=next==='config'&&!filterState.counts.unbound?'all':defaultFilter(next);
   if(!keepDevice&&!selectionLocked)changeFilters({filter:initial});
   else setFilter(keepDevice?'all':initial);
  }
  setTab(next);setBuildReview(false);setAdvancedOpen(false);
 }
 function changeFilters(values){
  if(selectionLocked)return;
  const next=equipmentFilterState(directory,{query,module,filter:activeFilter,...positionEvidence,...values});
  const id=filteredEquipmentSelection(next.items,m.selection?.list==='equipment'?m.selection.id:'');
  m.setSelection(id?{list:'equipment',id}:null);setUserFiltered(true);setAdvancedOpen(false);
  if(Object.hasOwn(values,'query'))setQuery(values.query);if(Object.hasOwn(values,'module'))setModule(values.module);if(Object.hasOwn(values,'filter'))setFilter(values.filter);
 }
 function selectFromMap(id){if(selectionLocked)return;if(!matches.some(d=>d.equipmentId===id))changeFilters({query:'',module:'all',filter:'all'});m.setSelection({list:'equipment',id});}
 function advanceEquipment(id,isPending){
  const {items}=equipmentFilterState(directory,{query,module});
  const next=nextPendingEquipment(items,id,isPending);
  if(next){nextEquipmentSelection.current=next;m.setSelection({list:'equipment',id:next});}
  else if(!items.some(item=>item.equipmentId===id&&isPending(item)))m.setSelection(null);
 }
 function roomForPosition(item){
  if(!item)return '';
  const candidate=roomChoice?.equipmentId===item.equipmentId?{...item,areaId:roomChoice.areaId}:item;
  return equipmentRoom(directory,candidate)?.areaId||'';
 }
 function changePositionRoom(areaId){
  if(!roomEditable||!device)return;
  if(!noLocationPlans&&areaId&&!equipmentRoom(directory,device)){
   setRoomChoice({equipmentId:device.equipmentId,areaId});
  }else{
   setRoomChoice(null);
   if(areaId!==device.areaId)m.patch({areaId});
  }
 }
 function canPositionEquipment(id,draggingMarker=false){
  if(!editable||tab!=='location')return false;
  const item=directory?.equipment.find(item=>item.equipmentId===id);
  // An existing marker can be dragged once its room selection is confirmed.
  return draggingMarker?!!item&&!!equipmentRoom(directory,item):!!roomForPosition(item);
 }
 function onPositionPlaced(id){
  if(device?.equipmentId!==id||!canPositionEquipment(id))return false;
  if(roomChoice?.equipmentId===id){m.patch({areaId:roomChoice.areaId});setRoomChoice(null);}
  if(activeFilter!=='unassigned')return false;
  advanceEquipment(id,item=>item.equipmentId!==id&&!equipmentRoom(directory,item));
  return true;
 }
 function changePointBinding(slotId,pointId){
  const updated=bindPoint(device,slotId,pointId);
  if(updated===device)return;
  m.modifyEquipment(()=>({...updated,configurationStatus:'pending'}));
  if(tab==='config'&&activeFilter==='unbound'&&pointId&&equipmentBindingState(device).kind==='pending'&&equipmentBindingState(updated).kind==='ready'){
   advanceEquipment(device.equipmentId,item=>item.equipmentId!==device.equipmentId&&!item.pointBindings.length);
  }
 }
 function tabKeys(event,index){if(!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;event.preventDefault();const next=event.key==='Home'?0:event.key==='End'?1:1-index;switchTab(next?'location':'config');tabRefs.current[next]?.focus();}
 async function save(matchedDirectory){
  const equipmentDirty=m.dirty||!!matchedDirectory;
  if(working.current||operationBlocked||publishIntent||matchReview&&!matchedDirectory
   ||!m.editable||(!equipmentDirty&&!location.dirty))return false;
  working.current=true;coordination.current.saving=true;setSaving(true);setFeedback('正在保存草稿…');
  try{
   const result=await saveEquipmentAndLocation({equipmentDirty,locationDirty:location.dirty,
    saveEquipment:()=>m.save(matchedDirectory),saveLocation:version=>locationRef.current?.save(version||m.page?.revisionRowVersion)});
   if(!alive.current)return;
   if(result.locationSaved){await m.load();setFeedback('设备配置与位置已保存到草稿，发布后生效。');}
   else if(result.equipmentSaved&&location.dirty)setFeedback('设备配置已保存；位置尚未保存，请处理位置页中的提示后继续。');
   else if(result.equipmentSaved){await locationRef.current?.load();setFeedback('设备配置已保存到草稿，发布后生效。');}
   else setFeedback('保存尚未完成，请核对下方提示。');
   return (!equipmentDirty||result.equipmentSaved)&&(!location.dirty||result.locationSaved);
  }catch(error){if(alive.current)setFeedback(error.message||'保存未完成，请核对当前版本。');}finally{working.current=false;coordination.current.saving=false;if(coordination.current.changed){coordination.current.changed=false;context.onChanged?.(context.revisionId);}if(alive.current)setSaving(false);}
 }
 async function checkAndEnable(){
  if(blocked||context.locked||!context.canPublish||!location.loaded||location.failure)return;
  if(context.buildPath&&!location.screenChoices?.length)return;
  const clickedScope=scope;
  if(dirty&&!await save())return;
  if(alive.current&&latestScope.current===clickedScope)setPublishIntent(clickedScope);
 }
 async function advanceBuild(){
  if(!editable||context.locked||!directory)return;
  if(tab==='location'&&(!knownLocations||!location.screenChoices?.length))return;
  if(dirty&&!await save())return;
  if(!alive.current||latestScope.current!==scope)return;
  if(tab==='location'){setBuildReview(true);return;}
  enterBuildLocation(completePoints?matching.candidates.length+matching.unmatched.length:null);
 }
 async function openBuildPdf(){
  if(!editable||context.locked||!directory||!knownLocations)return;
  if(dirty&&!await save())return;
  if(!alive.current||latestScope.current!==scope)return;
  setFeedback('');setPdfOpen(true);
 }
 function enterBuildLocation(remaining){
  setDeferredMatch(remaining===0?null:{scope,remaining});
  switchTab('location');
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
 const buildPath=context.buildPath&&!context.readOnly;
 const planCount=location.screenChoices?.length||0;
 useEffect(()=>{if(!knownLocations||!planCount)setBuildReview(false);},[knownLocations,planCount]);
 const buildStep=tab==='config'?3:buildReview?5:4;
 const showBuildMatchAction=buildPath&&buildStep===3&&completePoints&&(matching.candidates.length>0||matching.unmatched.length>0);
 const deferredMatchNotice=deferredMatch?.scope!==scope?'':deferredMatch.remaining===null
  ?'设备自动匹配待核对。':`还有 ${deferredMatch.remaining} 台设备的业务匹配待核对。`;
 const buildPdfEntry=buildPath&&buildStep===4&&!planCount;
 const showEnableStep=buildStep===5;
 const buildPdfReason=context.locked?'请先处理当前操作':!editable||!directory||!knownLocations?pdfReason||'请先完成设备与位置资料读取':'';
 const positionCounts=`未定位 ${totalCounts?.unplaced??'—'} 台${totalCounts?.provisional?`，位置待复核 ${totalCounts.provisional} 台`:''}。`;
 const drawingHint=knownLocations
  ?(planCount?`已有 ${planCount} 张位置图。${positionCounts}`:'点击中间 PDF 区域导入平面图，完成后进入下一步。')
  :location.failure?'请重新读取位置图。':'正在读取位置图…';
 const nextBuildDisabled=!editable||context.locked||!directory||(buildStep!==3&&(!knownLocations||!planCount));
 const positionLegend=[['ready','已定位'],['pending',totalCounts?.provisional?'未定位或待复核':'未定位']];
 const status=context.readOnly?'已发布配置 · 只读':saving?'正在保存…':m.unknown||location.blocked?'结果待核验':dirty?'有未保存修改':'当前草稿';
 return <section className={`ae-workspace${buildPath?'':' pc-module-page'}`} aria-label="设备配置与位置">
  {buildPath&&<AuxiliaryBuildPath step={buildStep}
    canOpen={step=>step<buildStep&&!blocked&&(step>2||(!dirty&&context.canOpenBuildSetup))}
    onStep={step=>step<3?context.openBuildSetup?.(context.revisionId,step):switchTab(step===3?'config':'location')}
    secondaryAction={showBuildMatchAction?<button type="button" className="ae-link ae-match-action" disabled={!editable}
      onClick={openMatchReview}>核对业务匹配建议（可选）</button>:undefined}
    enableAction={showEnableStep?{disabled:nextBuildDisabled||!context.canPublish,onClick:checkAndEnable}:undefined}
    action={!showEnableStep&&<button type="button" className="ae-primary" disabled={nextBuildDisabled} aria-busy={saving}
      title="保存当前修改后进入下一步" onClick={()=>void advanceBuild()}>{saving?'正在保存…':'下一步'}<ArrowRight size={17} aria-hidden="true"/></button>}>
    {buildStep===3?(dirty?'点击“下一步”保存当前修改并进入设备位置。':'进入设备位置导入图纸。')
      :drawingHint+(buildStep===4&&dirty?'点击“下一步”保存当前修改。':'')+deferredMatchNotice}
  </AuxiliaryBuildPath>}
  <div className="ae-tabsbar pc-module-header"><div className="pc-tabs" role="tablist" aria-label="设备工作区">{[['config','设备配置',Devices],['location','设备位置',MapPin]].map(([id,label,Icon],i)=><button className="pc-tab" ref={el=>tabRefs.current[i]=el} key={id} id={`ae-${id}-tab`} type="button" role="tab" aria-selected={tab===id} aria-controls={`ae-${id}-panel`} tabIndex={tab===id?0:-1} disabled={buildPath&&saving} onKeyDown={e=>tabKeys(e,i)} onClick={()=>switchTab(id)}><Icon aria-hidden="true"/>{label}</button>)}</div>
   <div className="ae-metrics" aria-label={tab==='config'?'设备绑定统计':'设备房间统计'}>{filters.map(([id,label])=><span key={id}>
    {id==='all'?'设备':label} <b className={id==='unbound'||id==='unassigned'?'ae-amber':undefined}>{directory?filterState.counts[id]:'—'}</b>
   </span>)}</div>
   {buildPath&&<div className="ae-save"><span className={dirty?'ae-amber':''} role="status">{status}</span></div>}
  </div>
  <div className="ae-module-content pc-module-body">
  {buildPath&&buildStep===3&&directory&&!completePoints&&<div className="ae-matching">
   <span role="status">{m.reviewingMatchingPoints?'正在读取业务匹配建议':morePoints?`设备匹配待核对 · 已读取 ${pointReview.readCount} 点`:'点表尚未核对完整'}
    <small>{m.message||'点表未完整读取，请重新核对'}</small></span>
   <button type="button" disabled={!editable||m.reviewingMatchingPoints} onClick={()=>void m.reviewMatchingPoints()}>{morePoints?'继续读取下一批':'重新核对点表'}</button>
  </div>}
  {(feedback||m.conflict||m.unknown)&&<p className="ae-feedback" role="status">{feedback||m.message}</p>}
  {m.unknown&&<EquipmentUnknownSave operationId={m.unknown.operationId} busy={m.busy} onVerify={()=>{setFeedback('');void m.verify();}}/>}
  {(!directory||m.conflict)&&<div className="ae-empty" role="status"><p>{m.message||'正在读取设备目录…'}</p><button disabled={m.busy||!!m.unknown||!context.revisionId} onClick={()=>void m.load()}>重新读取设备目录</button></div>}
  {directory&&<div className="ae-body"><aside className="ae-list" aria-label="设备列表"><div className="ae-list-heading"><h2>设备列表 <small>{matches.length}</small></h2><button type="button" className="ae-icon" aria-label="添加设备" disabled={!editable||!directory.stations.length} onClick={()=>{m.create('equipment');setQuery('');setModule('all');setFilter('all');switchTab('config',true);}}><Plus size={18}/></button></div>
   <label className="ae-search"><MagnifyingGlass size={17}/><input aria-label="搜索设备" placeholder="搜索名称或房间" value={query} disabled={selectionLocked} onChange={e=>changeFilters({query:e.target.value})}/></label>
   <select className="ae-module" aria-label="按子模块筛选" value={module} disabled={selectionLocked} onChange={e=>changeFilters({module:e.target.value})}><option value="all">全部子模块</option>{auxiliarySections.map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select>
   <div className={`ae-filters${tab==='location'?' ae-location-filters':''}`}>{filters.map(([id,label,title])=><button key={id} type="button" aria-pressed={activeFilter===id} title={title}
    disabled={selectionLocked} onClick={()=>changeFilters({filter:id})}>
    <span>{label}</span><span className="ae-filter-count" aria-label={`${filterState.counts[id]} 台`}>{filterState.counts[id]}</span></button>)}</div>
   <div className="ae-device-scroll" ref={deviceList}>{matches.map(d=>{
    const state=stateFor(d),room=tab==='location'?equipmentRoom(directory,d):null;
    return <button type="button" className="ae-device" key={d.equipmentId} aria-pressed={device?.equipmentId===d.equipmentId} disabled={saving||m.policyDirty||!!m.policyReference||m.scopeDirty} onClick={()=>select(d)}>
     <DeviceIcon device={d}/><span><strong>{d.name}</strong><small>{tab==='config'
      ?<>{moduleLabel(d)} · {state.summary}</>
      :<>{room?.name||'未分配房间'} · {state.label}</>}</small></span>
     <i className={`ae-dot ${state.kind}`} aria-hidden="true"/>
    </button>;
   })}{!matches.length&&<div className="ae-empty"><p>{filterState.emptyMessage}</p><button onClick={()=>changeFilters({query:'',module:'all',filter:'all'})}>清除筛选</button>{!directory.stations.length&&<button disabled={!editable} onClick={()=>{m.create('stations');setAdvancedOpen(true);}}>新建站点</button>}</div>}</div>
   <ul className="ae-list-legend" aria-label="设备状态图例">
    {(tab==='config'?bindingLegend:positionLegend).map(([kind,label])=><li key={kind}><i className={`ae-dot ${kind}`} aria-hidden="true"/>{label}</li>)}
    {tab==='location'&&!knownLocations&&<li><i className="ae-dot unknown" aria-hidden="true"/>位置待核验</li>}
   </ul>
  </aside><div className="ae-detail">
   {device&&<header className="ae-device-heading"><div className="ae-symbol"><DeviceIcon device={device} size={28}/></div><div><h2>{device.name}</h2><p>{moduleLabel(device)}</p></div><span className={`ae-badge ${deviceState.kind}`} title={deviceState.detail}>{deviceState.label}</span><button className="ae-link ae-crosslink" type="button" onClick={()=>switchTab(tab==='config'?'location':'config',true)}>{tab==='config'?<><MapPin size={16}/>在位置图中查看</>:<><Devices size={16}/>返回设备配置</>}<ArrowRight size={16}/></button></header>}
   <section id="ae-config-panel" role="tabpanel" aria-labelledby="ae-config-tab" hidden={tab!=='config'} className="ae-config">
    {device?<><section className="ae-form-section"><div className="ae-section-heading"><h3>基本信息</h3><span>所属站点：{directory.stations.find(s=>s.stationId===device.stationId)?.name}</span></div><div className="ae-fields">
     <label className="ae-field-name">设备名称<input value={device.name} maxLength={128} disabled={!editable} onChange={e=>m.patch({name:e.target.value})}/></label>
     <label>设备类型<select value={cardDefinitionForCategory(device.category)?.id||''} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring} onChange={e=>m.chooseCardType(e.target.value)}><option value="">{monitoringProfile(device.auxiliaryMonitoring?.profileId)?.label||'通用设备'}</option>{cardDefinitions.map(t=><option key={t.id} value={t.id}>{t.name}</option>)}</select></label>
     <label>所属子模块<select value={sectionForModule(moduleFor(device))} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring||!!cardDefinitionForCategory(device.category)} onChange={e=>m.patch({category:e.target.value})}>{auxiliarySections.filter(s=>!s.deferred).map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select></label>
    </div>{m.typeChange&&<div className="ae-type-preview"><p>类型调整：{m.typeChange.name}，新增 {m.typeChange.added.length} 个角色槽，原绑定和属性保留。</p><button disabled={!editable} onClick={m.applyTypeChange}>应用类型调整</button></div>}
    </section>
    <section className="ae-form-section"><div className="ae-section-heading"><h3>测点绑定 <small>{device.pointBindings.length} / {device.slots.length}</small></h3><button className="ae-link" disabled={!editable} onClick={()=>void (device.auxiliaryMonitoring?m.checkMonitoringSources():m.reviewMatchingPoints())}><Check size={16}/>检查绑定</button></div>
     <div className="ae-point-tools"><span>根据设备类型配置所需测点，复用已有采集点。</span>{!context.readOnly&&<button className="ae-link" disabled={blocked} onClick={()=>void m.loadPoints(!!m.pointCursor)}><ArrowsClockwise size={15}/>{m.pointCursor?'读取下一页测点':'读取采集点'}</button>}</div>
     <div className="ae-table"><table><thead><tr><th>测点角色</th><th>类型 / 单位</th><th>关联采集点</th><th>检查结果</th></tr></thead><tbody>{device.slots.map(slot=>{const binding=device.pointBindings.find(b=>b.slotId===slot.slotId),points=compatiblePoints(slot,displayPoints),boundPoint=displayPoints.find(p=>p.id===binding?.pointId);return <tr key={slot.slotId}><td>{slot.name} {slot.required&&<small>必填</small>}</td><td>{slot.allowedPointTypes.map(t=>pointTypes[t]).join(' / ')}{slot.unit&&` / ${slot.unit}`}</td><td><select aria-label={`绑定${slot.name}`} disabled={!editable||m.pointVersion!==m.page?.revisionRowVersion} value={binding?.pointId||''} onChange={e=>changePointBinding(slot.slotId,e.target.value)}><option value="">请选择采集点</option>{binding&&!points.some(p=>p.id===binding.pointId)&&<option value={binding.pointId}>{pointLabel(boundPoint)}</option>}{points.map(p=><option key={p.id} value={p.id} title={p.name}>{pointLabel(p)}</option>)}</select></td><td>{binding?(points.some(p=>p.id===binding.pointId)?'已核验':'已绑定 · 待核验'):'待绑定'}</td></tr>;})}</tbody></table>{!device.slots.length&&<p className="ae-empty">当前设备尚未定义测点角色，可选择设备类型或在高级配置中添加。</p>}</div>
     {sourceCatalog?.error&&<p className="ae-note" role="status">{sourceCatalog.error} <button className="ae-link" onClick={()=>setSourceAttempt(n=>n+1)}>重新读取采集来源</button></p>}
     {!context.readOnly&&<label className="ae-ready"><input type="checkbox" disabled={!editable} checked={device.configurationStatus==='ready'} onChange={e=>m.patch({configurationStatus:e.target.checked?'ready':'pending'})}/>已核对必填属性与测点绑定</label>}
     {m.message&&<p className="ae-note" role="status">{m.message}</p>}
    </section></>:<div className="ae-empty" role="status">{matches.length?'请选择列表中的设备':filterState.emptyMessage}</div>}
    {(device||['stations','areas'].includes(m.selection?.list))&&<details className="ae-advanced" open={advancedOpen} onToggle={e=>setAdvancedOpen(e.currentTarget.open)}><summary>高级配置 <span>站点、区域、设备属性与专用配置</span></summary>{advancedOpen&&<div className="ae-advanced-content">{advanced}</div>}</details>}
   </section>
   <section id="ae-location-panel" role="tabpanel" aria-labelledby="ae-location-tab" hidden={tab!=='location'} className="ae-location">
    <CadEngineeringPanel key={pdfLocation.key} context={{...context,...(pdfLocation.screenId?{openReference:{screenId:pdfLocation.screenId}}:{}),placement:true,canCoordinateSave:context.editable&&!context.readOnly&&!context.locked,locked:context.locked||context.readOnly||pdfOpen||saving||!m.editable,sharedEquipmentSelection:true,sharedEquipmentId:device?.equipmentId||'',onEquipmentSelected:selectFromMap,canPositionEquipment,onPositionPlaced}} workspaceRef={locationRef} onPendingChange={onLocationPending} onWorkspaceState={setLocation} onSaved={()=>{coordination.current.changed=true;}} renderWorkspace={loc=><LocationEditor loc={loc} device={device} directory={directory} editable={editable} roomEditable={roomEditable} roomId={roomForPosition(device)} onRoomChange={changePositionRoom} onPositionPlaced={onPositionPlaced} onPdf={buildPdfEntry?()=>void openBuildPdf():openPdf} pdfReason={buildPdfEntry?buildPdfReason:pdfReason} buildPdfEntry={buildPdfEntry}/>}/>
   </section>
  </div></div>}
  <footer className={buildPath?"ae-foot":"ae-foot pc-module-footer"}><span>{context.readOnly?'当前已发布版本':'保存草稿后，需发布才在运行页生效'}{context.openReference?.equipmentId&&context.onReturn&&<button disabled={dirty||blocked} onClick={context.onReturn}>返回设备详情</button>}</span><details><summary>版本与恢复</summary><p>{m.page?.revisionId} · 修订 {m.page?.revisionRowVersion} · 目录 {m.page?.rowVersion}</p><button disabled={blocked||m.dirty||location.dirty} onClick={()=>{void m.load();void locationRef.current?.load();}}>刷新配置与位置</button>{m.dirty&&<button disabled={saving||m.busy} onClick={()=>void m.load()}>放弃设备配置修改</button>}</details>{!buildPath&&<div className="ae-save"><span className={dirty?'ae-amber':''} role="status">{status}</span>{context.readOnly?<button type="button" className="ae-primary" disabled={blocked||!context.canStartEditing} onClick={context.onStartEditing}>开始编辑</button>:<><button type="button" disabled={blocked||!dirty||!m.editable} onClick={()=>void save()}><Check size={17}/>保存草稿</button>{context.onPublish&&<button type="button" className="ae-primary" disabled={blocked||!context.canPublish||!location.loaded||!!location.failure} title="保存当前修改，检查并发布整个工程草稿" onClick={()=>void checkAndEnable()}>检查并启用<ArrowRight size={17}/></button>}</>}</div>}</footer>
  </div>
  {pdfOpen&&<PdfLocationDialog context={context} stationId={device?.stationId||directory?.stations[0]?.stationId} onClose={()=>setPdfOpen(false)} onChanged={pdfChanged} onPendingChange={onPdfPending}/>}
  {matchReview&&<EquipmentMatchDialog review={matchReview.report} continueAfterApply
   disabled={!matchCurrent||!m.editable||operationBlocked} onClose={()=>setMatchReview(null)} onApply={applyMatches}/>}
 </section>;
}
function RoomPicker({value,options,disabled,onChange}){
 const id=useId(),[open,setOpen]=useState(false),picker=useRef(null),trigger=useRef(null),choices=useRef(null);
 const expanded=open&&!disabled;
 const entries=[{id:'',label:'未分配房间'},...options];
 const selected=entries.find(entry=>entry.id===value)||entries[0];
 useEffect(()=>{if(disabled)setOpen(false);},[disabled]);
 useEffect(()=>{
  if(!expanded)return;
  const closeOutside=event=>{if(!event.composedPath().includes(picker.current))setOpen(false);};
  document.addEventListener('pointerdown',closeOutside);
  return()=>document.removeEventListener('pointerdown',closeOutside);
 },[expanded]);
 function choose(id){
  setOpen(false);
  trigger.current?.focus();
  onChange(id);
 }
 function navigate(event){
  if(!expanded)return;
  if(event.key==='Escape'){event.preventDefault();setOpen(false);trigger.current?.focus();return;}
  if(!['ArrowDown','ArrowUp','Home','End'].includes(event.key))return;
  event.preventDefault();
  const buttons=Array.from(choices.current?.querySelectorAll('button')||[]),index=buttons.indexOf(event.target);
  const destinations={Home:0,End:buttons.length-1,ArrowDown:Math.min(index+1,buttons.length-1),ArrowUp:index<0?buttons.length-1:Math.max(0,index-1)};
  const next=destinations[event.key];
  buttons[next]?.focus();
 }
 return <div ref={picker} className="ae-room-picker" onKeyDown={navigate} onBlur={event=>{if(event.relatedTarget&&!event.currentTarget.contains(event.relatedTarget))setOpen(false);}}>
  <span className="ae-room-label" id={`${id}-label`}>所属房间</span>
  <button ref={trigger} type="button" className="ae-room-trigger" disabled={disabled} aria-expanded={expanded} aria-controls={`${id}-choices`} aria-labelledby={`${id}-label ${id}-value`} onClick={()=>setOpen(value=>!value)}>
   <span id={`${id}-value`}>{selected.label}</span><CaretDown size={14} aria-hidden="true"/>
  </button>
  <div ref={choices} className="ae-room-choices" id={`${id}-choices`} role="group" aria-labelledby={`${id}-label`} hidden={!expanded}>
   {entries.map(entry=><button key={entry.id} type="button" aria-pressed={entry.id===selected.id} onClick={()=>choose(entry.id)}>{entry.label}</button>)}
  </div>
 </div>;
}
function LocationEditor({loc:l,device,directory,editable,roomEditable,roomId,onRoomChange,onPositionPlaced,onPdf,pdfReason,buildPdfEntry}){
 const elsewhere=l.deviceScreenId&&l.deviceScreenId!==l.scene?.screenId;
 const placed=l.located.has(device?.equipmentId);
 const provisional=l.scene?.elements.find(element=>element.equipmentId===device?.equipmentId&&element.placementStatus==='provisional');
 const roomOptions=directory.areas.filter(a=>a.stationId===device?.stationId&&(a.type!=='floor'||a.areaId===device?.areaId))
  .map(area=>({id:area.areaId,label:equipmentLocation(directory,area).split(' / ').slice(1).join(' / ')}));
 const canPlace=editable&&!l.locked&&!elsewhere&&roomId&&device&&l.scene&&l.directory?.equipment.some(d=>d.equipmentId===device.equipmentId);
 function confirmPosition(){
  if(!canPlace||!provisional)return;
  l.change(confirmCadEquipmentPosition(l.scene,device.equipmentId));
  l.setPosition({x:provisional.x,y:provisional.y});
  onPositionPlaced(device.equipmentId);
 }
 return <div className="ae-location-editor"><div className="ae-map-workspace"><div className="ae-map-toolbar"><label>位置图<select aria-label="配置位置画面" value={l.scene?.screenId||l.screenId} disabled={l.busy||l.dirty||l.blocked} onChange={e=>l.chooseFloor(e.target.value)}><option value="">选择位置图</option>{l.screenChoices.map(s=><option key={s.screenId} value={s.screenId}>{s.name}</option>)}</select></label>{!buildPdfEntry&&<button className="ae-pdf-button" type="button" disabled={!!pdfReason} title={pdfReason||'从 PDF 平面图生成位置底图并匹配已有设备'} onClick={onPdf}><FilePdf size={16}/>从 PDF 生成</button>}<label>缩放<select aria-label="底图缩放" value={l.zoom} onChange={e=>l.setZoom(e.target.value)}><option value="fit">适应画布</option>{[.5,.75,1,1.5].map(n=><option key={n} value={String(n)}>{n*100}%</option>)}</select></label></div>
  {l.scene?l.mapCanvas:l.failure||l.busy?<div className="ae-empty" role="status">{l.message}</div>:<div className="ae-pdf-empty"><FilePdf size={44} aria-hidden="true"/><h3>先建立位置底图，再精确定位设备</h3><p>从 PDF 平面图生成楼层底图和大致设备位置，<br/>生成后可拖动设备或输入坐标继续调整。</p><button type="button" className={`ae-primary${buildPdfEntry?' ae-pdf-empty-target':''}`} disabled={!!pdfReason} title={pdfReason} onClick={onPdf}><FilePdf size={18} aria-hidden="true"/>{buildPdfEntry?'从 PDF 生成平面图':'从 PDF 快速生成'}</button><small>{pdfReason||'保留已有设备、人工位置和测点绑定'}</small></div>}
  <div className="ae-map-foot"><span>{l.scene?`${l.located.size} 台设备已定位`:'请先从工程图纸生成位置底图'}</span><label><input type="checkbox" checked={l.showLabels} onChange={e=>l.setShowLabels(e.target.checked)}/>显示编号</label></div>
 </div><aside className="ae-position-card"><h3>设备位置</h3><span className="ae-note">{device?.name||'请选择设备'}</span>
  {provisional&&<><p className="ae-note ae-amber" role="status">临时位置 · 待复核</p>
   <button type="button" className="ae-primary" disabled={!canPlace} onClick={confirmPosition}><Check size={17}/>确认当前位置</button></>}
  <RoomPicker key={device?.equipmentId} value={roomId} options={roomOptions} disabled={!roomEditable||!device||!roomOptions.length} onChange={onRoomChange}/>
  {device&&!roomId&&<p className="ae-note" id="ae-position-required-room">{roomOptions.length?'请先选择所属房间，再确定位置。':'当前站点没有可选房间。可在「设备配置」的高级配置中添加区域。'}</p>}
  <div className="ae-coordinates"><label>定位 X<input aria-label="定位 X" type="number" min="0" max={l.scene?.width||10000} disabled={!canPlace} value={l.position.x} onChange={e=>l.setPosition({...l.position,x:Number(e.target.value)})}/></label><label>定位 Y<input aria-label="定位 Y" type="number" min="0" max={l.scene?.height||10000} disabled={!canPlace} value={l.position.y} onChange={e=>l.setPosition({...l.position,y:Number(e.target.value)})}/></label></div>
  <button type="button" className={provisional?undefined:'ae-primary'} disabled={!canPlace} aria-describedby={device&&!roomId?'ae-position-required-room':undefined} onClick={()=>l.place(device.equipmentId,l.position)}><MapPin size={17}/>{placed&&equipmentRoom(directory,device)?'调整位置':'确定位置'}</button>
  <button className="ae-danger" disabled={l.locked||!l.located.has(device?.equipmentId)} onClick={()=>l.change(removeCadEquipment(l.scene,device.equipmentId))}>移除当前位置</button>
  <p className="ae-note" role={l.failure?'alert':'status'}>{elsewhere?(l.dirty?'当前设备位于其他楼层，请先保存当前位置修改。':'所选设备在其他楼层，可选择本层设备或切回对应楼层。'):l.message}</p><button disabled={l.busy} onClick={()=>void l.load()}>{l.dirty?'放弃位置修改并重新核对':'重新读取并核对位置'}</button>
 </aside></div>;
}
