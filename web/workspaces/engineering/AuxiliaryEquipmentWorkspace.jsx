import {ControlAssociations} from '../../features/control/ControlAssociations.jsx';
import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {Check,Cube,Devices,MapPin,Plus,MagnifyingGlass,ArrowRight,ArrowsClockwise,ArrowCounterClockwise,FilePdf,CaretDown,MapTrifold,ListChecks} from '@phosphor-icons/react';
import {EquipmentWorkspace} from './EquipmentWorkspace.jsx';
import {AuxiliarySpatialBinding} from './AuxiliarySpatialBinding.jsx';
import {SiteModelDialog} from '../../features/auxiliary/spatial/SiteModelDialog.jsx';
import {CadEngineeringPanel} from '../../features/screens/engineering/CadEngineeringPanel.jsx';
import {cardDefinitions,cardDefinitionForCategory} from '../../features/auxiliary/device-cards/definitions.mjs';
import {auxiliaryAsset} from '../../features/auxiliary/native-assets.mjs';
import {EquipmentMapIcon} from '../../features/auxiliary/EquipmentMapIcon.jsx';
import {locationDevicePresentation} from '../../features/auxiliary/location-presentation.mjs';
import {locationDrawingFloor} from '../../features/auxiliary/location-floor-title.mjs';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {auxiliarySections,sectionForModule} from '../../features/auxiliary/v2/navigation.mjs';
import {monitoringProfile} from '../../features/auxiliary/monitoring.mjs';
import {compatiblePoints,bindPoint,pointTypes,equipmentLocation} from '../../features/equipment/model.mjs';
import {EquipmentUnknownSave} from '../../features/equipment/EquipmentUI.jsx';
import {equipmentBindingState,equipmentRoom,equipmentPositionState,equipmentFilterState,filteredEquipmentSelection,nextPendingEquipment,saveEquipmentAndLocation} from './auxiliary-equipment-workspace.mjs';
import {acquisitionPointLabel,readEquipmentPointSources} from './auxiliary-equipment-sources.mjs';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {roomPlacement} from '../../features/auxiliary/engineering/room-placement.mjs';
import {EquipmentPlacementMap} from '../../features/auxiliary/engineering/EquipmentPlacementMap.jsx';
import {auxiliaryMarkerSize,removeCadEquipment} from '../../features/screens/engineering/cad-engineering.mjs';
import {PdfLocationDialog} from '../../features/auxiliary/engineering/PdfLocationDialog.jsx';
import {matchAuxiliaryEquipment,applyAuxiliaryMatches} from '../../features/auxiliary/engineering/point-equipment-matching.mjs';
import {EquipmentMatchDialog} from '../../features/auxiliary/engineering/EquipmentMatchDialog.jsx';
import {AuxiliaryBuildPath} from '../../features/auxiliary/engineering/AuxiliaryBuildPath.jsx';
import './auxiliary-equipment-workspace.css';

export function AuxiliaryEquipmentWorkspace({context}){
 // The draft has its own mounted editor. Carry just the current selection
 // across that boundary, without changing the route back to monitoring.
 const [entry]=useState(context.placementStart);
 if(entry&&context.placementStart===entry)context={...context,initialTab:'location',openReference:{...context.openReference,...entry},onReturn:context.openReference?context.onReturn:null};
 const coordination=useRef({saving:false,changed:false,equipment:false,location:false}),latest=useRef(context);latest.current=context;
 const pending=(kind,value)=>{coordination.current[kind]=value;latest.current.onPendingChange?.(coordination.current.equipment||coordination.current.location||coordination.current.pdf||coordination.current.site);};
 const modelContext={...context,openReference:context.initialTab==='location'?null:context.openReference,hideEquipmentCode:true,onPendingChange:value=>pending('equipment',value),onChanged:revision=>{if(coordination.current.saving)coordination.current.changed=true;else latest.current.onChanged?.(revision);}};
 return <EquipmentWorkspace context={modelContext} renderWorkspace={(model,advanced)=><EquipmentEditor context={context} model={model} advanced={advanced} coordination={coordination} onLocationPending={value=>pending('location',value)} onPdfPending={value=>pending('pdf',value)} onSitePending={value=>pending('site',value)}/>}/>;
}
const deviceIcons={air:'air-conditioner',fan:'fan',sensor:'environment',water:'drop',smoke:'fire',manual:'fire',door:'door',infrared:'security',light:'lighting',pump:'drop',level:'drop',levelMm:'drop',sf6:'chart',pd:'chart',oil:'environment',ups:'power'};
const allDevices=['all','全部','当前搜索和子模块下的全部设备'];
const configurationFilters=[allDevices,['bound','已绑点','已关联至少一个采集点'],['unbound','未绑点','尚未关联采集点']];
const locationFilters=[allDevices,['placed','已定位','已确认房间或图上位置'],['provisional','待复核','图纸匹配的位置尚未确认'],['unplaced','未定位','尚未分配房间或图上位置']];
const roomFilters=[['all','房间不限'],['assigned','已分配房间'],['unassigned','未分配房间']];
const bindingLegend=[['ready','必需测点已绑齐'],['pending','未绑或部分绑点']];

function DeviceIcon({device,size=23}){const name=deviceIcons[cardDefinitionForCategory(device.category)?.id];return name?<img className="ae-device-icon" src={auxiliaryAsset(name+'.svg')} width={size} height={size} alt=""/>:<Devices size={size}/>;}
function EquipmentEditor({context,model:m,advanced,coordination,onLocationPending,onPdfPending,onSitePending}){
 const defaultFilter=tab=>tab==='location'?'all':'unbound';
 const defaultRoomFilter=tab=>tab==='location'&&context.buildPath&&!context.readOnly?'unassigned':'all';
 const [roomFilter,setRoomFilter]=useState(()=>defaultRoomFilter(context.initialTab));
 const entryModule=sectionForModule(context.openReference?.module);
 const initialModule=context.initialTab==='location'&&auxiliarySections.some(s=>s.id===entryModule)?entryModule:'all';
 const [tab,setTab]=useState(context.initialTab==='location'?'location':'config'),[query,setQuery]=useState(''),[module,setModule]=useState(initialModule),[filter,setFilter]=useState(()=>defaultFilter(context.initialTab)),[userFiltered,setUserFiltered]=useState(false);
 const [location,setLocation]=useState({loaded:false,dirty:false,busy:false,blocked:false}),[saving,setSaving]=useState(false),[feedback,setFeedback]=useState(''),[advancedOpen,setAdvancedOpen]=useState(false);
 const [pdfOpen,setPdfOpen]=useState(false),[pdfLocation,setPdfLocation]=useState({key:0,screenId:''});
 const [siteScope,setSiteScope]=useState(null);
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
  if(context.openReference?.equipmentId){resettingReference.current=true;setUserFiltered(false);m.setSelection({list:'equipment',id:context.openReference.equipmentId});setQuery('');setModule(initialModule);setFilter('all');setRoomFilter('all');}
  else if(context.initialTab&&context.initialTab!==tab){setFilter(defaultFilter(context.initialTab));setRoomFilter(defaultRoomFilter(context.initialTab));}
  if(context.initialTab)setTab(context.initialTab);
 },[context.openReference?.nonce,context.initialTab]);
 const directory=m.directory,selectedDevice=m.selection?.list==='equipment'?m.selected:null;
 const locatedIds=new Set(location.locatedIds||[]),provisionalIds=new Set(location.provisionalIds||[]),knownLocations=location.loaded&&!location.failure;
 // A confirmed room is useful even when an outline has no unique marker
 // anchor. Keep it distinct from physical markers and provisional positions.
 const roomOnlyIds=new Set();
 const areasById=new Map((directory?.areas||[]).map(area=>[area.areaId,area]));
 for(const item of directory?.equipment||[]){
  const area=areasById.get(item.areaId);
  if(area?.type==='room'&&area.stationId===item.stationId&&!locatedIds.has(item.equipmentId)){
   roomOnlyIds.add(item.equipmentId);locatedIds.add(item.equipmentId);
  }
 }
 const positionEvidence={locatedIds,provisionalIds,roomOnlyIds,locationsKnown:knownLocations};
 const filters=tab==='config'?configurationFilters:locationFilters;
 const requestedFilter=filters.some(([id])=>id===filter)?filter:defaultFilter(tab);
 const activeFilter=!userFiltered&&requestedFilter==='unbound'&&directory?.equipment.length&&
   directory.equipment.every(device=>device.pointBindings.length)?'all':requestedFilter;
 const filterState=equipmentFilterState(directory,{query,module,roomFilter,filter:activeFilter,...positionEvidence}),matches=filterState.items;
 const counts={...filterState.counts,...filterState.positionCounts};
 // Keep the existing symbols as landmarks while placing an unlocated device.
 const mapDevices=activeFilter==='unplaced'?equipmentFilterState(directory,{module}).items:matches;
 const planNames=useMemo(()=>{
  const names=new Map();
  if(knownLocations)for(const screen of location.screenChoices||[]){
   const floor=locationDrawingFloor(screen.name)?.label||screen.name;
   for(const id of new Set(location.placed?.[screen.screenId]||[])){
    if(!names.has(id))names.set(id,new Set());
    names.get(id).add(floor);
   }
  }
  return names;
 },[knownLocations,location.screenChoices,location.placed]);
 const symbols=useMemo(()=>new Map(Array.from(location.markerModels||[],([id,model])=>[id,locationDevicePresentation(model)])),[location.markerModels]);
 useEffect(()=>{
  if(!userFiltered&&activeFilter==='all'&&filter==='unbound'&&tab==='config')setFilter('all');
 },[activeFilter,filter,userFiltered,tab]);
 const selectionLocked=pdfOpen||!!matchReview||!!publishIntent||saving||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const device=selectedDevice;
 const definition=cardDefinitionForCategory(device?.category);
 const roleNames=new Map((device?.cardTemplate?.roles||[]).map(mapping=>[
  mapping.slotId,definition?.roles.find(role=>role.id===mapping.roleId)?.name,
 ]));
 const stateFor=d=>tab==='config'?equipmentBindingState(d):equipmentPositionState(d,positionEvidence);
 const deviceState=device&&stateFor(device);
 const totalCounts=directory?equipmentFilterState(directory,positionEvidence).counts:null;
 const matchIds=JSON.stringify(matches.map(d=>d.equipmentId));
 useEffect(()=>{
  if(resettingReference.current){resettingReference.current=false;return;}
  if(tab==='location'&&activeFilter!=='all'&&!knownLocations)return;
  if(!directory||selectionLocked||m.dirty||location.dirty||m.selection&&m.selection.list!=='equipment')return;
  if(!m.selection&&context.openReference?.equipmentId&&!userFiltered)return;
  const id=filteredEquipmentSelection(matches,m.selection?.id);
  if(id!==(m.selection?.id||''))m.setSelection(id?{list:'equipment',id}:null);
 },[matchIds,m.selection?.id,m.selection?.list,directory,selectionLocked,m.dirty,location.dirty,userFiltered,context.openReference?.nonce,tab,activeFilter,knownLocations]);
 useEffect(()=>{
  if(device&&(tab==='location'||nextEquipmentSelection.current===device.equipmentId)){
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
 const siteOpen=siteScope===scope&&context.visible&&!!directory;
 useEffect(()=>{if(!siteOpen)setSiteScope(null);},[siteOpen]);
 const directoryEditBlocked=siteOpen||pdfOpen||saving||m.busy||m.conflict||!!m.unknown||location.blocked||m.policyDirty||!!m.policyReference||m.scopeDirty;
 const operationBlocked=directoryEditBlocked||location.busy;
 const blocked=operationBlocked||!!matchReview||!!publishIntent;
 const editable=m.editable&&!blocked,dirty=m.dirty||location.dirty;
 const roomEditable=m.editable&&!context.locked&&!directoryEditBlocked&&!matchReview&&!publishIntent;
 const placementQueue=context.openReference?.placementQueue;
 const queued=placementQueue?.includes(device?.equipmentId)&&!locatedIds.has(device?.equipmentId)&&activeFilter==='all';
 const beginEditing=()=>context.onStartEditing(tab==='location'?{equipmentId:device?.equipmentId||'',screenId:location.scene?.screenId||'',module}:null);
 const reference=context.openReference;
 const autoStarted=useRef(null);
 useEffect(()=>{
  if(!reference?.editPlacement||reference.target!=='placement'||autoStarted.current===reference.nonce
    ||!context.readOnly||!context.visible||tab!=='location'||blocked||!knownLocations||!context.canStartEditing
    ||reference.projectId!==context.projectId||reference.revisionId!==context.revisionId
    ||reference.equipmentId&&device?.equipmentId!==reference.equipmentId)return;
  autoStarted.current=reference.nonce;
  void beginEditing();
 },[reference,context.visible,context.readOnly,context.canStartEditing,tab,blocked,knownLocations,device?.equipmentId]);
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
 function openSite(){
  if(dirty){setFeedback('请先保存设备配置和位置修改，再打开现场模型。');return;}
  if(!directory?.stations.length){setFeedback('请先建立站点，再配置现场模型。');return;}
  setFeedback('');setSiteScope(scope);
 }
 async function siteSaved(){
  if(!alive.current||latestScope.current!==scope)return;
  setSiteScope(null);
  setFeedback('现场模型已保存到工程草稿，发布后生效。');
  await Promise.all([m.load(),locationRef.current?.load()]);
  if(alive.current&&latestScope.current===scope)context.onChanged?.(context.revisionId);
 }
 async function pdfChanged(analysis){
  await m.load();
  if(!alive.current||latestScope.current!==scope)return;
  const matched=analysis?.equipment.find(device=>device.status==='matched');
  const screenId=matched?.screenId||analysis?.pages[0]?.screenId||'';
  if(screenId){
   setQuery('');setModule('all');setFilter(defaultFilter('location'));setRoomFilter(defaultRoomFilter('location'));
  }
  setPdfLocation(old=>({key:old.key+1,screenId}));
  setFeedback(analysis?'平面图和自动定位结果已保存到草稿。':'图纸草稿已更新。');
  context.onChanged?.(context.revisionId);
 }
 const moduleLabel=d=>auxiliarySections.find(s=>s.id===sectionForModule(moduleFor(d)))?.label||'在线监测';
 function select(d){if(selectionLocked)return;m.setSelection({list:'equipment',id:d.equipmentId});}
 function switchTab(next,keepDevice=next==='config'&&!!device){
  if(next!==tab){
   if(next==='location'&&m.cancelMatchingReview())pointRequest.current=null;
   if(context.buildPath)context.onBuildTabChange?.(next);
   const initial=next==='config'&&!equipmentFilterState(directory,{query,module}).counts.unbound?'all':defaultFilter(next);
   if(!keepDevice&&!selectionLocked)changeFilters({filter:initial,roomFilter:defaultRoomFilter(next)});
   else {setFilter(keepDevice?'all':initial);setRoomFilter(keepDevice?'all':defaultRoomFilter(next));}
  }
  setTab(next);setBuildReview(false);setAdvancedOpen(false);
 }
 function changeFilters(values){
  if(selectionLocked)return;
  const next=equipmentFilterState(directory,{query,module,roomFilter,filter:activeFilter,...positionEvidence,...values});
  const id=filteredEquipmentSelection(next.items,m.selection?.list==='equipment'?m.selection.id:'');
  m.setSelection(id?{list:'equipment',id}:null);setUserFiltered(true);setAdvancedOpen(false);
  if(Object.hasOwn(values,'query'))setQuery(values.query);if(Object.hasOwn(values,'module'))setModule(values.module);if(Object.hasOwn(values,'filter'))setFilter(values.filter);
  if(Object.hasOwn(values,'roomFilter'))setRoomFilter(values.roomFilter);
 }
 function selectFromMap(id){if(selectionLocked||id===device?.equipmentId)return;if(!matches.some(d=>d.equipmentId===id))changeFilters({query:'',module:'all',filter:'all',roomFilter:'all'});m.setSelection({list:'equipment',id});}
 function advanceEquipment(id,isPending){
  const {items}=equipmentFilterState(directory,{query,module});
  const next=nextPendingEquipment(items,id,isPending);
  if(next){nextEquipmentSelection.current=next;m.setSelection({list:'equipment',id:next});}
  else if(!items.some(item=>item.equipmentId===id&&isPending(item)))m.setSelection(null);
 }
 function roomForPosition(item){
  return item?equipmentRoom(directory,item)?.areaId||'':'';
 }
 function changePositionRoom(areaId){
  if(!roomEditable||!device||tab!=='location')return;
  const id=device.equipmentId,loc=locationRef.current;
  const area=areasById.get(areaId);
  if(areaId&&(!area||area.stationId!==device.stationId))return;
  const assignment={equipmentId:id,areaId,previous:device.areaId};
  const unplaced=!loc?.deviceScreenId;
  let placed=false;
  if(area&&unplaced&&editable&&knownLocations&&loc&&!loc.locked&&loc.directory?.equipment.some(d=>d.equipmentId===id&&d.stationId===device.stationId)){
   const target=roomPlacement(loc.roomScenes(),directory,device,area);
   if(target){
    placed=loc.placeInRoom(id,target,assignment);
    if(!placed)return;
   }
  }
  if(areaId!==device.areaId)m.patch({areaId});
  if(!area){setFeedback('');return;}
  const label=equipmentLocation(directory,area).split(' / ').slice(1).join(' / ');
  if(placed){
   setFeedback(device.name+' 已按房间定位到 '+label+'。');
  }else if(unplaced&&area.type==='room'){
   setFeedback(device.name+' 已定位到 '+label+'。图纸没有唯一对应位置，已保留房间归属。');
  }else if(!unplaced){
   setFeedback('已更新所属房间，保留原图上位置。');
  }
  if(placed||(unplaced&&area.type==='room')||(!unplaced&&roomFilter==='unassigned'))advancePosition(id);
 }
 function canPositionEquipment(id,dragging=false,assignment=null){
  if(!editable||tab!=='location')return false;
  const item=directory?.equipment.find(item=>item.equipmentId===id);
  if(assignment)return roomEditable&&device?.equipmentId===id&&assignment.equipmentId===id
   &&!!item&&areasById.get(assignment.areaId)?.stationId===item.stationId;
  return !!roomForPosition(item);
 }
 function onPositionPlaced(id){
  if(device?.equipmentId!==id||!canPositionEquipment(id))return false;
  return advancePosition(id);
 }
 function advancePosition(id){
  if(queued){
   const allowed=new Set(matches.map(item=>item.equipmentId));
   const next=placementQueue.find(key=>key!==id&&allowed.has(key)&&!locatedIds.has(key));
   if(next)selectFromMap(next);
   return true;
  }
  if(roomFilter!=='unassigned'&&activeFilter!=='unplaced'&&activeFilter!=='provisional')return false;
  const next=nextPendingEquipment(matches,id,item=>item.equipmentId!==id);
  m.setSelection(next?{list:'equipment',id:next}:null);
  return true;
 }
 function onPositionUndone(id,room){
  if(room&&directory.equipment.some(d=>d.equipmentId===id&&d.areaId===room.areaId)){
   m.update(next=>{
    next.equipment.find(d=>d.equipmentId===id).areaId=room.previous;
    return next;
   });
  }
  setFeedback('');selectFromMap(id);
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
 const matchPending=deferredMatch?.scope===scope?deferredMatch.remaining:0;
 const buildPdfEntry=buildPath&&buildStep===4&&!planCount;
 const showEnableStep=buildStep===5;
 const buildPdfReason=context.locked?'请先处理当前操作':!editable||!directory||!knownLocations?pdfReason||'请先完成设备与位置资料读取':'';
 const drawingSummary=<div className="aux-build-stats" aria-label="全站图纸与设备进度" role="group">
  {knownLocations&&planCount>0?<React.Fragment>
   <span><MapTrifold size={17} aria-hidden="true"/>位置图 <b>{planCount}</b> 张</span>
   <span><MapPin size={17} aria-hidden="true"/>未定位 <b data-pending={!!totalCounts?.unplaced}>{totalCounts?.unplaced??'—'}</b> 台</span>
   {totalCounts?.provisional>0&&<span>位置待复核 <b data-pending="true">{totalCounts.provisional}</b> 台</span>}
  </React.Fragment>:<span>{knownLocations?'从 PDF 导入平面图后进入下一步。':location.failure?'请重新读取位置图。':'正在读取位置图…'}</span>}
  {matchPending!==0&&<span><ListChecks size={17} aria-hidden="true"/>业务匹配待核对{matchPending!==null&&<> <b data-pending="true">{matchPending}</b> 台</>}</span>}
 </div>;
 const nextBuildDisabled=!editable||context.locked||!directory||(buildStep!==3&&(!knownLocations||!planCount));
 const positionLegend=knownLocations?[['ready','已定位'],['review','待复核'],['pending','未定位']]:[['unknown','位置待核验']];
 const status=context.readOnly?'已发布配置 · 只读':saving?'正在保存…':m.unknown||location.blocked?'结果待核验':dirty?'有未保存修改':'当前草稿';
 return <section className={`ae-workspace${buildPath?'':' pc-module-page'}`} aria-label="设备配置与位置">
  {buildPath&&<AuxiliaryBuildPath step={buildStep}
    canOpen={step=>step<buildStep&&!blocked&&(step>2||(!dirty&&context.canOpenBuildSetup))}
    onStep={step=>step<3?context.openBuildSetup?.(context.revisionId,step):switchTab(step===3?'config':'location')}
    secondaryAction={showBuildMatchAction?<button type="button" className="ae-link ae-match-action" disabled={!editable}
      onClick={openMatchReview}>核对业务匹配建议（可选）</button>:undefined}
    enableAction={showEnableStep?{disabled:nextBuildDisabled||!context.canPublish,onClick:checkAndEnable}:undefined}
    action={!showEnableStep&&<button type="button" className="ae-primary" disabled={nextBuildDisabled} aria-busy={saving}
      title="保存当前修改后进入下一步" onClick={()=>void advanceBuild()}>{saving?'正在保存…':buildStep===4&&dirty?'保存并继续':'下一步'}<ArrowRight size={17} aria-hidden="true"/></button>}>
    {buildStep===3?(dirty?'点击“下一步”保存当前修改并进入设备位置。':'进入设备位置导入图纸。')
      :drawingSummary}
  </AuxiliaryBuildPath>}
  <div className="ae-tabsbar pc-module-header"><div className="pc-tabs" role="tablist" aria-label="设备工作区">{[['config','设备配置',Devices],['location','设备位置',MapPin]].map(([id,label,Icon],i)=><button className="pc-tab" ref={el=>tabRefs.current[i]=el} key={id} id={`ae-${id}-tab`} type="button" role="tab" aria-selected={tab===id} aria-controls={`ae-${id}-panel`} tabIndex={tab===id?0:-1} disabled={buildPath&&saving} onKeyDown={e=>tabKeys(e,i)} onClick={()=>switchTab(id)}><Icon aria-hidden="true"/>{label}</button>)}</div>
   {tab==='location'?<div className="ae-metrics" aria-label="设备位置统计">
    <span>已定位 <b>{counts.placed??'—'}</b></span>
    <span>待复核 <b className="ae-review">{counts.provisional??'—'}</b></span>
    <span>未定位 <b className="ae-amber">{counts.unplaced??'—'}</b></span>
   </div>:<div className="ae-metrics" aria-label="设备绑定统计">{filters.map(([id,label])=><span key={id}>
    {id==='all'?'设备':label} <b className={id==='unbound'?'ae-amber':undefined}>{directory?counts[id]:'—'}</b>
   </span>)}</div>}
   <div className="ae-save">{buildPath&&<span className={dirty?'ae-amber':''} role="status">{status}</span>}
    <button type="button" aria-haspopup="dialog" disabled={blocked||!directory||context.locked} onClick={openSite}><Cube size={17}/>现场模型</button>
   </div>
  </div>
  <div className="ae-module-content pc-module-body">
  {buildPath&&buildStep===3&&context.associationNotes?.rowVersion===m.page?.revisionRowVersion
   &&!!context.associationNotes?.associations?.length&&<details className="ae-association-review">
    <summary>点表关联结果 · {context.associationNotes.associations[0]}{context.associationNotes.associations.length>1?' 查看待核对项':''}</summary>
    {context.associationNotes.associations.slice(1).map((text,i)=><p key={i}>{text}</p>)}
   </details>}
  {buildPath&&buildStep===3&&directory&&!completePoints&&<div className="ae-matching">
   <span role="status">{m.reviewingMatchingPoints?'正在读取业务匹配建议':morePoints?`设备匹配待核对 · 已读取 ${pointReview.readCount} 点`:'点表尚未核对完整'}
    <small>{m.message||'点表未完整读取，请重新核对'}</small></span>
   <button type="button" disabled={!editable||m.reviewingMatchingPoints} onClick={()=>void m.reviewMatchingPoints()}>{morePoints?'继续读取下一批':'重新核对点表'}</button>
  </div>}
  {(feedback||m.conflict||m.unknown)&&<p className="ae-feedback" role="status">{feedback||m.message}</p>}
  {m.unknown&&<EquipmentUnknownSave operationId={m.unknown.operationId} busy={m.busy} onVerify={()=>{setFeedback('');void m.verify();}}/>}
  {(!directory||m.conflict)&&<div className="ae-empty" role="status"><p>{m.message||'正在读取设备目录…'}</p><button disabled={m.busy||!!m.unknown||!context.revisionId} onClick={()=>void m.load()}>重新读取设备目录</button></div>}
  {directory&&<div className="ae-body" data-tab={tab}><aside className="ae-list" aria-label="设备列表"><div className="ae-list-heading"><h2>设备列表 <small>{matches.length}</small></h2>{tab==='config'&&<button type="button" className="ae-icon" aria-label="添加设备" disabled={!editable||!directory.stations.length} onClick={()=>{m.create('equipment');setQuery('');setModule('all');setFilter('all');switchTab('config',true);}}><Plus size={18}/></button>}</div>
   <label className="ae-search"><MagnifyingGlass size={17}/><input aria-label="搜索设备" placeholder="搜索名称或房间" value={query} disabled={selectionLocked} onChange={e=>changeFilters({query:e.target.value})}/></label>
   <div className="ae-list-scope">
    <select className="ae-module" aria-label="按子模块筛选" value={module} disabled={selectionLocked} onChange={e=>changeFilters({module:e.target.value})}><option value="all">全部子模块</option>{auxiliarySections.map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select>
    {tab==='location'&&<select aria-label="按房间分配筛选" value={roomFilter} disabled={selectionLocked} onChange={e=>changeFilters({roomFilter:e.target.value})}>
     {roomFilters.map(([key,name])=><option key={key} value={key}>{name}{key!=='all'?' '+counts[key]:''}</option>)}
    </select>}
   </div>
   <div className={`ae-filters${tab==='location'?' ae-location-filters':''}`}>{filters.map(([id,label,title])=><button key={id} type="button" aria-pressed={activeFilter===id} title={title}
    disabled={selectionLocked||counts[id]==null} onClick={()=>changeFilters({filter:id})}>
    <span>{label}</span><span className="ae-filter-count" aria-label={counts[id]==null?'待核验':`${counts[id]} 台`}>{counts[id]??'—'}</span></button>)}</div>
   <div className="ae-device-scroll" ref={deviceList}>{matches.map(d=>{
    const state=stateFor(d),room=equipmentRoom(directory,d),symbol=symbols.get(d.equipmentId);
    const floor=Array.from(planNames.get(d.equipmentId)||[]).join('、');
    const place=[floor,room?.name].filter(Boolean).join(' / ');
    const hint=location.markerModels?.get(d.equipmentId)?.locationContext;
    const roomNote=room?.name||(hint?.source==='name'?`待分配房间（名称提示 ${hint.label}，待核对）`:'待分配房间');
    const title=tab==='config'?d.name:[d.name,state.detail,floor,'所属房间 · '+roomNote].filter(Boolean).join('\n');
    return <button type="button" className="ae-device" key={d.equipmentId} title={title} aria-pressed={device?.equipmentId===d.equipmentId} disabled={saving||m.policyDirty||!!m.policyReference||m.scopeDirty} onClick={()=>select(d)}>
     {symbol?<span className="ae-device-symbol"><EquipmentMapIcon compact view={symbol}/></span>:<DeviceIcon device={d}/>}
     <span className="ae-device-copy"><strong>{d.name}</strong><small>{tab==='config'
      ?<>{moduleLabel(d)} · {state.summary}</>
      :<><span>{state.kind==='review'?'待复核':state.label}</span>{place&&<span className="ae-place-name">{place}</span>}
        {!room&&<span className="ae-room-missing">待补房间</span>}</>}</small></span>
     <i className={`ae-dot ${state.kind}`} aria-hidden="true"/>
    </button>;
   })}{!matches.length&&<div className="ae-empty"><p>{filterState.emptyMessage}</p><button onClick={()=>changeFilters({query:'',module:'all',roomFilter:'all',filter:'all'})}>清除筛选</button>{!directory.stations.length&&<button disabled={!editable} onClick={()=>{m.create('stations');setAdvancedOpen(true);}}>新建站点</button>}</div>}</div>
   <ul className="ae-list-legend" aria-label="设备状态图例">
    {(tab==='config'?bindingLegend:positionLegend).map(([kind,label])=><li key={kind}><i className={`ae-dot ${kind}`} aria-hidden="true"/>{label}</li>)}
    {tab==='location'&&!knownLocations&&<li><i className="ae-dot unknown" aria-hidden="true"/>位置待核验</li>}
   </ul>
  </aside><div className="ae-detail">
   {device&&tab==='config'&&<header className="ae-device-heading"><div className="ae-symbol"><DeviceIcon device={device} size={28}/></div><div><h2>{device.name}</h2><p>{moduleLabel(device)}</p></div><span className={`ae-badge ${deviceState.kind}`} title={deviceState.detail}>{deviceState.label}</span><button className="ae-link ae-crosslink" type="button" onClick={()=>switchTab('location',true)}><MapPin size={16}/>在位置图中查看<ArrowRight size={16}/></button></header>}
   <section id="ae-config-panel" role="tabpanel" aria-labelledby="ae-config-tab" hidden={tab!=='config'} className="ae-config">
    {device?<><section className="ae-form-section"><div className="ae-section-heading"><h3>基本信息</h3><span>所属站点：{directory.stations.find(s=>s.stationId===device.stationId)?.name}</span></div><div className="ae-fields">
     <label className="ae-field-name">设备名称<input value={device.name} maxLength={128} disabled={!editable} onChange={e=>m.patch({name:e.target.value})}/></label>
     <label>设备类型<select value={cardDefinitionForCategory(device.category)?.id||''} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring} onChange={e=>m.chooseCardType(e.target.value)}><option value="">{monitoringProfile(device.auxiliaryMonitoring?.profileId)?.label||'通用设备'}</option>{cardDefinitions.map(t=><option key={t.id} value={t.id}>{t.name}</option>)}</select></label>
     <label>所属子模块<select value={sectionForModule(moduleFor(device))} disabled={!editable||!!device.cardTemplate||!!device.auxiliaryMonitoring||!!cardDefinitionForCategory(device.category)} onChange={e=>m.patch({category:e.target.value})}>{auxiliarySections.filter(s=>!s.deferred).map(s=><option key={s.id} value={s.id}>{s.label}</option>)}</select></label>
    </div>{m.typeChange&&<div className="ae-type-preview"><p>类型调整：{m.typeChange.name}，新增 {m.typeChange.added.length} 个角色槽，原绑定和属性保留。</p><button disabled={!editable} onClick={m.applyTypeChange}>应用类型调整</button></div>}
    {tab==='config'&&context.visible&&<AuxiliarySpatialBinding key={device.equipmentId} scope={scope} device={device} directory={directory}
      editable={editable&&!context.locked} onChange={transform=>{setFeedback('');m.modifyEquipment(transform);}}/>}
    </section>
    {tab==='config'&&context.visible&&!context.preview&&m.page&&<ControlAssociations
     key={device.equipmentId} context={context} device={device} revisionVersion={m.page.revisionRowVersion}/>}
    <section className="ae-form-section"><div className="ae-section-heading"><h3>测点绑定 <small>{device.pointBindings.length} / {device.slots.length}</small></h3><button className="ae-link" disabled={!editable} onClick={()=>void (device.auxiliaryMonitoring?m.checkMonitoringSources():m.reviewMatchingPoints())}><Check size={16}/>检查绑定</button></div>
     <div className="ae-point-tools"><span>根据设备类型配置所需测点，复用已有采集点。</span>{!context.readOnly&&<button className="ae-link" disabled={blocked} onClick={()=>void m.loadPoints(!!m.pointCursor)}><ArrowsClockwise size={15}/>{m.pointCursor?'读取下一页测点':'读取采集点'}</button>}</div>
     <div className="ae-table"><table><thead><tr><th>测点角色</th><th>类型 / 单位</th><th>关联采集点</th><th>检查结果</th></tr></thead><tbody>{device.slots.map(slot=>{const binding=device.pointBindings.find(b=>b.slotId===slot.slotId),points=compatiblePoints(slot,displayPoints),boundPoint=displayPoints.find(p=>p.id===binding?.pointId);return <tr key={slot.slotId}><td title={slot.name}>{roleNames.get(slot.slotId)||slot.name} {slot.required&&<small>必填</small>}</td><td>{slot.allowedPointTypes.map(t=>pointTypes[t]).join(' / ')}{slot.unit&&` / ${slot.unit}`}</td><td><select aria-label={`绑定${slot.name}`} disabled={!editable||m.pointVersion!==m.page?.revisionRowVersion} value={binding?.pointId||''} onChange={e=>changePointBinding(slot.slotId,e.target.value)}><option value="">请选择采集点</option>{binding&&!points.some(p=>p.id===binding.pointId)&&<option value={binding.pointId}>{pointLabel(boundPoint)}</option>}{points.map(p=><option key={p.id} value={p.id} title={p.name}>{pointLabel(p)}</option>)}</select></td><td>{binding?(points.some(p=>p.id===binding.pointId)?'已核验':'已绑定 · 待核验'):'待绑定'}</td></tr>;})}</tbody></table>{!device.slots.length&&<p className="ae-empty">当前设备尚未定义测点角色，可选择设备类型或在高级配置中添加。</p>}</div>
     {sourceCatalog?.error&&<p className="ae-note" role="status">{sourceCatalog.error} <button className="ae-link" onClick={()=>setSourceAttempt(n=>n+1)}>重新读取采集来源</button></p>}
     {!context.readOnly&&<label className="ae-ready"><input type="checkbox" disabled={!editable} checked={device.configurationStatus==='ready'} onChange={e=>m.patch({configurationStatus:e.target.checked?'ready':'pending'})}/>已核对必填属性与测点绑定</label>}
     {m.message&&<p className="ae-note" role="status">{m.message}</p>}
    </section></>:<div className="ae-empty" role="status">{matches.length?'请选择列表中的设备':filterState.emptyMessage}</div>}
    {(device||['stations','areas'].includes(m.selection?.list))&&<details className="ae-advanced" open={advancedOpen} onToggle={e=>setAdvancedOpen(e.currentTarget.open)}><summary>高级配置 <span>站点、区域、设备属性与专用配置</span></summary>{advancedOpen&&<div className="ae-advanced-content">{advanced}</div>}</details>}
   </section>
   <section id="ae-location-panel" role="tabpanel" aria-labelledby="ae-location-tab" hidden={tab!=='location'} className="ae-location">
    <CadEngineeringPanel key={pdfLocation.key} context={{...context,...(pdfLocation.screenId?{openReference:{screenId:pdfLocation.screenId}}:{}),placement:true,canCoordinateSave:context.editable&&!context.readOnly&&!context.locked,locked:context.locked||context.readOnly||pdfOpen||saving||!m.editable,sharedEquipmentSelection:true,sharedEquipmentId:device?.equipmentId||'',onEquipmentSelected:selectFromMap,canPositionEquipment,onPositionPlaced,onPositionUndone,canUndoPosition:editable&&tab==='location'}} workspaceRef={locationRef} onPendingChange={onLocationPending} onWorkspaceState={setLocation} onSaved={()=>{coordination.current.changed=true;}} renderWorkspace={loc=><LocationEditor loc={loc} device={device} directory={directory} editable={editable} roomEditable={roomEditable&&knownLocations&&!loc.locked} roomId={roomForPosition(device)} onRoomChange={changePositionRoom} readOnly={context.readOnly} deviceState={deviceState}
     visibleIds={new Set(mapDevices.map(d=>d.equipmentId))} canPositionEquipment={canPositionEquipment} onSelect={selectFromMap} onPdf={buildPdfEntry?()=>void openBuildPdf():openPdf} pdfReason={buildPdfEntry?buildPdfReason:pdfReason} buildPdfEntry={buildPdfEntry}/>}/>
   </section>
  </div></div>}
  <footer className={buildPath?"ae-foot":"ae-foot pc-module-footer"}><span>{context.readOnly?'当前已发布版本':'保存草稿后，需发布才在运行页生效'}{(reference?.equipmentId||reference?.fromMap)&&context.onReturn&&<button disabled={dirty||blocked||context.preparingPlacement} onClick={context.onReturn}>{reference.fromMap?'返回位置视图':'返回设备详情'}</button>}</span><details><summary>版本与恢复</summary><p>{m.page?.revisionId} · 修订 {m.page?.revisionRowVersion} · 目录 {m.page?.rowVersion}</p><button disabled={blocked||m.dirty||location.dirty} onClick={()=>{void m.load();void locationRef.current?.load();}}>刷新配置与位置</button>{location.dirty&&<button disabled={saving||location.busy} onClick={()=>void locationRef.current?.load()}>放弃位置修改并重新核对</button>}{m.dirty&&<button disabled={saving||m.busy} onClick={()=>void m.load()}>放弃设备配置修改</button>}</details>{!buildPath&&<div className="ae-save"><span className={dirty?'ae-amber':''} role="status">{status}</span>{context.readOnly?<button type="button" className="ae-primary" disabled={blocked||!context.canStartEditing} onClick={beginEditing}>{context.preparingPlacement?'正在打开草稿…':'开始编辑'}</button>:<><button type="button" disabled={blocked||!dirty||!m.editable} onClick={()=>void save()}><Check size={17}/>保存草稿</button>{context.onPublish&&<button type="button" className="ae-primary" disabled={blocked||!context.canPublish||!location.loaded||!!location.failure} title="保存当前修改，检查并发布整个工程草稿" onClick={()=>void checkAndEnable()}>检查并启用<ArrowRight size={17}/></button>}</>}</div>}</footer>
  </div>
  {context.placementDrafts&&<Dialog title="选择位置编辑草稿" className="ae-map-dialog" busy={context.preparingPlacement}
   onClose={()=>context.placementDrafts.choose(null)}>
   {context.placementDrafts.choices.map(draft=><button type="button" key={draft.revisionId} disabled={!context.canStartEditing}
    onClick={()=>context.placementDrafts.choose(draft)}>版本 {draft.revisionNumber} · {draft.changeNote} · {new Date(draft.updatedAtUtc).toLocaleString('zh-CN')}</button>)}
   {context.placementDrafts.more&&<button type="button" disabled={!context.canStartEditing} onClick={context.placementDrafts.loadMore}>更多草稿</button>}
  </Dialog>}
  {pdfOpen&&<PdfLocationDialog context={context} stationId={device?.stationId||directory?.stations[0]?.stationId} onClose={()=>setPdfOpen(false)} onChanged={pdfChanged} onPendingChange={onPdfPending}/>}
  {siteOpen&&<SiteModelDialog context={{...context,revisionId:context.revisionId||m.page?.revisionId}} directory={directory} revisionRowVersion={m.page?.revisionRowVersion}
   editable={m.editable&&!context.locked&&!dirty} initialDevice={device} onPendingChange={onSitePending}
   onClose={()=>setSiteScope(null)} onSaved={siteSaved}/>}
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
   <span id={`${id}-value`} title={selected.label}>{selected.label}</span><CaretDown size={14} aria-hidden="true"/>
  </button>
  <div ref={choices} className="ae-room-choices" id={`${id}-choices`} role="group" aria-labelledby={`${id}-label`} hidden={!expanded}>
   {entries.map(entry=><button key={entry.id} type="button" aria-pressed={entry.id===selected.id} onClick={()=>choose(entry.id)}>{entry.label}</button>)}
  </div>
 </div>;
}
function CoordinateDialog({scene,device,anchor,onPlace,onClose}){
 const [point,setPoint]=useState({x:anchor?.x??'',y:anchor?.y??''});
 return <Dialog title="按坐标定位" className="ae-map-dialog" onClose={onClose}>
  <form onSubmit={event=>{event.preventDefault();onPlace({x:Number(point.x),y:Number(point.y)});onClose();}}>
   <strong>{device.name}</strong>
   <div className="ae-coordinates">{['x','y'].map(key=><label key={key}>定位 {key.toUpperCase()}
    <input type="number" min="0" step="any" required max={key==='x'?scene.width-(anchor?.width??auxiliaryMarkerSize):scene.height-(anchor?.height??auxiliaryMarkerSize)}
     value={point[key]} onChange={e=>setPoint({...point,[key]:e.target.value})}/>
   </label>)}</div>
   <button className="ae-primary" type="submit"><MapPin/>确定位置</button>
  </form>
 </Dialog>;
}
function MorePositionActions({canPlace,disabled,onCoordinates,onRemove}){
 const [open,setOpen]=useState(false),root=useRef(null),trigger=useRef(null),id=useId();
 useEffect(()=>{
  if(!open)return;
  const closeOutside=event=>{if(!event.composedPath().includes(root.current))setOpen(false);};
  document.addEventListener('pointerdown',closeOutside);
  return()=>document.removeEventListener('pointerdown',closeOutside);
 },[open]);
 useEffect(()=>{if(disabled)setOpen(false);},[disabled]);
 function close(){setOpen(false);trigger.current?.focus();}
 return <div className="ae-position-more" ref={root}
  onBlur={e=>{if(e.relatedTarget&&!e.currentTarget.contains(e.relatedTarget))setOpen(false);}}
  onKeyDown={e=>{if(open&&e.key==='Escape'){e.preventDefault();close();}}}>
  <button type="button" disabled={disabled} ref={trigger} aria-expanded={open} aria-controls={id}
   onClick={()=>setOpen(value=>!value)}>更多<CaretDown aria-hidden="true"/></button>
  <div className="ae-position-options" role="group" aria-label="更多位置操作" id={id} hidden={!open}>
   <button type="button" disabled={disabled||!canPlace} onClick={()=>{close();onCoordinates();}}>输入坐标</button>
   <button type="button" className="ae-danger" disabled={disabled} onClick={()=>{close();onRemove();}}>移除位置</button>
  </div>
 </div>;
}
function LocationEditor({loc:l,device,directory,editable,roomEditable,roomId,onRoomChange,readOnly,deviceState,
 visibleIds,canPositionEquipment,onSelect,onPdf,pdfReason,buildPdfEntry}){
 const [relocate,setRelocate]=useState(false),[coordinates,setCoordinates]=useState(false);
 const id=device?.equipmentId,scene=l.scene;
 const elsewhere=l.deviceScreenId&&l.deviceScreenId!==scene?.screenId;
 const anchor=id&&scene?.elements.find(element=>element.equipmentId===id);
 const provisional=anchor?.placementStatus==='provisional';
 const room=device&&equipmentRoom(directory,device);
 const roomOptions=directory.areas.filter(a=>a.stationId===device?.stationId&&(a.type!=='floor'||a.areaId===device?.areaId))
  .map(area=>({id:area.areaId,label:equipmentLocation(directory,area).split(' / ').slice(1).join(' / ')}));
 const knownDevice=l.directory?.equipment.some(d=>d.equipmentId===id);
 const wrongStation=scene&&device&&!anchor&&scene.cadBackground?.stationId!==device.stationId;
 const canPlace=!!(editable&&!l.locked&&!elsewhere&&roomId&&device&&scene&&knownDevice&&!wrongStation);
 const canDrop=canPlace&&relocate;
 useEffect(()=>{setRelocate(false);setCoordinates(false);},[id,scene,roomId,readOnly]);
 const hint=elsewhere?(l.dirty?'设备在其他楼层，请先保存本图修改。':'设备在其他楼层。')
  :!device?'从左侧列表或图上选择设备。'
  :readOnly?(room?equipmentLocation(directory,device):'未分配房间')
  :!roomId?(roomOptions.length?(anchor?'选择所属房间，保留原图上位置。':'选择所属房间即可定位，无需在图上选点。'):'当前站点没有可选房间，请在设备配置的高级配置中添加区域。')
  :!anchor&&!relocate&&room?.type==='room'?'已按房间定位，无需指定坐标。'
  :!scene?'':!knownDevice?'请先保存设备配置，再定位。'
  :wrongStation?'请选择同一站点的位置图。'
  :canDrop?'点击图上目标位置，或按 Esc 取消。'
  :anchor?'拖动图标可调整位置。':'可选择房间自动定位，或在图上选点。';
 const tools=<>
  <label>位置图<select aria-label="配置位置画面" value={scene?.screenId||l.screenId} disabled={l.busy||l.dirty||l.blocked}
   title={l.dirty?'保存或放弃本图修改后可切换位置图':undefined} onChange={e=>l.chooseFloor(e.target.value)}>
   {!scene&&<option value="">选择位置图</option>}{l.screenChoices.map(s=><option key={s.screenId} value={s.screenId}>{s.name}</option>)}
  </select></label>
  {!readOnly&&scene&&<button type="button" disabled={!l.undoPosition} onClick={l.undoPosition} title="撤销上一次未保存的位置修改（最多 20 步）"><ArrowCounterClockwise size={16}/>撤销</button>}
  {!readOnly&&!buildPdfEntry&&scene&&<button className="ae-pdf-button" type="button" disabled={!!pdfReason}
   title={pdfReason||'从 PDF 平面图生成位置底图并匹配已有设备'} onClick={onPdf}><FilePdf size={16}/>从 PDF 生成</button>}
 </>;
 return <div className="ae-location-editor" onKeyDown={e=>{if(e.key==='Escape'&&!e.defaultPrevented)setRelocate(false);}}>
  {scene?<EquipmentPlacementMap key={scene.screenId} loc={l} deviceId={id} visibleIds={visibleIds}
   canDrag={key=>!l.locked&&canPositionEquipment(key)} canDrop={canDrop} onSelect={onSelect}>{tools}</EquipmentPlacementMap>
   :<>
    {!!l.screenChoices.length&&<div className="ae-map-toolbar">{tools}</div>}
    {l.failure||l.busy?<div className="ae-empty" role="status">{l.busy?l.message:'未能打开位置图'}</div>
     :<div className="ae-pdf-empty"><FilePdf size={44} aria-hidden="true"/><h3>尚未建立位置底图</h3>
      {readOnly?<p>开始编辑后，可从 PDF 平面图生成底图。</p>:<>
       <button type="button" className={`ae-primary${buildPdfEntry?' ae-pdf-empty-target':''}`} disabled={!!pdfReason} title={pdfReason} onClick={onPdf}>
        <FilePdf size={18} aria-hidden="true"/>{buildPdfEntry?'从 PDF 生成平面图':'从 PDF 快速生成'}</button>
       <small>{pdfReason||'保留已有设备、人工位置和测点绑定'}</small>
      </>}
     </div>}
   </>}
  {(l.failure||l.blocked)&&<div className="ae-position-error" role="alert">{l.message}
   <button type="button" disabled={l.busy} onClick={()=>void l.load()}>{l.dirty?'放弃位置修改并重新核对':'重新读取并核对位置'}</button>
  </div>}
  <section className="ae-position-bar" aria-label="所选设备位置">
   <div className="ae-selection">
    {device&&<div><span className={`ae-badge ${deviceState.kind}`}>{deviceState.label}</span>
     <strong title={device.name}>{device.name}</strong></div>}
    <p role="status">{hint}</p>
   </div>
   {elsewhere&&!l.dirty&&<button type="button" disabled={l.busy||l.blocked} onClick={()=>l.chooseFloor(l.deviceScreenId)}>前往所在楼层</button>}
   {!readOnly&&device&&!elsewhere&&<div className="ae-position-controls">
    <RoomPicker key={id} value={roomId} options={roomOptions} disabled={!roomEditable||!roomOptions.length} onChange={onRoomChange}/>
    {anchor?<div className="ae-position-actions" role="group" aria-label="位置操作">
     {canPlace&&(provisional||!room)&&<button type="button" className="ae-primary" onClick={()=>l.place(id,{x:anchor.x,y:anchor.y})}><Check/>确认当前位置</button>}
     <button type="button" disabled={!canPlace} aria-pressed={relocate} onClick={()=>setRelocate(value=>!value)}><MapPin/>{relocate?'取消选点':'重新选点'}</button>
     <MorePositionActions key={id} canPlace={canPlace} disabled={l.locked||!editable} onCoordinates={()=>setCoordinates(true)}
      onRemove={()=>l.change(removeCadEquipment(scene,id),id)}/>
    </div>:canPlace&&<>
     <button type="button" aria-pressed={relocate} onClick={()=>setRelocate(value=>!value)}><MapPin/>{relocate?'取消选点':'图上选点'}</button>
     {relocate&&<button type="button" onClick={()=>setCoordinates(true)}>输入坐标</button>}
    </>}
   </div>}
  </section>
  {coordinates&&canPlace&&<CoordinateDialog scene={scene} device={device} anchor={anchor} onClose={()=>setCoordinates(false)} onPlace={p=>l.place(id,p)}/>}
 </div>;
}
