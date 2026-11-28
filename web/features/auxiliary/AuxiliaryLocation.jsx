import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {CornersIn,CornersOut} from '@phosphor-icons/react';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {isPdfOutlineBackground} from '../screens/cad-background.mjs';
import {sceneCanvasHeight} from '../screens/scene-viewport.mjs';
import {chooseLocation,loadLocationCatalog,locationEntry,locationZoom,locationPointIds,moduleDrawingViewport,scopedLocations,scopedLocationModels} from './location-model.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {auxiliaryAsset} from './native-assets.mjs';
import {locationDevicePresentation,locationMarkers} from './location-presentation.mjs';
import {authorizeOverviewLocation} from './overview-locations.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
import {mapMarkerLayout} from './map-marker-layout.mjs';
import {AuxiliaryMapMarker} from './AuxiliaryMapMarker.jsx';
import {UnlocatedEquipment} from './UnlocatedEquipment.jsx';
import {useLocationMapNavigation} from './use-location-map-navigation.mjs';
import {overviewRoomMarkers,locationRoomGroups,roomLocationFrame,locationMarkerPresentation} from './overview-room-markers.mjs';
import {locationAlarm,locationPriority,moduleLocationRooms,moduleLocationSummary,moduleRoomLayout,moduleRoomOutline} from './module-location-rooms.mjs';

const emptyRoomFilter={type:'',alarmsOnly:false,query:'',order:[],entryFocus:null};

function clipIconPoint(point,frame,insetX,insetY){
  const x=Math.min(insetX,frame.width/2),y=Math.min(insetY,frame.height/2);
  return {x:Math.max(frame.x+x,Math.min(frame.x+frame.width-x,point.x)),
    y:Math.max(frame.y+y,Math.min(frame.y+frame.height-y,point.y))};
}

export function AuxiliaryLocation({projectId,revisionId,devices,areas=[],models=[],readings,context,overviewGroup,directoryControls,unlocatedHost,placementAccess,placementDraftId,pendingLocations,onDeviceLocated,mapIconPositions,onIconPositionChange,onSelectDevice,onClearDevice,onPoints,onSessionExpired,onLocationChange,onLocationSelection,onAvailability,preview=false,canAdjust=false}){
  const [loadedCatalog,setCatalog]=useState([]),[selected,setSelected]=useState(''),[storedScene,setScene]=useState(null),[message,setMessage]=useState('正在读取工程位置图目录…');
  const catalog=useMemo(()=>{
    if(!pendingLocations?.size)return loadedCatalog;
    const byScreen=new Map();
    for(const [id,{screenId}] of pendingLocations){
      if(!byScreen.has(screenId))byScreen.set(screenId,[]);
      byScreen.get(screenId).push(id);
    }
    return loadedCatalog.map(entry=>byScreen.has(entry.screenId)
      ?{...entry,equipmentIds:[...new Set([...entry.equipmentIds,...byScreen.get(entry.screenId)])]}:entry);
  },[loadedCatalog,pendingLocations]);
  const scene=useMemo(()=>{
    if(!storedScene||!pendingLocations?.size)return storedScene;
    const existing=new Set(storedScene.elements.map(item=>item.equipmentId));
    const markers=[...pendingLocations].filter(([id,item])=>item.screenId===storedScene.screenId&&!existing.has(id)).map(([,item])=>item.marker);
    return markers.length?{...storedScene,elements:[...storedScene.elements,...markers]}:storedScene;
  },[storedScene,pendingLocations]);
  const canvas=useRef(null),[size,setSize]=useState({width:320,height:240}),[fit,setFit]=useState(0);
  const mapPanel=useRef(null),fullscreenPending=useRef(false),[mapFullscreen,setMapFullscreen]=useState('');
  const FullscreenIcon=mapFullscreen?CornersIn:CornersOut;
  const [referenceVisible,setReferenceVisible]=useState(false);
  const [adjustIcons,setAdjustIcons]=useState(false),[dragPreview,setDragPreview]=useState(null),iconDrag=useRef(null);
  const [catalogState,setCatalogState]=useState('loading');
  const [activeGroup,setActiveGroup]=useState(''),[roomKey,setRoomKey]=useState('');
  const [roomFilter,setRoomFilter]=useState(emptyRoomFilter);
  const priorSelection=useRef(context?.focus),groupPanel=useRef(null),selectedFloorTab=useRef(null);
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
    if(mapFullscreen!=='window')return;
    const host=mapPanel.current.getRootNode().host;
    host?.setAttribute('data-map-window-expanded','true');
    return()=>host?.removeAttribute('data-map-window-expanded');
  },[mapFullscreen]);
  useEffect(()=>{
    let stopped=false;const controller=new AbortController();setCatalogState('loading');setCatalog([]);setSelected('');setScene(null);callbacks.current.onPoints?.([]);setMessage('正在读取工程位置图目录…');
    if(overviewGroup){
      void authorizeOverviewLocation(overviewGroup,createAuxiliaryLocationClient({projectId,revisionId}),revisionId,controller.signal,{published:!preview}).then(()=>{
        if(!stopped){setScene(overviewGroup.scene);callbacks.current.onPoints?.(overviewGroup.pointIds);}
      }).catch(error=>{if(!stopped){setScene(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
      return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
    }
    void loadLocationCatalog(createAuxiliaryLocationClient({projectId,revisionId}),revisionId,controller.signal,{published:!preview}).then(entries=>{
      if(stopped)return;setCatalog(entries);setCatalogState('loaded');setMessage(entries.length?'当前筛选没有可用的设备位置图。':'尚未配置工程位置图，可在工程配置中生成或导入平面图并定位设备。');
    }).catch(error=>{if(!stopped){controller.abort();setCatalogState('error');setCatalog([]);setScene(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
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
      const onCurrent=previous&&context?.selectedEquipmentId&&choices.some(choice=>choice.screenId===previous&&choice.equipmentIds.includes(context.selectedEquipmentId));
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
    reportLocationSelection(screenId);setSelected(screenId);
  }
  useEffect(()=>{
    if(overviewGroup)return;
    setScene(null);callbacks.current.onPoints?.([]);callbacks.current.onLocationChange?.(null);if(!selected){if(catalog.length)setMessage('当前筛选没有可用的设备位置图。');return;}
    let stopped=false;const controller=new AbortController();setMessage(preview?'正在读取草稿平面图…':'正在读取已发布平面图…');
    void createAuxiliaryLocationClient({projectId,revisionId}).get(selected,!preview,controller.signal).then(body=>{
      if(stopped)return;
      if(body.revisionId!==revisionId)throw new Error('位置图版本已变化，请重新读取工程。');
      const entry=locationEntry(body.scene,body.rowVersion);
      const catalogEntry=catalog.find(item=>item.screenId===selected&&item.rowVersion===body.rowVersion);
      if(!entry||!scopedLocations([catalogEntry||entry],context).length)throw new Error('此画面没有当前设备的位置关联。');
      if(entry.overBudget)throw new Error('此位置图超过32个实时点，请拆分位置图。');
      const pointIds=locationPointIds(body.scene,devices);if(pointIds.length>auxiliaryPointBudget)throw new Error('此位置图超过1024个设备点，请缩小筛选范围。');
      setScene(body.scene);setMessage('已打开对应设备平面图，点击设备查看详情。');
      callbacks.current.onPoints?.(pointIds);
    }).catch(error=>{if(!stopped){setMessage(error.message);callbacks.current.onPoints?.([]);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onLocationChange?.(null);};
  },[projectId,revisionId,selected,context?.reload,overviewGroup,preview]);
  useEffect(()=>{
    if(!overviewGroup||!scene)return;
    const entry=overviewGroup.entries.find(entry=>entry.equipmentIds.includes(context?.selectedEquipmentId))||overviewGroup.entries[0];
    callbacks.current.onLocationChange?.({projectId,revisionId,screenId:entry.screenId,screenName:entry.name});
    return()=>callbacks.current.onLocationChange?.(null);
  },[overviewGroup,scene,context?.selectedEquipmentId]);
  useEffect(()=>{
    const element=canvas.current;if(!element)return;
    const resize=()=>{if(element.clientWidth>0&&element.clientHeight>0)setSize(previous=>previous.width===element.clientWidth&&previous.height===element.clientHeight?previous:{width:element.clientWidth,height:element.clientHeight});};
    resize();const observer=new ResizeObserver(resize);observer.observe(element);element.scrollTo({top:0,left:0});return()=>observer.disconnect();
  },[scene,context?.fit,fit]);
  const visibleModels=useMemo(()=>scopedLocationModels(models,context),[models,scopeKey]);
  const unlocated=useMemo(()=>{
    if(catalogState!=='loaded'||!unlocatedHost)return [];
    const located=new Set(catalog.flatMap(entry=>entry.equipmentIds));
    return devices.filter(device=>visibleModels.has(device.equipmentId)&&!located.has(device.equipmentId)&&!pendingLocations?.has(device.equipmentId));
  },[catalog,catalogState,devices,visibleModels,pendingLocations,unlocatedHost]);
  const markers=useMemo(()=>scene?locationMarkers(scene,devices).filter(marker=>visibleModels.has(marker.equipmentId)):[],[scene,devices,visibleModels]);
  const roomMarkers=useMemo(()=>scene?overviewRoomMarkers(scene,markers,visibleModels):[],[scene,markers,visibleModels]);
  const rooms=useMemo(()=>!scene?[]:overviewGroup?locationRoomGroups(roomMarkers):moduleLocationRooms(scene,roomMarkers,devices,areas),[scene,overviewGroup,roomMarkers,devices,areas]);
  const activeRoom=rooms.find(room=>room.key===roomKey);
  const detailedMarkers=useMemo(()=>activeRoom?markers.filter(marker=>activeRoom.equipmentIds.includes(marker.equipmentId)):markers,[activeRoom,markers]);
  const grouped=!!overviewGroup||!activeRoom;
  const {displayed:overviewMarkers,unmatched,unmatchedCount}=useMemo(()=>locationMarkerPresentation(roomMarkers,detailedMarkers,activeRoom,grouped),[roomMarkers,detailedMarkers,activeRoom,grouped]);
  const group=roomMarkers.find(marker=>marker.key===activeGroup);
  const screenName=choices.find(item=>item.screenId===scene?.screenId)?.name??scene?.name;
  const directoryKey=JSON.stringify(rooms.map(({key,name,equipmentIds})=>({key,name,equipmentIds})));
  const roomMembers=new Map(activeRoom?.members?.map(member=>[member.device.id,member]));
  const typeIds=roomFilter.type?new Set(activeRoom?.types?.find(type=>type.key===roomFilter.type)?.members.map(({device})=>device.id)):null;
  const query=roomFilter.query.trim().toLocaleLowerCase();
  const directoryIds=[...new Set([...roomFilter.order,...roomMembers.keys()])].filter(id=>{
    const member=roomMembers.get(id);if(!member||typeIds&&!typeIds.has(id))return false;
    const {device,view}=member;
    return (!roomFilter.alarmsOnly||locationAlarm(device))&&(!query||`${device.name} ${device.displayName||''} ${device.code} ${view.code}`.toLocaleLowerCase().includes(query));
  });
  const listKey=JSON.stringify(directoryIds);
  useEffect(()=>{
    if(!scene||overviewGroup)return;
    callbacks.current.onLocationChange?.({projectId,revisionId,screenId:scene.screenId,screenName,roomGroups:JSON.parse(directoryKey),roomKey,directoryIds:JSON.parse(listKey),roomEntryFocus:roomFilter.entryFocus});
  },[scene?.screenId,screenName,directoryKey,roomKey,listKey,roomFilter.entryFocus,overviewGroup,projectId,revisionId]);
  useEffect(()=>{
    stopIconDrag();setAdjustIcons(false);setReferenceVisible(false);setActiveGroup('');setRoomKey('');setRoomFilter(emptyRoomFilter);
  },[scene?.screenId,revisionId]);
  useEffect(()=>{if(activeGroup)groupPanel.current?.focus();},[activeGroup]);
  useEffect(()=>{
    if(!scene||overviewGroup||priorSelection.current===context?.focus)return;
    const room=rooms.find(room=>room.equipmentIds.includes(context?.selectedEquipmentId));
    if(room){priorSelection.current=context?.focus;if(room.key!==roomKey)openRoom(room.key,'',true);}
  },[scene,focus,directoryKey,overviewGroup]);
  const art=scene?floorArtwork(locationEntry(scene,'')):null;
  const projectReference=scene&&locationEntry(scene,'')?.projectReference===true;
  const summary=scene&&!overviewGroup&&!projectReference?moduleLocationSummary(scene,activeRoom,markers,devices,areas,visibleModels):null;
  const height=scene?sceneCanvasHeight(scene,true):560;
  const fitted=useMemo(()=>{
    if(!scene)return {frame:null,zoom:1};
    if(!overviewGroup)return moduleDrawingViewport(scene,size,height,!!mapFullscreen);
    if(scene.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:compact-v1')){
      const compact=roomLocationFrame(scene,null,roomMarkers.filter(group=>group.roomKey!=='unmatched'));
      return {frame:compact,zoom:Math.max(.05,Math.min(2,(size.width-16)/compact.width,(size.height-16)/compact.height))};
    }
    return {frame:{x:0,y:0,width:scene.width,height},zoom:locationZoom(scene,size,height,0)};
  },[scene,size,height,overviewGroup,roomMarkers,mapFullscreen]);
  const background=scene?{...scene,background:art?'transparent':scene.background,elements:scene.elements.filter(element=>!element.equipmentId&&!art)}:null;
  const onThisMap=scene?.elements.some(element=>element.equipmentId===context?.selectedEquipmentId);
  const pending=(activeRoom&&!overviewGroup?detailedMarkers:markers).filter(marker=>marker.placementStatus==='provisional').length;
  const sourceLayout=!!scene?.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:source-v3');
  const cadOutlineOnly=isPdfOutlineBackground(scene?.cadBackground);
  const reference=cadOutlineOnly?scene.resources.find(resource=>['image/jpeg','image/png'].includes(resource.mediaType)):null;
  const floorIconKey=scene?JSON.stringify([projectId,revisionId,preview,scene.screenId]):'';
  const navigation=useLocationMapNavigation(canvas,fitted,size,{enabled:!!scene&&!overviewGroup&&!referenceVisible,scope:floorIconKey,iconDrag});
  const {frame,zoom}=navigation;
  const savedIconPositions=mapIconPositions?.get(floorIconKey);
  const movingIcon=dragPreview?.floor===floorIconKey?dragPreview:null;
  const iconPositions=movingIcon?new Map(savedIconPositions).set(movingIcon.key,movingIcon.point):savedIconPositions;
  const canMoveIcons=!!onIconPositionChange&&markers.length>0;
  const planNote=!scene?message:scene!==storedScene?'本次新定位已保存到草稿，发布后正式生效。':pending?`${pending} 台设备为临时位置 · 在“调整位置”中拖动后保存`
    :projectReference?'工程参考图 · 设备位置尚未匹配':'';
  const planSource=scene&&!projectReference&&(onThisMap||!context?.selectedEquipmentId)
    ?art?'示意布局':preview?'草稿位置图':'已发布位置图'
    :scene&&context?.selectedEquipmentId?'所选设备未在本图定位':'';
  const referenceButton=reference&&<button type="button" className="link-button aux-location-source" aria-pressed={referenceVisible}
    onClick={()=>{stopIconDrag();setAdjustIcons(false);setReferenceVisible(value=>!value);}}>{referenceVisible?'返回轮廓平面':'原图对照'}</button>;
  const topReferenceButton=summary?null:referenceButton;
  const topSource=reference?'':planSource;
  const showPlanNote=(!overviewGroup||!scene||projectReference||pending>0||topReferenceButton)&&(planNote||topSource||topReferenceButton);
  function closeGroup(){setActiveGroup('');selectedFloorTab.current?.focus({preventScroll:true});}
  function openRoom(key,type='',fromDevice=false){
    const room=rooms.find(item=>item.key===key);
    const order=[...new Set(room?.members?.slice().sort((a,b)=>locationPriority(a.device)-locationPriority(b.device)).map(({device})=>device.id))];
    const entryFocus=key&&!fromDevice?context?.focus??null:null;
    setRoomKey(key);setRoomFilter({...emptyRoomFilter,type,order,entryFocus});setActiveGroup('');
  }
  function leaveRoom(){onClearDevice?.();openRoom('');selectedFloorTab.current?.focus({preventScroll:true});}
  const selectDevice=id=>{const device=devices.find(item=>item.equipmentId===id);if(device)onSelectDevice(device);};
  const selectedDeviceId=activeRoom&&roomFilter.entryFocus===context?.focus?'':context?.selectedEquipmentId;
  const layout=scene&&!overviewGroup?moduleRoomLayout(activeRoom?[activeRoom]:rooms,fitted.frame,fitted.zoom,selectedDeviceId,activeRoom?.key,iconPositions):null;
  const displayedMarkers=layout?.individuals||overviewMarkers;
  const roomOutline=moduleRoomOutline(scene,activeRoom,fitted.frame,fitted.zoom);
  const roomBounds=roomOutline?.box;
  const iconOffsets=useMemo(()=>overviewGroup&&scene?mapMarkerLayout(overviewMarkers,zoom,scene.width,height):new Map(),[overviewGroup,overviewMarkers,zoom,scene?.width,height]);
  const setFilter=patch=>setRoomFilter(previous=>({...previous,...patch}));
  function startIconDrag(event,key,point){
    if(!adjustIcons||!event.isPrimary||event.button!==0||iconDrag.current)return;
    const target=event.currentTarget,plan=target.closest('.aux-location-plan');
    if(!plan)return;
    const rect=plan.getBoundingClientRect(),icon=target.getBoundingClientRect();
    const scaleX=rect.width/scene.width,scaleY=rect.height/height;
    if(!(scaleX>0&&scaleY>0))return;
    target.setPointerCapture(event.pointerId);
    iconDrag.current={target,key,point,frame:fitted.frame,floor:floorIconKey,pointerId:event.pointerId,startX:event.clientX,startY:event.clientY,
      scaleX,scaleY,insetX:icon.width/(2*scaleX),insetY:icon.height/(2*scaleY)};
    event.preventDefault();
  }
  function movedIconPoint(event,drag){
    const dx=event.clientX-drag.startX,dy=event.clientY-drag.startY;
    if(!drag.moved&&Math.hypot(dx,dy)<4)return null;
    drag.moved=true;
    return clipIconPoint({x:drag.point.x+dx/drag.scaleX,y:drag.point.y+dy/drag.scaleY},drag.frame,drag.insetX,drag.insetY);
  }
  function previewIconDrag(event){
    const drag=iconDrag.current;
    if(!drag||drag.pointerId!==event.pointerId)return;
    const point=movedIconPoint(event,drag);
    if(point)setDragPreview({floor:drag.floor,key:drag.key,point});
  }
  function stopIconDrag(event,save=false){
    const drag=iconDrag.current;
    if(!drag||(event&&drag.pointerId!==event.pointerId))return;
    iconDrag.current=null;
    if(save){
      const point=movedIconPoint(event,drag);
      if(point)onIconPositionChange(drag.floor,drag.key,point);
    }
    if(drag.target.hasPointerCapture(drag.pointerId))drag.target.releasePointerCapture(drag.pointerId);
    setDragPreview(null);
  }
  function handleLocationKey(event){
    if(event.key!=='Escape'||event.target.closest('dialog[open]'))return;
    if(mapFullscreen){
      event.stopPropagation();
      if(mapFullscreen==='window')setMapFullscreen('');
    }else if(adjustIcons){event.stopPropagation();stopIconDrag();setAdjustIcons(false);}
    else if(selectedDeviceId&&onClearDevice){event.stopPropagation();onClearDevice();}
    else if(activeRoom&&!activeGroup){event.stopPropagation();leaveRoom();}
  }
  function clearMapBackground(){
    if(adjustIcons){stopIconDrag();setAdjustIcons(false);return;}
    if(activeRoom){leaveRoom();return;}
    onClearDevice?.();
    if(activeGroup)closeGroup();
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
  return <section ref={mapPanel} className="aux-location" data-map-fullscreen={mapFullscreen||undefined}
    onKeyDown={handleLocationKey} data-location-state={scene?'ready':catalogState==='loaded'&&!choices.length?'empty':catalogState} aria-label={preview?'草稿设备位置视图':projectReference?'已发布工程参考图':'已发布设备位置视图'}>
    {!overviewGroup&&<header className="panel-head">
      <div className="floor-tabs" role="tablist" aria-label={preview?"草稿设备位置图":"已发布设备位置图"}>
        {choices.map(item=>{
          const current=selected===item.screenId;
          return <button type="button" role="tab" key={item.screenId} ref={current?selectedFloorTab:null} aria-selected={current}
            className={current?'active':''} disabled={item.overBudget} title={item.name} onClick={()=>selectLocation(item.screenId)}>{floorArtwork(item)?.label||item.name}</button>;
        })}
      </div>
      <div className="map-controls">
        {art&&<span className="badge blue">{art.badge}</span>}
        {activeRoom&&<button type="button" className="button" onClick={leaveRoom}>返回整层</button>}
        {scene&&<button type="button" className="button" onClick={()=>{stopIconDrag();navigation.reset();setFit(value=>value+1);}}><img className="icon" src={auxiliaryAsset('expand.svg')} alt=""/>适应画面</button>}
        {(scene||mapFullscreen)&&<button type="button" className="button" aria-pressed={!!mapFullscreen} onClick={toggleMapFullscreen}>
          <FullscreenIcon className="icon" aria-hidden="true"/>{mapFullscreen?'退出全屏':'全屏'}
        </button>}
      </div>
    </header>}
    <div className="map-body aux-location-body" data-module-location={!overviewGroup||undefined}>
      {showPlanNote&&<div className="plan-top-note" role="status">
        {planNote&&<span>{planNote}</span>}
        {overviewGroup&&canAdjust&&scene&&<button type="button" className="link-button" data-action="placement">调整位置</button>}
        {topReferenceButton||(topSource&&<span className="aux-location-source">{topSource}</span>)}
      </div>}
      <div ref={canvas} className="aux-location-canvas" data-map-zoomed={navigation.zoomed||undefined}
        data-map-panning={navigation.panning||undefined} onPointerMove={previewIconDrag}
        onPointerUpCapture={event=>stopIconDrag(event,true)} onPointerCancel={stopIconDrag} onLostPointerCapture={stopIconDrag}>
        {scene&&(navigation.zoomed||adjustIcons||selectedDeviceId&&onClearDevice||activeRoom||activeGroup)&&<button type="button" tabIndex={-1}
          className="aux-location-background-action" aria-label={adjustIcons?'结束调整图标位置':'清除图上选中'}
          onPointerDown={navigation.startPan} onPointerMove={navigation.movePan} onPointerUp={navigation.finishPan}
          onPointerCancel={navigation.stopPan} onLostPointerCapture={navigation.stopPan}
          onClick={()=>{if(!navigation.consumePanClick())clearMapBackground();}}/>}
        {!overviewGroup&&catalogState==='loaded'&&!choices.length&&<div className="aux-location-empty"><strong>当前设备尚未配置位置图</strong><p>可先通过设备列表查看全部信号和量测。</p><button type="button" className="button" data-mode="cards">查看设备列表</button></div>}{scene&&referenceVisible&&reference?<img className="aux-plan-reference" src={`data:${reference.mediaType};base64,${reference.dataBase64}`} alt={screenName+'原图对照'}/>:scene&&<div className="aux-location-window" data-cad-outline={cadOutlineOnly||undefined} style={{width:frame.width*zoom,height:frame.height*zoom}}><div className="site-plan aux-location-plan" data-adjust-icons={adjustIcons||undefined} data-published-location={String(!preview)} role="group" aria-label={screenName} style={{width:scene.width*zoom,height:height*zoom,position:'absolute',left:-frame.x*zoom,top:-frame.y*zoom}}>
        {art&&<img src={art.src} alt={art.label+'平面示意图'}/>}
        {(!art||background.elements.length>0)&&<SceneSvg scene={background} readings={readings} zoom={zoom} hideNavigation cadOutlineOnly={cadOutlineOnly}/>}
        {roomBounds&&<div className="aux-room-focus-outline" data-estimated={roomOutline.estimated||undefined} aria-hidden="true"
          style={{left:roomBounds[0]*zoom,top:roomBounds[1]*zoom,width:(roomBounds[2]-roomBounds[0])*zoom,height:(roomBounds[3]-roomBounds[1])*zoom}}/>}
        {layout?.typeGroups.map(({room,x,y,width})=><div key={room.key} className="aux-room-map-cluster" style={{left:x*zoom,top:y*zoom,width}}>
          {room.types.map(type=>{
            const alarms=type.members.filter(({device})=>locationAlarm(device)).length;
            const label=`${room.name} · ${type.label} ${type.members.length} 台${alarms?`，其中 ${alarms} 台告警`:''}`;
            const selected=activeRoom?.key===room.key&&roomFilter.type===type.key;
            return <button key={type.key} type="button" title={label} aria-label={label} aria-pressed={selected} data-alarm={alarms>0||undefined}
              onClick={()=>selected?leaveRoom():openRoom(room.key,type.key)}>
              <img className="icon" src={auxiliaryAsset(type.icon+'.svg')} alt=""/>×{type.members.length}
            </button>;
          })}
        </div>)}
        {displayedMarkers.map(marker=>{
          const device=visibleModels.get(marker.equipmentId),chosen=marker.key===activeGroup||marker.members?.some(member=>member.device.id===selectedDeviceId)||selectedDeviceId===marker.equipmentId;
          const view={...locationDevicePresentation(device),readings:[]},moved=iconPositions?.get(marker.key);
          const point=moved?clipIconPoint(moved,fitted.frame,18/fitted.zoom,18/fitted.zoom):marker;
          const x=point.x/scene.width*100,y=point.y/height*100;
          const nearAbove=view.readings.length&&markers.some(other=>other.key!==marker.key&&marker.y>other.y&&marker.y-other.y<scene.height*.12&&Math.abs(marker.x-other.x)<scene.width*.18);
          const nearRight=view.readings.length&&markers.some(other=>other.key!==marker.key&&other.x>marker.x&&other.x-marker.x<scene.width*.2&&Math.abs(other.y-marker.y)<scene.height*.05);
          const side=y<12?'bottom':y>88||nearRight?'top':x>85||nearAbove?'left':'right';
          return <AuxiliaryMapMarker key={marker.key} marker={marker} device={device} view={view} compactIcon showCode={false}
            showTooltip={!adjustIcons&&!navigation.panning} tooltipPassThrough dragging={movingIcon?.key===marker.key} chosen={chosen} x={x} y={y} side={side}
            offset={iconOffsets.get(marker.key)} tooltipBoundary={overviewGroup?'[data-aux-overview-root]':undefined}
            onPointerDown={adjustIcons?event=>startIconDrag(event,marker.key,point):undefined}
            onClick={()=>{
              if(adjustIcons)return;
              if(marker.memberCount>1){
                if(marker.key===activeGroup)closeGroup();
                else if(overviewGroup)setActiveGroup(marker.key);
                else{setRoomKey(marker.roomKey||marker.room?.key||'unmatched');setActiveGroup(marker.key);}
              }else if(chosen&&onClearDevice)onClearDevice();
              else selectDevice(marker.equipmentId);
            }}/>;
        })}
      </div></div>}{group?.members&&<section ref={groupPanel} className="aux-room-devices" role="dialog" aria-label="房间设备" tabIndex={-1} onKeyDown={event=>{if(event.key==='Escape'){event.stopPropagation();closeGroup();}}}><header><strong>{group.roomName} · {group.memberCount} 台{group.alarmCount>0?` · ${group.alarmCount} 台告警`:''}</strong><button type="button" aria-label="关闭房间设备" onClick={closeGroup}><img className="icon" src={auxiliaryAsset('close.svg')} alt=""/></button></header>{group.members.map(({device,view})=><button type="button" key={device.id} onClick={()=>{setActiveGroup('');selectDevice(device.id);}}><span>{device.displayName||device.name}</span><small>{view.status}</small></button>)}</section>}</div>
      {scene&&unmatchedCount>0&&<section className="aux-unmatched-devices" aria-label="房间待匹配设备"><div><strong>房间待匹配 · {unmatchedCount} 台</strong><span>未标入房间 · 可查看清单或调整位置</span></div><div className="aux-unmatched-groups">{unmatched.map(marker=>{const view=locationDevicePresentation(visibleModels.get(marker.equipmentId));return <button type="button" key={marker.key} aria-label={`查看房间待匹配${marker.label}，${marker.memberCount}台`} aria-expanded={activeGroup===marker.key} onClick={()=>setActiveGroup(marker.key)}><img className="icon" src={auxiliaryAsset(view.icon+'.svg')} alt=""/>{marker.label}<b>{marker.memberCount}</b></button>;})}</div></section>}
      {!overviewGroup&&!referenceVisible&&roomOutline?.estimated&&<div className="aux-room-summary">虚线表示设备分布范围</div>}
      {scene&&overviewGroup&&<div className="aux-room-summary">{sourceLayout?`${markers.length} 台设备 · 点击图标查看设备详情`:`按房间与类型显示 ${displayedMarkers.length} 个图标 · 图纸关联 ${markers.length} 台设备${unmatchedCount?` · ${unmatchedCount} 台房间待匹配`:''} · 点击展开`}</div>}
    </div>
    {!overviewGroup&&scene&&<div className="map-summary" role="group" aria-label="位置图状态栏">
      <div className="aux-map-footer-counts">{summary&&<>
        <span><b>{summary.placed} / {summary.total}</b>已放置 / {summary.scopeLabel}</span>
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
      {(canMoveIcons||referenceButton)&&<div className="aux-map-footer-actions">
        {canMoveIcons&&<button type="button" className="link-button" aria-pressed={adjustIcons} disabled={referenceVisible}
          onClick={()=>{stopIconDrag();setAdjustIcons(value=>!value);}}>调整图标位置</button>}
        {referenceButton}
      </div>}
    </div>}
    {directoryControls&&activeRoom&&createPortal(<div className="aux-room-directory-controls">
      <input type="search" aria-label="搜索房间设备" placeholder="搜索设备名称或编号" value={roomFilter.query} onChange={event=>setFilter({query:event.target.value})}/>
      <div role="group" aria-label="房间设备筛选">
        <button type="button" aria-pressed={!roomFilter.alarmsOnly} onClick={()=>setFilter({alarmsOnly:false})}>全部</button>
        <button type="button" aria-pressed={roomFilter.alarmsOnly} onClick={()=>setFilter({alarmsOnly:true})}>告警 {activeRoom.alarms}</button>
        {activeRoom.types.length>1&&<select aria-label="筛选房间设备类型" value={roomFilter.type} onChange={event=>setFilter({type:event.target.value})}>
          <option value="">全部类型</option>{activeRoom.types.map(type=><option key={type.key} value={type.key}>{type.label} · {type.members.length} 台</option>)}
        </select>}
      </div>
    </div>,directoryControls)}
    {unlocatedHost&&createPortal(<UnlocatedEquipment devices={activeRoom?[]:unlocated} models={visibleModels} access={placementAccess}
      projectId={projectId} revisionId={revisionId} screenId={selected} preferredDraftId={placementDraftId}
      onLocated={onDeviceLocated} onSessionExpired={onSessionExpired}/>,unlocatedHost)}
  </section>;
}
