import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {CornersIn,CornersOut} from '@phosphor-icons/react';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {isPdfOutlineBackground} from '../screens/cad-background.mjs';
import {sceneCanvasHeight} from '../screens/scene-viewport.mjs';
import {chooseLocation,locationEntry,locationPointIds,moduleDrawingViewport,scopedLocations,scopedLocationModels} from './location-model.mjs';
import {linkDetail,loadFloorCatalog,sf6Room} from './sf6-reference.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {floorRelief,reliefDirectory} from './floor-relief.mjs';
import {FloorRelief,FloorViewBar} from './FloorRelief.jsx';
import {SpatialFloor} from './spatial/SpatialFloor.jsx';
import {buildFloorGeometry,floorDeviceMarkers} from './spatial/floor-geometry.mjs';
import {floorStackEntries} from './spatial/floor-stack.mjs';
import {locationDrawingFloor,locationFloorTitle} from './location-floor-title.mjs';
import {auxiliaryAsset} from './native-assets.mjs';
import {locationDevicePresentation,locationMarkers} from './location-presentation.mjs';
import {authorizeOverviewLocation} from './overview-locations.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
import {AuxiliaryMapMarker} from './AuxiliaryMapMarker.jsx';
import {FloorAlarmCounts,LocationAlarmGroup,floorAlarmLabel,locationAlarms} from './LocationAlarms.jsx';
import {UnlocatedEquipment} from './UnlocatedEquipment.jsx';
import {useLocationMapNavigation} from './use-location-map-navigation.mjs';
import {locationRoomLabels,overviewRoomMarkers} from './overview-room-markers.mjs';
import {describeRoom,locationAlarm,locationPriority,moduleLocationRooms,moduleLocationSummary,moduleRoomLayout,moduleRoomOutline} from './module-location-rooms.mjs';

const emptyRoomFilter={type:'',cluster:null,status:'',query:'',order:[],entryFocus:null};
const roomStatuses=[['','全部'],['normal','正常'],['alarm','告警'],['warning','异常'],['offline','未知']];
const hasStatus=(device,status)=>!status||(status==='alarm'?locationAlarm(device):
  status==='offline'?device.status==='offline':!locationAlarm(device)&&device.status===status);

export function AuxiliaryLocation({floorDisplay,projectId,revisionId,devices,areas=[],models=[],readings,context,overviewGroup,overviewEntries,onOverviewFloor,directoryControls,alarms,alarmHost,unlocatedHost,onOpenPlacement,onSelectDevice,onClearDevice,onPoints,onSessionExpired,onLocationChange,onLocationSelection,onAvailability,preview=false}){
  const [catalog,setCatalog]=useState([]),[selected,setSelected]=useState(''),[loadedMap,setMap]=useState(null),[message,setMessage]=useState('正在读取工程位置图目录…');
  const scene=loadedMap?.scene;
  const canvas=useRef(null),[size,setSize]=useState({width:320,height:240}),[fit,setFit]=useState(0);
  const mapPanel=useRef(null),fullscreenPending=useRef(false),[mapFullscreen,setMapFullscreen]=useState('');
  const FullscreenIcon=mapFullscreen?CornersIn:CornersOut;
  const [referenceVisible,setReferenceVisible]=useState(false);
  const [catalogState,setCatalogState]=useState('loading');
  const [activeGroup,setActiveGroup]=useState(''),[roomKey,setRoomKey]=useState('');
  const groupTrigger=useRef(null);
  const [roomFilter,setRoomFilter]=useState(emptyRoomFilter);
  const priorSelection=useRef(null),groupPanel=useRef(null),selectedFloorTab=useRef(null);
  const callbacks=useRef({});callbacks.current={onPoints,onSessionExpired,onLocationChange,onLocationSelection,onAvailability};
  const scopeKey=JSON.stringify([context?.stationId,context?.equipmentIds||[]]);
  const choices=useMemo(()=>scopedLocations(catalog,context),[catalog,scopeKey]);
  const focus=JSON.stringify([context?.selectedEquipmentId,context?.focus]),previousFocus=useRef({key:'',deviceId:''});
  useEffect(()=>{
    const panel=mapPanel.current,owner=panel.ownerDocument;
    function syncFullscreen(){
      const active=panel.getRootNode().fullscreenElement===panel;
      setMapFullscreen(current=>active?'native':current==='native'?'':current);
    }
    owner.addEventListener('fullscreenchange',syncFullscreen);
    return()=>owner.removeEventListener('fullscreenchange',syncFullscreen);
  },[]);
  useEffect(()=>{
    if(!mapFullscreen)return;
    const panel=mapPanel.current,owner=panel.ownerDocument;
    function escape(event){
      if(event.key!=='Escape'||event.defaultPrevented||event.composedPath().some(node=>node.matches?.('dialog[open],[role="dialog"]')))return;
      event.stopPropagation();
      if(mapFullscreen==='window')setMapFullscreen('');
      else if(panel.getRootNode().fullscreenElement===panel)void owner.exitFullscreen().catch(()=>{});
    }
    owner.addEventListener('keydown',escape,true);
    return()=>owner.removeEventListener('keydown',escape,true);
  },[mapFullscreen]);
  useEffect(()=>{
    if(mapFullscreen!=='window')return;
    const host=mapPanel.current.getRootNode().host;
    host?.setAttribute('data-map-window-expanded','true');
    return()=>host?.removeAttribute('data-map-window-expanded');
  },[mapFullscreen]);
  useEffect(()=>{
    let stopped=false;const controller=new AbortController();setCatalogState('loading');setCatalog([]);setSelected('');setMap(null);callbacks.current.onPoints?.([]);setMessage('正在读取工程位置图目录…');
    const client=createAuxiliaryLocationClient({projectId,revisionId});
    if(overviewGroup){
      void authorizeOverviewLocation(overviewGroup,client,revisionId,controller.signal,{published:!preview}).then(async()=>{
        const map=await linkDetail(overviewGroup.scene,overviewGroup.entries[0],overviewGroup.pointIds,
          {client,signal:controller.signal,revisionId,context,devices,models});
        if(!stopped){setMap(map);callbacks.current.onPoints?.(map.pointIds);}
      }).catch(error=>{if(!stopped){setMap(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
      return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
    }
    void loadFloorCatalog(client,revisionId,controller.signal,{published:!preview,retainScenes:!preview,devices,models}).then(entries=>{
      if(stopped)return;setCatalog(entries);setCatalogState('loaded');setMessage(entries.length?'当前筛选没有可用的设备位置图。':'尚未配置工程位置图，可在工程配置中生成或导入平面图并定位设备。');
    }).catch(error=>{if(!stopped){controller.abort();setCatalogState('error');setCatalog([]);setMap(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
  },[projectId,revisionId,context?.reload,overviewGroup,preview]);
  useEffect(()=>{
    if(!overviewGroup&&catalogState==='loaded')callbacks.current.onAvailability?.({projectId,revisionId,stationId:context?.stationId,module:context?.module,focus:context?.focus,equipmentIds:context?.equipmentIds,empty:choices.length===0});
  },[projectId,revisionId,catalogState,choices,overviewGroup,context?.module,context?.focus]);
  useEffect(()=>{
    if(overviewGroup||catalogState!=='loaded')return;
    const {key,deviceId}=previousFocus.current;
    const changed=key!==focus,cleared=changed&&deviceId&&!context?.selectedEquipmentId;
    previousFocus.current={key:focus,deviceId:context?.selectedEquipmentId};
    const followScreenId=changed&&!context?.preferredScreenId?context?.followScreenId:'';
    setSelected(previous=>{
      // Selecting an unplaced device must not jump to the most populated floor.
      if(changed&&context?.selectedEquipmentId&&!catalog.some(entry=>entry.equipmentIds.includes(context.selectedEquipmentId))){
        return previous;
      }
      const onCurrent=previous&&context?.selectedEquipmentId&&choices.some(choice=>choice.screenId===previous&&
        (choice.equipmentIds.includes(context.selectedEquipmentId)||previous===scene?.screenId&&loadedMap?.linked?.has(context.selectedEquipmentId)));
      return chooseLocation(catalog,context,changed&&!onCurrent&&!cleared?(context?.preferredScreenId||followScreenId||''):previous,!!followScreenId);
    });
  },[catalog,catalogState,scopeKey,focus,overviewGroup]);
  function reportLocationSelection(screenId){
    callbacks.current.onLocationSelection?.({projectId,revisionId,stationId:context?.stationId,module:context?.module,focus:context?.focus,screenId});
  }
  useEffect(()=>{
    if(!overviewGroup&&choices.some(choice=>choice.screenId===selected&&!choice.overBudget))reportLocationSelection(selected);
  },[overviewGroup,choices,selected,focus]);
  useEffect(()=>{
    selectedFloorTab.current?.scrollIntoView?.({block:'nearest',inline:'nearest'});
  },[choices,selected]);
  function selectLocation(screenId){
    if(!choices.some(choice=>choice.screenId===screenId&&!choice.overBudget))return;
    // A manual tab change is not a request to locate the previous device
    // again, even if both drawings reference the same equipment.
    if(screenId!==selected&&context?.selectedEquipmentId)onClearDevice?.();
    reportLocationSelection(screenId);setSelected(screenId);
  }
  const detailScope=catalog.find(entry=>entry.screenId===selected)?.sf6Source?scopeKey:'';
  useEffect(()=>{
    if(overviewGroup)return;
    setMap(null);callbacks.current.onPoints?.([]);callbacks.current.onLocationChange?.(null);if(!selected){if(catalog.length)setMessage('当前筛选没有可用的设备位置图。');return;}
    let stopped=false;const controller=new AbortController();setMessage(preview?'正在读取草稿平面图…':'正在读取已发布平面图…');
    const client=createAuxiliaryLocationClient({projectId,revisionId});
    void client.get(selected,!preview,controller.signal).then(async body=>{
      if(stopped)return;
      if(body.revisionId!==revisionId)throw new Error('位置图版本已变化，请重新读取工程。');
      const entry=locationEntry(body.scene,body.rowVersion);
      const catalogEntry=catalog.find(item=>item.screenId===selected&&item.rowVersion===body.rowVersion);
      if(!entry||!scopedLocations([catalogEntry||entry],context).length)throw new Error('此画面没有当前设备的位置关联。');
      if(entry.overBudget)throw new Error('此位置图超过32个实时点，请拆分位置图。');
      const pointIds=locationPointIds(body.scene,devices);if(pointIds.length>auxiliaryPointBudget)throw new Error(`此位置图超过 ${auxiliaryPointBudget} 个设备点，请缩小筛选范围。`);
      const map=await linkDetail(body.scene,catalogEntry,pointIds,{client,signal:controller.signal,revisionId,context,devices,models});
      if(stopped)return;
      setMap(map);setMessage('已打开对应设备平面图，点击设备查看详情。');
      callbacks.current.onPoints?.(map.pointIds);
    }).catch(error=>{if(!stopped){setMessage(error.message);callbacks.current.onPoints?.([]);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onLocationChange?.(null);};
  },[projectId,revisionId,selected,context?.reload,overviewGroup,preview,detailScope]);
  useEffect(()=>overviewGroup?()=>callbacks.current.onLocationChange?.(null):undefined,[overviewGroup]);
  useEffect(()=>{
    const element=canvas.current;if(!element)return;
    const resize=()=>{if(element.clientWidth>0&&element.clientHeight>0)setSize(previous=>previous.width===element.clientWidth&&previous.height===element.clientHeight?previous:{width:element.clientWidth,height:element.clientHeight});};
    resize();const observer=new ResizeObserver(resize);observer.observe(element);element.scrollTo({top:0,left:0});return()=>observer.disconnect();
  },[scene,context?.fit,fit]);
  const visibleModels=useMemo(()=>scopedLocationModels(models,context),[models,scopeKey]);
  const unlocated=useMemo(()=>{
    if(catalogState!=='loaded'||!unlocatedHost)return [];
    const located=new Set(catalog.flatMap(entry=>entry.equipmentIds));
    return devices.filter(device=>visibleModels.has(device.equipmentId)&&!located.has(device.equipmentId));
  },[catalog,catalogState,devices,visibleModels,unlocatedHost]);
  const markers=useMemo(()=>scene?locationMarkers(scene,devices).filter(marker=>visibleModels.has(marker.equipmentId)):[],[scene,devices,visibleModels]);
  const roomMarkers=useMemo(()=>scene?overviewRoomMarkers(scene,markers,visibleModels):[],[scene,markers,visibleModels]);
  const art=useMemo(()=>scene?floorArtwork(locationEntry(scene,'')):null,[scene]);
  const reliefPlan=useMemo(()=>floorRelief(scene,art),[scene,art]);
  const geometry=useMemo(()=>!preview&&scene?.cadBackground?.stationId===context?.stationId
    ?buildFloorGeometry(scene,reliefPlan):null,[scene,reliefPlan,preview,context?.stationId]);
  const localDisplay=useState({relief:null,spatial:!!overviewGroup&&context?.spatialOverview});
  const [display,setDisplay]=floorDisplay||localDisplay;
  const [spatialError,setSpatialError]=useState('');
  const spatial=!!geometry&&!!display.spatial;
  const floorMarkers=useMemo(()=>spatial?floorDeviceMarkers(scene,roomMarkers):[],[scene,spatial,roomMarkers]);
  const relief=spatial||!!reliefPlan&&(display.relief??!!overviewGroup);
  const plan=reliefPlan?.image?reliefPlan:spatial?geometry:reliefPlan||geometry;
  const stackEntries=useMemo(()=>spatial?floorStackEntries({scene,entries:overviewEntries||choices,areas,stationId:context.stationId}):[],
    [spatial,scene,overviewEntries,choices,areas,context?.stationId]);
  const sourceRooms=useMemo(()=>scene?moduleLocationRooms(scene,roomMarkers,devices,areas):[],[scene,roomMarkers,devices,areas]);
  const assignedRooms=useMemo(()=>plan?reliefDirectory(plan.zones,sourceRooms):[],[plan,sourceRooms]);
  // Calibrated rooms carry the actual drawing bounds in both views. The
  // illustration pixels are used only by the 2.5D overlay.
  const placedRooms=plan?.image?.rooms?assignedRooms:sourceRooms;
  const linkedRoom=useMemo(()=>sf6Room(plan,loadedMap?.linked,visibleModels,markers),[plan,loadedMap,visibleModels,markers]);
  const flatRooms=useMemo(()=>linkedRoom?[...placedRooms,linkedRoom]:placedRooms,[placedRooms,linkedRoom]);
  const illustratedRooms=useMemo(()=>{
    return linkedRoom?assignedRooms.map(room=>room.key===linkedRoom.key?
      describeRoom({...room,members:[...room.members,...linkedRoom.members]}):room):assignedRooms;
  },[assignedRooms,linkedRoom]);
  const floor=useMemo(()=>plan?describeRoom({key:'all-placed',name:plan.image?.rooms?plan.image.file+' 全部设备':'本图设备',box:plan.bounds,
    members:flatRooms.flatMap(room=>room.members)}):null,[plan,flatRooms]);
  const rooms=relief?(roomKey===floor.key?[...illustratedRooms,floor]:illustratedRooms):flatRooms;
  const activeRoom=rooms.find(room=>room.key===roomKey);
  const unmatched=roomMarkers.filter(marker=>marker.roomKey==='unmatched');
  const unmatchedCount=unmatched.reduce((count,marker)=>count+marker.memberCount,0);
  const group=unmatched.find(marker=>marker.key===activeGroup);
  const screenName=choices.find(item=>item.screenId===scene?.screenId)?.name??scene?.name;
  const directoryKey=JSON.stringify(rooms.map(({key,name,equipmentIds})=>({key,name,equipmentIds})));
  const roomMembers=new Map(activeRoom?.members?.filter(({device})=>!roomFilter.cluster||roomFilter.cluster.ids.has(device.id))
    .map(member=>[member.device.id,member]));
  const typeIds=roomFilter.type?new Set(activeRoom?.types?.find(type=>type.key===roomFilter.type)?.members.map(({device})=>device.id)):null;
  const query=roomFilter.query.trim().toLocaleLowerCase();
  const directoryIds=[...new Set([...roomFilter.order,...roomMembers.keys()])].filter(id=>{
    const member=roomMembers.get(id);if(!member||typeIds&&!typeIds.has(id))return false;
    const {device,view}=member;
    return hasStatus(device,roomFilter.status)&&(!query||`${device.name} ${device.displayName||''} ${device.code} ${view.code} ${relief?view.location:''}`.toLocaleLowerCase().includes(query));
  });
  const listKey=JSON.stringify(directoryIds);
  const alerts=useMemo(()=>!preview&&!overviewGroup&&catalogState==='loaded'&&context?.module&&alarms?.length
    ?locationAlarms(alarms,models,visibleModels,context,catalog):null,
    [preview,overviewGroup,catalogState,context?.module,scopeKey,alarms,models,visibleModels,catalog]);
  const floorDirectory=!activeRoom||activeRoom===floor||activeRoom===linkedRoom&&!placedRooms.length;
  const unplaced=floorDirectory?alerts?.unplaced:undefined;
  const unplacedKey=JSON.stringify([...new Set(unplaced?.map(alarm=>alarm.device))]);
  const roomScope=activeRoom?new Set(directoryIds):null;
  const localAlerts=alerts?.floors.get(scene?.screenId)?.filter(alarm=>!roomScope||roomScope.has(alarm.device));
  useEffect(()=>{
    if(!scene)return;
    const entry=overviewGroup?.entries.find(item=>item.equipmentIds.includes(context?.selectedEquipmentId))||overviewGroup?.entries[0];
    callbacks.current.onLocationChange?.({projectId,revisionId,stationId:context?.stationId,overviewScope:overviewGroup?.id,
      illustrated:spatial||relief&&!!plan.image,mappedFloor:relief&&!!plan.image?.rooms,screenId:entry?.screenId||scene.screenId,screenName:entry?.name||screenName,roomGroups:JSON.parse(directoryKey),roomKey,
      directoryIds:JSON.parse(listKey),unplacedAlarmIds:JSON.parse(unplacedKey),roomEntryFocus:roomFilter.entryFocus});
  },[scene?.screenId,screenName,relief,spatial,directoryKey,roomKey,listKey,unplacedKey,roomFilter.entryFocus,overviewGroup,projectId,revisionId,context?.stationId,context?.selectedEquipmentId]);
  useEffect(()=>{
    setSpatialError('');setReferenceVisible(false);setActiveGroup('');setRoomKey('');setRoomFilter(emptyRoomFilter);
    groupTrigger.current=null;
    if(relief&&!context?.selectedEquipmentId){
      openRoom(floor.key,'',false,[floor]);
    }else if(linkedRoom&&!placedRooms.length)openRoom(linkedRoom.key,'',!!context?.selectedEquipmentId);
  },[scene?.screenId,revisionId]);
  useEffect(()=>{if(activeGroup)groupPanel.current?.focus();},[activeGroup]);
  useEffect(()=>{
    if(!scene||!context?.selectedEquipmentId)return;
    const request=JSON.stringify([scene.screenId,focus,spatial,relief]);
    if(priorSelection.current===request)return;
    const room=activeRoom?.equipmentIds.includes(context?.selectedEquipmentId)?activeRoom:rooms.find(room=>room.equipmentIds.includes(context?.selectedEquipmentId));
    if(room){
      priorSelection.current=request;
      if(room.key!==roomKey||!directoryIds.includes(context.selectedEquipmentId))openRoom(room.key,'',true);
    }
  },[scene,focus,directoryKey,overviewGroup,spatial,relief]);
  const projectReference=scene&&locationEntry(scene,'')?.projectReference===true;
  const summary=scene&&!projectReference?moduleLocationSummary(scene,linkedRoom?activeRoom||floor:overviewGroup?activeRoom:undefined,markers,devices,areas,visibleModels):null;
  const height=scene?sceneCanvasHeight(scene,true):560;
  const illustration=relief&&!spatial&&!referenceVisible?plan.image:null;
  const fitted=useMemo(()=>{
    if(!illustration)return scene?moduleDrawingViewport(scene,size,height,!!mapFullscreen):{frame:null,zoom:1};
    const {width,height:artHeight}=illustration;
    return {frame:{x:0,y:0,width,height:artHeight},zoom:Math.min(size.width/width,size.height/artHeight)};
  },[scene,size,height,mapFullscreen,illustration]);
  const background=scene?{...scene,background:art?'transparent':scene.background,elements:scene.elements.filter(element=>!element.equipmentId&&!art)}:null;
  const onThisMap=scene?.elements.some(element=>element.equipmentId===context?.selectedEquipmentId)||linkedRoom?.equipmentIds.includes(context?.selectedEquipmentId);
  const pending=markers.filter(marker=>marker.placementStatus==='provisional').length;
  const cadOutlineOnly=isPdfOutlineBackground(scene?.cadBackground);
  const reference=cadOutlineOnly?scene.resources.find(resource=>['image/jpeg','image/png'].includes(resource.mediaType)):null;
  const navigation=useLocationMapNavigation(canvas,fitted,size,{enabled:!!scene&&!spatial&&(!overviewGroup||relief)&&!referenceVisible,scope:JSON.stringify([projectId,revisionId,preview,scene?.screenId,relief])});
  const {frame,zoom}=navigation;
  const missingLocation=!overviewGroup&&catalogState==='loaded'&&context?.selectedEquipmentId
    &&!choices.some(item=>item.equipmentIds.includes(context.selectedEquipmentId));
  const missingModel=display.spatial&&scene&&!geometry;
  const planNote=spatialError||(missingLocation?'所选设备尚未定位':null)||(missingModel?'此图没有可用的三维轮廓，已显示'+(relief?'2.5D':'平面图'):null)||(!scene?message:pending?`${pending} 台设备的位置待复核`
    :projectReference?'工程参考图 · 设备位置尚未匹配':'');
  const planSource=scene&&!projectReference&&(onThisMap||!context?.selectedEquipmentId)
    ?art?'示意布局':preview?'草稿位置图':'已发布位置图'
    :scene&&context?.selectedEquipmentId?'所选设备未在本图定位':'';
  const referenceButton=reference&&<button type="button" className="link-button aux-location-source" aria-pressed={referenceVisible}
    onClick={()=>setReferenceVisible(value=>!value)}>{referenceVisible?(spatial?'返回三维':relief?'返回 2.5D':'返回轮廓平面'):'原图对照'}</button>;
  const topSource=reference?'':planSource;
  const showPlanNote=(missingModel||spatialError||!overviewGroup||!scene||projectReference||pending>0)&&(planNote||topSource);
  function closeGroup(){
    setActiveGroup('');
    (groupTrigger.current||selectedFloorTab.current)?.focus({preventScroll:true});
    groupTrigger.current=null;
  }
  function openRoom(key,type='',fromDevice=false,directory=rooms,cluster=null){
    const room=directory.find(item=>item.key===key);
    const order=[...new Set(room?.members?.slice().sort((a,b)=>locationPriority(a.device)-locationPriority(b.device)).map(({device})=>device.id))];
    const entryFocus=key&&!fromDevice?context?.focus??null:null;
    setRoomKey(key);setRoomFilter({...emptyRoomFilter,type,order,entryFocus,cluster});setActiveGroup('');
  }
  function leaveRoom(){
    onClearDevice?.();openRoom('');
    const trigger=overviewGroup?(groupTrigger.current?.isConnected?groupTrigger.current:mapPanel.current):selectedFloorTab.current;
    trigger?.focus({preventScroll:true});groupTrigger.current=null;
  }
  const selectDevice=id=>{const device=devices.find(item=>item.equipmentId===id);if(device)onSelectDevice(device);};
  const selectedDeviceId=activeRoom&&roomFilter.entryFocus===context?.focus?'':context?.selectedEquipmentId;
  const indirectRoom=spatial&&selectedDeviceId&&!floorMarkers.some(marker=>marker.equipmentId===selectedDeviceId)
    ?illustratedRooms.find(room=>room.equipmentIds.includes(selectedDeviceId)):null;
  useEffect(()=>{
    if(spatial||!scene||!selectedDeviceId)return;
    if(!relief){
      navigation.reveal(markers.find(item=>item.equipmentId===selectedDeviceId));
      return;
    }
    // The artwork uses image coordinates. Only reveal its calibrated room.
    const room=illustratedRooms.find(room=>room.equipmentIds.includes(selectedDeviceId));
    const zone=plan.zones.findIndex(zone=>zone.key===room?.key);
    const box=plan.zones[zone]?.box;
    if(box)navigation.reveal(plan.image?.regions?.[zone]||{x:(box[0]+box[2])/2,y:(box[1]+box[3])/2});
  },[focus,scene,spatial,relief,selectedDeviceId]);
  const pickAlarmDevice=id=>{
    if(id===selectedDeviceId)onClearDevice?.();
    else selectDevice(id);
  };
  function switchView(mode){
    const next=mode!==false;
    if(next===relief&&(mode==='spatial')===spatial)return;
    setSpatialError('');
    navigation.reset();
    if(mode==='spatial'){
      if(!selectedDeviceId)showFloor();
      setDisplay(current=>({...current,spatial:true}));
      return;
    }
    const target=reliefPlan;
    const directory=!next?flatRooms:target===plan?illustratedRooms:reliefDirectory(target.zones,sourceRooms);
    const id=selectedDeviceId||activeRoom?.equipmentIds[0];
    const sameRoom=plan?.image?.rooms&&directory.find(item=>item.key===activeRoom?.key);
    const room=sameRoom||id&&directory.find(item=>item.equipmentIds.includes(id)&&(selectedDeviceId||activeRoom.equipmentIds.every(value=>item.equipmentIds.includes(value))));
    if(next&&!room&&!selectedDeviceId)openRoom(floor.key,'',false,[floor]);
    else openRoom(room?.key||'','',!!selectedDeviceId,directory);
    setDisplay(current=>({...current,spatial:false,relief:next}));
  }
  function showFloor(){
    onClearDevice?.();
    openRoom(floor.key,'',false,[floor]);
  }
  function chooseZone(event,room,id){
    if(activeRoom===room&&(id?id===selectedDeviceId:!selectedDeviceId)){showFloor();return;}
    groupTrigger.current=event.currentTarget;
    openRoom(room.key,'',!!id,[room]);
    if(id)selectDevice(id);
  }
  const roomLabels=useMemo(()=>scene?locationRoomLabels(scene):[],[scene]);
  const layout=scene&&!relief?moduleRoomLayout(placedRooms,fitted.frame,zoom,selectedDeviceId,roomLabels):null;
  const roomBounds=!relief&&activeRoom!==linkedRoom&&moduleRoomOutline(scene,activeRoom)?.box;
  const setFilter=patch=>setRoomFilter(previous=>({...previous,...patch}));
  function handleLocationKey(event){
    if(event.key!=='Escape'||event.target.closest('dialog[open]'))return;
    if(mapFullscreen){
      event.stopPropagation();
      if(mapFullscreen==='window')setMapFullscreen('');
    }else if(group){event.stopPropagation();closeGroup();}
    else if(relief&&(activeRoom||selectedDeviceId)){event.stopPropagation();showFloor();}
    else if(overviewGroup&&(activeRoom||selectedDeviceId)){event.stopPropagation();leaveRoom();}
    else if(selectedDeviceId&&onClearDevice){event.stopPropagation();onClearDevice();}
    else if(activeRoom&&!activeGroup){event.stopPropagation();leaveRoom();}
  }
  function clearMapBackground(){
    if(activeRoom){if(relief)showFloor();else leaveRoom();return;}
    onClearDevice?.();
    if(group)closeGroup();
  }
  async function toggleMapFullscreen(){
    const panel=mapPanel.current;
    if(fullscreenPending.current||!panel)return;
    if(mapFullscreen==='window'){setMapFullscreen('');return;}
    const owner=panel.ownerDocument;
    const active=panel.getRootNode().fullscreenElement===panel;
    fullscreenPending.current=true;
    try{
      if(active)await owner.exitFullscreen();
      else if(owner.fullscreenEnabled&&panel.requestFullscreen){
        await panel.requestFullscreen({navigationUI:'hide'});
        if(panel.isConnected)setMapFullscreen(panel.getRootNode().fullscreenElement===panel?'native':'window');
      }else setMapFullscreen('window');
    }catch{
      if(!active&&panel.isConnected)setMapFullscreen('window');
    }finally{fullscreenPending.current=false;}
  }
  const floorImage=plan?.image;
  const level=overviewGroup&&floorImage&&({cables:'B1',detail:'1F · SF₆'}[floorImage.file]||floorImage.file);
  const showViewSwitch=(!!reliefPlan||!!geometry)&&!referenceVisible;
  return <section ref={mapPanel} className="aux-location" tabIndex={overviewGroup?-1:undefined} data-map-fullscreen={mapFullscreen||undefined}
    onKeyDown={handleLocationKey} data-location-state={scene?'ready':catalogState==='loaded'&&!choices.length?'empty':catalogState} aria-label={preview?'草稿设备位置视图':projectReference?'已发布工程参考图':'已发布设备位置视图'}>
    {(!overviewGroup||showViewSwitch)&&<header className="panel-head aux-floor-toolbar">
      {floorImage?
        <strong className="aux-floor-title" title={illustration?'固定陈设示意，实际位置请查看平面图':undefined}>
          <img className="icon" alt="" src={auxiliaryAsset('building.svg')}/>控制楼{level&&<span>{level}</span>}
        </strong>:!overviewGroup&&choices.length>0&&<span className="location-floor-label">楼层图</span>}
      {!floorImage&&overviewGroup&&context.spatialOverview&&<strong className="aux-floor-title" title={overviewGroup.label}>
        <img className="icon" alt="" src={auxiliaryAsset('building.svg')}/><span>{overviewGroup.label}</span>
      </strong>}
      {!overviewGroup&&<div className="floor-tabs location-floor-tabs" role="tablist" aria-label={preview?"草稿设备位置图":"已发布设备位置图"}>
        {choices.map(item=>{
          const current=selected===item.screenId,artwork=floorArtwork(item);
          const floorInfo=locationDrawingFloor(artwork?.tabLabel||item.name);
          const records=alerts?.floors.get(item.screenId);
          const title=[locationFloorTitle(item.name,floorInfo),records?.length&&floorAlarmLabel(records),
            records?.length&&item.sf6References?.some(id=>records.some(record=>record.device===id))&&'包含 1F 关联告警'].filter(Boolean).join(' · ');
          return <button type="button" role="tab" key={item.screenId} ref={current?selectedFloorTab:null} aria-selected={current}
            className={current?'active':''} disabled={item.overBudget} title={item.overBudget?`${title} · 图纸超过点位预算`:title} onClick={()=>selectLocation(item.screenId)}>
              {artwork&&floorInfo?floorInfo.label:item.name}<FloorAlarmCounts records={records}/>
            </button>;
        })}
      </div>}
      <div className="map-controls">
        {!overviewGroup&&activeRoom&&!relief&&<button type="button" className="button" onClick={leaveRoom}>返回设备目录</button>}
        {overviewGroup&&relief&&!spatial&&navigation.zoomed&&<button type="button" className="link-button" onClick={navigation.reset}>适应画面</button>}
        {showViewSwitch&&<FloorViewBar relief={relief} hasRelief={!!reliefPlan} spatial={spatial} hasSpatial={!!geometry} onMode={switchView}/>}
        {!overviewGroup&&scene&&!spatial&&<button type="button" className="button" onClick={()=>{navigation.reset();setFit(value=>value+1);}}><img className="icon" src={auxiliaryAsset('expand.svg')} alt=""/>适应画面</button>}
        {(!overviewGroup||context.spatialOverview)&&(scene||mapFullscreen)&&<button type="button" className="button" aria-pressed={!!mapFullscreen} onClick={toggleMapFullscreen}>
          <FullscreenIcon className="icon" aria-hidden="true"/>{mapFullscreen?'退出全屏':'全屏'}
        </button>}
      </div>
    </header>}
    <div className="map-body aux-location-body" data-illustrated={!!illustration||undefined} data-module-location={!overviewGroup||undefined}>
      {showPlanNote&&<div className="plan-top-note" role="status">
        {planNote&&<span>{planNote}</span>}
        {topSource&&<span className="aux-location-source">{topSource}</span>}
      </div>}
      <div ref={canvas} className="aux-location-canvas" data-map-zoomed={navigation.zoomed||undefined}
        data-map-panning={navigation.panning||undefined}>
        {scene&&!spatial&&(navigation.zoomed||selectedDeviceId&&onClearDevice||activeRoom||group)&&<button type="button" tabIndex={-1}
          className="aux-location-background-action" aria-label="清除图上选中"
          onPointerDown={navigation.startPan} onPointerMove={navigation.movePan} onPointerUp={navigation.finishPan}
          onPointerCancel={navigation.stopPan} onLostPointerCapture={navigation.stopPan}
          onClick={()=>{if(!navigation.consumePanClick())clearMapBackground();}}/>}
        {!overviewGroup&&catalogState==='loaded'&&!choices.length&&<div className="aux-location-empty"><strong>当前设备尚未配置位置图</strong><p>可先通过设备列表查看全部信号和量测。</p><button type="button" className="button" data-mode="cards">查看设备列表</button></div>}{scene&&referenceVisible&&reference?<img className="aux-plan-reference" src={`data:${reference.mediaType};base64,${reference.dataBase64}`} alt={screenName+'原图对照'}/>:spatial?
        <SpatialFloor key={JSON.stringify([projectId,revisionId,context.stationId,scene.screenId,context.reload])}
          {...{geometry,projectId,revisionId,areas,stackEntries,rooms,onSessionExpired}}
          markers={floorMarkers} roomKey={indirectRoom?.key||roomKey}
          hint={indirectRoom?(linkedRoom?.equipmentIds.includes(selectedDeviceId)?'引用 1F 设备，本图无定位':'本图无可靠设备坐标')
            :plan.image?.file==='cables'?'层高、陈设与集水坑分组示意':geometry.cutaway?'层高与陈设示意':'层高示意'}
          stationId={context.stationId} screenId={scene.screenId} selectedId={selectedDeviceId} models={visibleModels}
          fit={context.fit} onReset={showFloor} onSelectFloor={overviewGroup?onOverviewFloor:selectLocation}
          onDevice={(id,room)=>{
            if(id===selectedDeviceId){onClearDevice?.();openRoom(room?.key||floor.key,'',false,[room||floor]);return;}
            if(room&&activeRoom!==room)openRoom(room.key,'',true,[room]);
            selectDevice(id);
          }}
          onRoom={(room,id)=>{
            if(activeRoom===room&&!selectedDeviceId){showFloor();return;}
            openRoom(room.key,'',!!id,[room]);
            if(id)selectDevice(id);
          }}
          onInvalid={()=>{
            setMap(null);setMessage('无法核对当前楼层的读取权限或版本，请刷新。');
            callbacks.current.onPoints?.([]);callbacks.current.onLocationChange?.(null);
          }}
          onFailure={text=>{switchView(!!reliefPlan&&(display.relief??!!overviewGroup));setSpatialError(text);}}/>:relief?
        <div className="aux-location-window aux-cutaway-window" role="group" aria-label={screenName+' 2.5D'} style={{width:frame.width*zoom,height:frame.height*zoom}}>
          <FloorRelief plan={plan} rooms={rooms} active={roomKey} selectedId={selectedDeviceId}
            zoom={zoom} frame={frame} onRoom={chooseZone} navigation={navigation}/>
        </div>:scene&&<div className="aux-location-window" data-cad-outline={cadOutlineOnly||undefined} style={{width:frame.width*zoom,height:frame.height*zoom}}><div className="site-plan aux-location-plan" data-published-location={String(!preview)} role="group" aria-label={screenName} style={{width:scene.width*zoom,height:height*zoom,position:'absolute',left:-frame.x*zoom,top:-frame.y*zoom}}>
        {art&&<img src={art.src} alt={art.label+'平面示意图'}/>}
        {(!art||background.elements.length>0)&&<SceneSvg scene={background} readings={readings} zoom={zoom} hideNavigation cadOutlineOnly={cadOutlineOnly}/>}
        {roomBounds&&<div className="aux-room-focus-outline" aria-hidden="true"
          style={{left:roomBounds[0]*zoom,top:roomBounds[1]*zoom,width:(roomBounds[2]-roomBounds[0])*zoom,height:(roomBounds[3]-roomBounds[1])*zoom}}/>}
        {layout?.typeGroups.map(({key,room,x,y,width})=><div key={key} className="aux-room-map-cluster" style={{left:x*zoom,top:y*zoom,width}}>
          {room.types.map(type=>{
            const alarms=type.members.filter(({device})=>locationAlarm(device)).length;
            const label=`${room.name} · ${type.label} ${type.members.length} 台${alarms?`，其中 ${alarms} 台告警`:''}`;
            const selected=activeRoom?.key===room.key&&roomFilter.cluster?.key===key&&roomFilter.type===type.key;
            return <button key={type.key} type="button" title={label} aria-label={label} aria-pressed={selected} data-alarm={alarms>0||undefined}
              onClick={event=>{
                if(selected){leaveRoom();return;}
                if(overviewGroup)groupTrigger.current=event.currentTarget;
                openRoom(room.key,type.key,false,rooms,{key,ids:new Set(type.members.map(({device})=>device.id))});
              }}>
              <img className="icon" src={auxiliaryAsset(type.icon+'.svg')} alt=""/>×{type.members.length}
            </button>;
          })}
        </div>)}
        {layout?.individuals.map(marker=>{
          const device=visibleModels.get(marker.equipmentId),chosen=selectedDeviceId===marker.equipmentId;
          const view={...locationDevicePresentation(device),readings:[]};
          const x=marker.x/scene.width*100,y=marker.y/height*100;
          return <AuxiliaryMapMarker key={marker.key} marker={locationAlarm(device)?{...marker,alarmCount:1}:marker} device={device} view={view} compactIcon showCode={false}
            showTooltip={!navigation.panning} tooltipPassThrough chosen={chosen} x={x} y={y}
            tooltipBoundary={overviewGroup?'[data-aux-overview-root]':undefined}
            onClick={event=>{
              if(chosen){if(overviewGroup)leaveRoom();else onClearDevice?.();return;}
              if(overviewGroup){
                groupTrigger.current=event.currentTarget;
                const room=rooms.find(item=>item.equipmentIds.includes(marker.equipmentId));
                if(room)openRoom(room.key,'',true);
              }
              selectDevice(marker.equipmentId);
            }}/>;
        })}
      </div></div>}{group?.members&&<section ref={groupPanel} className="aux-room-devices" role="dialog" aria-label="房间设备" tabIndex={-1} onKeyDown={event=>{if(event.key==='Escape'){event.stopPropagation();closeGroup();}}}><header><strong>{group.roomName} · {group.memberCount} 台{group.alarmCount>0?` · ${group.alarmCount} 台告警`:''}</strong><button type="button" aria-label="关闭房间设备" onClick={closeGroup}><img className="icon" src={auxiliaryAsset('close.svg')} alt=""/></button></header>{group.members.map(({device,view})=><button type="button" key={device.id} onClick={()=>{closeGroup();selectDevice(device.id);}}><span>{device.displayName||device.name}</span><small>{view.status}</small></button>)}</section>}</div>
      {scene&&!relief&&unmatchedCount>0&&<section className="aux-unmatched-devices" aria-label="房间待匹配设备"><div><strong>房间待匹配 · {unmatchedCount} 台</strong><span>{unmatched.some(item=>item.alarmCount)?'告警 '+unmatched.reduce((n,item)=>n+item.alarmCount,0)+' 台':'未标入房间 · 可查看清单或调整位置'}</span></div><div className="aux-unmatched-groups">{unmatched.map(marker=>{
        const view=locationDevicePresentation(visibleModels.get(marker.equipmentId)),type=JSON.stringify([view.visualId,view.icon]);
        const shown=overviewGroup?roomKey==='unmatched'&&roomFilter.type===type:activeGroup===marker.key;
        return <button type="button" key={marker.key} aria-label={`查看房间待匹配${marker.label}，${marker.memberCount}台`} aria-expanded={shown}
          onClick={event=>{groupTrigger.current=event.currentTarget;if(overviewGroup){if(shown)leaveRoom();else openRoom('unmatched',type);}else setActiveGroup(marker.key);}}>
          <img className="icon" src={auxiliaryAsset(view.icon+'.svg')} alt=""/>{marker.label}<b>{marker.memberCount}</b></button>;
      })}</div></section>}
    </div>
    {scene&&<div className="map-summary" role="group" aria-label="位置图状态栏">
      <div className="aux-map-footer-counts">{summary&&<>
        {linkedRoom?<span><b>{summary.total}</b>关联设备</span>:<span><b>{summary.placed} / {summary.total}</b>已放置 / {summary.scopeLabel}</span>}
        <span><b>{summary.alarms}</b>告警</span>
        <span><b>{summary.warnings}</b>异常</span>
        <span><b>{summary.unknown}</b>数据未知</span>
      </>}</div>
      <div className="map-legend" role="group" aria-label="设备状态图例">
        <span><span className="dot"/>正常</span>
        <span><span className="dot red"/>告警</span>
        <span><span className="dot amber"/>异常</span>
        <span><span className="dot gray"/>数据未知</span>
      </div>
      {referenceButton&&<div className="aux-map-footer-actions">{referenceButton}</div>}
    </div>}
    {directoryControls&&(activeRoom||overviewGroup&&selectedDeviceId)&&createPortal(<div className="aux-room-directory-controls">
      {relief?<button type="button" className="link-button aux-floor-back" data-clear-overview-location={overviewGroup?'':undefined}
        onClick={showFloor}>本层全部<span aria-hidden="true"> ›</span></button>:
        overviewGroup&&<button type="button" className="link-button" data-clear-overview-location onClick={leaveRoom}>返回总览面板</button>}
      {activeRoom&&<>
      <input type="search" aria-label="搜索房间设备" placeholder={relief?'搜索设备或房间':'搜索设备名称或编号'} value={roomFilter.query} onChange={event=>setFilter({query:event.target.value})}/>
      <div role="group" aria-label="房间设备筛选">
        {roomStatuses.map(([status,label])=><button type="button" key={status} aria-pressed={roomFilter.status===status}
          onClick={()=>setFilter({status})}>{label} {[...roomMembers.values()].filter(({device})=>hasStatus(device,status)).length}</button>)}
        {!relief&&(roomFilter.cluster||activeRoom.types.length>1)&&<select aria-label="筛选房间设备类型"
          value={roomFilter.cluster?'cluster':roomFilter.type} onChange={event=>setFilter({type:event.target.value,cluster:null})}>
          {roomFilter.cluster&&<option value="cluster">所选图标 · {roomMembers.size} 台</option>}
          <option value="">全部类型</option>{activeRoom.types.map(type=><option key={type.key} value={type.key}>{type.label} · {type.members.length} 台</option>)}
        </select>}
      </div></>}
    </div>,directoryControls)}
    {alarmHost&&alerts&&createPortal(<>
      {!!unplaced?.length&&<LocationAlarmGroup title="未定位告警" expanded records={unplaced}
        models={visibleModels} selectedId={selectedDeviceId} onSelect={pickAlarmDevice}/>}
      {!!localAlerts?.length&&<LocationAlarmGroup located title={floorDirectory?'本图告警':'房间告警'} records={localAlerts}
        models={visibleModels} selectedId={selectedDeviceId} onSelect={pickAlarmDevice}/>}
    </>,alarmHost)}
    {unlocatedHost&&createPortal(<UnlocatedEquipment devices={activeRoom?[]:unlocated} models={visibleModels}
      screenId={selected} onOpenPlacement={onOpenPlacement}/>,unlocatedHost)}
  </section>;
}
