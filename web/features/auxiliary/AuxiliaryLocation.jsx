import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createAuxiliaryLocationClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {isPdfOutlineBackground} from '../screens/cad-background.mjs';
import {sceneCanvasHeight} from '../screens/scene-viewport.mjs';
import {chooseLocation,loadLocationCatalog,locationEntry,locationZoom,locationPointIds,scopedLocations,scopedLocationModels} from './location-model.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {auxiliaryAsset} from './native-assets.mjs';
import {locationDevicePresentation,locationMarkers} from './location-presentation.mjs';
import {authorizeOverviewLocation} from './overview-locations.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
import {mapMarkerLayout} from './map-marker-layout.mjs';
import {AuxiliaryMapMarker} from './AuxiliaryMapMarker.jsx';
import {overviewRoomMarkers,locationRoomGroups,roomLocationFrame,locationMarkerPresentation} from './overview-room-markers.mjs';

export function AuxiliaryLocation({projectId,revisionId,devices,models=[],readings,context,overviewGroup,onSelectDevice,onPoints,onSessionExpired,onLocationChange,onLocationSelection,onAvailability,preview=false,canAdjust=false}){
  const [catalog,setCatalog]=useState([]),[selected,setSelected]=useState(''),[scene,setScene]=useState(null),[message,setMessage]=useState('正在读取工程位置图目录…');
  const canvas=useRef(null),[size,setSize]=useState({width:320,height:240}),[fit,setFit]=useState(0);
  const [referenceVisible,setReferenceVisible]=useState(false);
  const [catalogState,setCatalogState]=useState('loading');
  const [activeGroup,setActiveGroup]=useState(''),[roomKey,setRoomKey]=useState(''),[showLabels,setShowLabels]=useState(false);
  const priorSelection=useRef(context?.selectedEquipmentId),groupPanel=useRef(null),roomPicker=useRef(null);
  const callbacks=useRef({});callbacks.current={onPoints,onSessionExpired,onLocationChange,onLocationSelection,onAvailability};
  const scopeKey=JSON.stringify([context?.stationId,context?.equipmentIds||[]]);
  const choices=useMemo(()=>scopedLocations(catalog,context),[catalog,scopeKey]);
  const focus=JSON.stringify([context?.selectedEquipmentId,context?.focus]),previousFocus=useRef('');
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
    const changed=previousFocus.current!==focus;previousFocus.current=focus;
    const followScreenId=changed&&!context?.preferredScreenId?context?.followScreenId:'';
    setSelected(previous=>chooseLocation(catalog,context,changed?(context?.preferredScreenId||followScreenId||''):previous,!!followScreenId));
  },[catalog,catalogState,scopeKey,focus,overviewGroup]);
  function reportLocationSelection(screenId){
    callbacks.current.onLocationSelection?.({projectId,revisionId,stationId:context?.stationId,module:context?.module,focus:context?.focus,screenId});
  }
  useEffect(()=>{
    if(!overviewGroup&&choices.some(choice=>choice.screenId===selected&&!choice.overBudget))reportLocationSelection(selected);
  },[overviewGroup,choices,selected,focus]);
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
      if(!entry||!scopedLocations([entry],context).length)throw new Error('此画面没有当前设备的位置关联。');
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
  const activate=(event,element)=>{
    if(event.type==='pointerdown')return;
    const device=devices.find(item=>item.equipmentId===element.equipmentId);if(device)onSelectDevice(device);
  };
  const visibleModels=useMemo(()=>scopedLocationModels(models,context),[models,scopeKey]);
  const markers=useMemo(()=>scene?locationMarkers(scene,devices).filter(marker=>visibleModels.has(marker.equipmentId)):[],[scene,devices,visibleModels]);
  const roomMarkers=useMemo(()=>scene?overviewRoomMarkers(scene,markers,visibleModels):[],[scene,markers,visibleModels]);
  const rooms=useMemo(()=>locationRoomGroups(roomMarkers),[roomMarkers]);
  const activeRoom=rooms.find(room=>room.key===roomKey);
  const detailedMarkers=useMemo(()=>activeRoom?markers.filter(marker=>activeRoom.equipmentIds.includes(marker.equipmentId)):markers,[activeRoom,markers]);
  const grouped=!!overviewGroup||!activeRoom;
  const {displayed:displayedMarkers,unmatched,unmatchedCount}=useMemo(()=>locationMarkerPresentation(roomMarkers,detailedMarkers,activeRoom,grouped),[roomMarkers,detailedMarkers,activeRoom,grouped]);
  const group=roomMarkers.find(marker=>marker.key===activeGroup);
  const screenName=choices.find(item=>item.screenId===scene?.screenId)?.name??scene?.name;
  const directoryKey=JSON.stringify(rooms.map(({key,name,equipmentIds})=>({key,name,equipmentIds})));
  useEffect(()=>{
    if(!scene||overviewGroup)return;
    callbacks.current.onLocationChange?.({projectId,revisionId,screenId:scene.screenId,screenName,roomGroups:JSON.parse(directoryKey),roomKey});
  },[scene?.screenId,screenName,directoryKey,roomKey,overviewGroup,projectId,revisionId]);
  useEffect(()=>{setReferenceVisible(false);setActiveGroup('');setRoomKey('');setShowLabels(!!scene?.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:source-v3'));},[scene?.screenId]);
  useEffect(()=>{if(activeGroup)groupPanel.current?.focus();},[activeGroup]);
  useEffect(()=>{
    if(!scene||overviewGroup||priorSelection.current===context?.selectedEquipmentId)return;
    const room=rooms.find(room=>room.equipmentIds.includes(context?.selectedEquipmentId));
    if(room){priorSelection.current=context?.selectedEquipmentId;setRoomKey(room.key);setActiveGroup('');}
  },[scene,context?.selectedEquipmentId,directoryKey,overviewGroup]);
  const art=scene?floorArtwork(locationEntry(scene,'')):null;
  const projectReference=scene&&locationEntry(scene,'')?.projectReference===true;
  const height=scene?sceneCanvasHeight(scene,true):560;
  const compact=scene?.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:compact-v1');
  const frame=scene?activeRoom&&!overviewGroup?roomLocationFrame(scene,activeRoom.room,detailedMarkers):compact?roomLocationFrame(scene,null,displayedMarkers):{x:0,y:0,width:scene.width,height}:null;
  const zoom=scene?activeRoom&&!overviewGroup||compact?Math.max(.05,Math.min(2,(size.width-16)/frame.width,(size.height-16)/frame.height)):locationZoom(scene,size,height,0):1;
  const background=scene?{...scene,background:art?'transparent':scene.background,elements:scene.elements.filter(element=>!element.equipmentId&&!art)}:null;
  const onThisMap=scene?.elements.some(element=>element.equipmentId===context?.selectedEquipmentId);
  const pending=(activeRoom&&!overviewGroup?detailedMarkers:markers).filter(marker=>marker.placementStatus==='provisional').length;
  const sourceLayout=!!scene?.cadBackground?.plan.layers.some(layer=>layer.name==='pdf:source-v3');
  const cadOutlineOnly=isPdfOutlineBackground(scene?.cadBackground);
  const reference=cadOutlineOnly?scene.resources.find(resource=>['image/jpeg','image/png'].includes(resource.mediaType)):null;
  function closeGroup(){setActiveGroup('');roomPicker.current?.focus();}
  function openRoom(key){setRoomKey(key);setActiveGroup('');}
  const selectDevice=id=>{const device=devices.find(item=>item.equipmentId===id);if(device)onSelectDevice(device);};
  const iconOffsets=useMemo(()=>scene?mapMarkerLayout(displayedMarkers,zoom,scene.width,height):new Map(),[displayedMarkers,zoom,scene?.width,height]);
  return <section className="aux-location" data-location-state={scene?'ready':catalogState==='loaded'&&!choices.length?'empty':catalogState} aria-label={preview?'草稿设备位置视图':projectReference?'已发布工程参考图':'已发布设备位置视图'}>
    {!overviewGroup&&<header className="panel-head">
      {choices.length<=3?<div className="floor-tabs" role="tablist" aria-label={preview?"草稿设备位置图":"已发布设备位置图"}>{choices.map(item=><button type="button" role="tab" key={item.screenId} aria-selected={selected===item.screenId} className={selected===item.screenId?'active':''} disabled={item.overBudget} title={item.name} onClick={()=>selectLocation(item.screenId)}>{floorArtwork(item)?.label||item.name}</button>)}</div>
      :<label className="aux-location-picker">位置图<select aria-label={preview?"草稿设备位置图":"已发布设备位置图"} value={selected} onChange={event=>selectLocation(event.target.value)}>{choices.map(item=><option key={item.screenId} value={item.screenId} disabled={item.overBudget}>{item.name}</option>)}</select></label>}
      <div className="map-controls">{art&&<span className="badge blue">{art.badge}</span>}{scene&&<button type="button" className="button" onClick={()=>setFit(value=>value+1)}><img className="icon" src={auxiliaryAsset('expand.svg')} alt=""/>适应画面</button>}</div>
    </header>}
    <div className="map-body aux-location-body">
      {!overviewGroup&&scene&&rooms.length>0&&<div className="aux-room-toolbar">
        {activeRoom&&<button type="button" className="button" onClick={()=>openRoom('')}>返回整层</button>}
        <label>房间<select ref={roomPicker} aria-label="位置图房间" value={activeRoom?.key||''} onChange={event=>openRoom(event.target.value)}><option value="">整层概览</option>{rooms.map((room,index)=><option key={room.key} value={room.key}>{room.name}{rooms.filter(r=>r.name===room.name).length>1?`（${index+1}）`:''} · {room.equipmentIds.length} 台</option>)}</select></label>
        <span>{activeRoom?`${detailedMarkers.length} 台设备`:`${displayedMarkers.length} 个图内分组 · ${markers.length} 台设备`}</span>
        <label className="aux-label-toggle"><input type="checkbox" checked={showLabels} onChange={event=>setShowLabels(event.target.checked)}/>显示编号</label>
      </div>}

      {(!overviewGroup||!scene||projectReference||pending>0||reference)&&<div className="plan-top-note" role="status"><span>{scene?pending?`${pending} 台设备为临时位置 · 在“调整位置”中拖动后保存`:projectReference?'工程参考图 · 设备位置尚未匹配':'点击编号或清单查看设备摘要':message}</span>{canAdjust&&scene&&<button type="button" className="link-button" data-action="placement">调整位置</button>}{reference?<button type="button" className="link-button" aria-pressed={referenceVisible} onClick={()=>setReferenceVisible(value=>!value)}>{referenceVisible?'返回轮廓平面':'原图对照'}</button>:<span>{scene&&!projectReference&&(onThisMap||!context?.selectedEquipmentId)?art?'示意布局':preview?'草稿位置图':'已发布位置图':scene&&context?.selectedEquipmentId?'所选设备未在本图定位':''}</span>}</div>}
      <div ref={canvas} className="aux-location-canvas">{!overviewGroup&&catalogState==='loaded'&&!choices.length&&<div className="aux-location-empty"><strong>当前设备尚未配置位置图</strong><p>可先通过设备列表查看全部信号和量测。</p><button type="button" className="button" data-mode="cards">查看设备列表</button></div>}{scene&&referenceVisible&&reference?<img className="aux-plan-reference" src={`data:${reference.mediaType};base64,${reference.dataBase64}`} alt={screenName+'原图对照'}/>:scene&&<div className="aux-location-window" data-cad-outline={cadOutlineOnly||undefined} style={{width:frame.width*zoom,height:frame.height*zoom}}><div className="site-plan aux-location-plan" data-published-location={String(!preview)} data-compact-markers={!showLabels?'true':undefined} role="group" aria-label={screenName} style={{width:scene.width*zoom,height:height*zoom,position:'absolute',left:-frame.x*zoom,top:-frame.y*zoom}}>
        {art&&<img src={art.src} alt={art.label+'平面示意图'}/>}
        {(!art||background.elements.length>0)&&<SceneSvg scene={background} readings={readings} zoom={zoom} hideNavigation cadOutlineOnly={cadOutlineOnly} isElementInteractive={element=>devices.some(device=>device.equipmentId===element.equipmentId)} onElementPointer={activate} onElementActivate={activate}/>}
        {displayedMarkers.map(marker=>{
          const device=visibleModels.get(marker.equipmentId),chosen=marker.key===activeGroup||marker.members?.some(member=>member.device.id===context?.selectedEquipmentId)||context?.selectedEquipmentId===marker.equipmentId,presentation=locationDevicePresentation(device),view={...presentation,readings:[]},x=marker.x/scene.width*100,y=marker.y/height*100;
          const nearAbove=view.readings.length&&markers.some(other=>other.key!==marker.key&&marker.y>other.y&&marker.y-other.y<scene.height*.12&&Math.abs(marker.x-other.x)<scene.width*.18);
          const nearRight=view.readings.length&&markers.some(other=>other.key!==marker.key&&other.x>marker.x&&other.x-marker.x<scene.width*.2&&Math.abs(other.y-marker.y)<scene.height*.05);
          const side=y<12?'bottom':y>88||nearRight?'top':x>85||nearAbove?'left':'right';
          return <AuxiliaryMapMarker key={marker.key} marker={marker} device={device} view={view} compactIcon chosen={chosen} x={x} y={y} side={side} offset={iconOffsets.get(marker.key)} tooltipBoundary={overviewGroup?'[data-aux-overview-root]':undefined} onClick={()=>{if(marker.members&&marker.memberCount>1){if(overviewGroup)setActiveGroup(marker.key);else{setRoomKey(marker.roomKey||marker.room?.key||'unmatched');setActiveGroup(marker.key);}}else selectDevice(marker.equipmentId);}}/>;
        })}
      </div></div>}{group?.members&&<section ref={groupPanel} className="aux-room-devices" role="dialog" aria-label="房间设备" tabIndex={-1} onKeyDown={event=>{if(event.key==='Escape'){event.stopPropagation();closeGroup();}}}><header><strong>{group.roomName} · {group.memberCount} 台{group.alarmCount>0?` · ${group.alarmCount} 台告警`:''}</strong><button type="button" aria-label="关闭房间设备" onClick={closeGroup}><img className="icon" src={auxiliaryAsset('close.svg')} alt=""/></button></header>{group.members.map(({device,view})=><button type="button" key={device.id} onClick={()=>{setActiveGroup('');selectDevice(device.id);}}><span>{device.displayName||device.name}</span><small>{view.status}</small></button>)}</section>}</div>
      {scene&&unmatchedCount>0&&<section className="aux-unmatched-devices" aria-label="房间待匹配设备"><div><strong>房间待匹配 · {unmatchedCount} 台</strong><span>未标入房间 · 可查看清单或调整位置</span></div><div className="aux-unmatched-groups">{unmatched.map(marker=>{const view=locationDevicePresentation(visibleModels.get(marker.equipmentId));return <button type="button" key={marker.key} aria-label={`查看房间待匹配${marker.label}，${marker.memberCount}台`} aria-expanded={activeGroup===marker.key} onClick={()=>setActiveGroup(marker.key)}><img className="icon" src={auxiliaryAsset(view.icon+'.svg')} alt=""/>{marker.label}<b>{marker.memberCount}</b></button>;})}</div></section>}
      {scene&&<div className="aux-room-summary">{sourceLayout?`${markers.length} 台设备 · 点击图标查看设备详情`:grouped?`按房间与类型显示 ${displayedMarkers.length} 个图标 · 图纸关联 ${markers.length} 台设备${unmatchedCount?` · ${unmatchedCount} 台房间待匹配`:''} · 点击展开`:`${activeRoom.name}${activeRoom.key==='unmatched'?' · 设备清单见下方，尚未标入房间':' · 点击设备查看右侧详情'}`}</div>}
      {!overviewGroup&&scene&&<div className="map-legend"><span><span className="dot"/>正常</span><span><span className="dot red"/>告警</span><span><span className="dot amber"/>异常</span><span><span className="dot gray"/>数据未知</span></div>}
    </div>
  </section>;
}
