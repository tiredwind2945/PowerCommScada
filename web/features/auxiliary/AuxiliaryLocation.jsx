import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createScreenClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {sceneCanvasHeight} from '../screens/scene-viewport.mjs';
import {chooseLocation,loadLocationCatalog,locationEntry,locationZoom,locationPointIds,scopedLocations} from './location-model.mjs';
import {floorArtwork} from './floor-artwork.mjs';
import {prototypeAsset} from './native-assets.mjs';
import {locationDevicePresentation,locationMarkers} from '../../prototypes/aux-control-review/location-presentation.mjs';
import {authorizeOverviewLocation} from './overview-locations.mjs';

export function AuxiliaryLocation({projectId,revisionId,devices,models=[],readings,context,overviewGroup,onSelectDevice,onPoints,onSessionExpired,onLocationChange}){
  const [catalog,setCatalog]=useState([]),[selected,setSelected]=useState(''),[scene,setScene]=useState(null),[message,setMessage]=useState('正在读取工程位置图目录…');
  const canvas=useRef(null),[size,setSize]=useState({width:320,height:240}),[fit,setFit]=useState(0);
  const callbacks=useRef({});callbacks.current={onPoints,onSessionExpired,onLocationChange};
  const scopeKey=JSON.stringify([context?.stationId,context?.equipmentIds||[]]);
  const choices=useMemo(()=>scopedLocations(catalog,context),[catalog,scopeKey]);
  const focus=JSON.stringify([context?.selectedEquipmentId,context?.focus]),previousFocus=useRef('');
  useEffect(()=>{
    let stopped=false;const controller=new AbortController();setCatalog([]);setSelected('');setScene(null);callbacks.current.onPoints?.([]);setMessage('正在读取工程位置图目录…');
    if(overviewGroup){
      void authorizeOverviewLocation(overviewGroup,createScreenClient({projectId}),revisionId,controller.signal).then(()=>{
        if(!stopped){setScene(overviewGroup.scene);callbacks.current.onPoints?.(overviewGroup.pointIds);}
      }).catch(error=>{if(!stopped){setScene(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
      return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
    }
    void loadLocationCatalog(createScreenClient({projectId}),revisionId,controller.signal).then(entries=>{
      if(stopped)return;setCatalog(entries);setMessage(entries.length?'当前筛选没有可用的设备位置图。':'尚未配置工程位置图，可在工程配置中生成或导入平面图并定位设备。');
    }).catch(error=>{if(!stopped){controller.abort();setCatalog([]);setScene(null);callbacks.current.onPoints?.([]);setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
  },[projectId,revisionId,context?.reload,overviewGroup]);
  useEffect(()=>{
    if(overviewGroup)return;
    const changed=previousFocus.current!==focus;previousFocus.current=focus;
    setSelected(previous=>chooseLocation(catalog,context,changed?(context?.preferredScreenId||''):previous));
  },[catalog,scopeKey,focus,overviewGroup]);
  useEffect(()=>{
    if(overviewGroup)return;
    setScene(null);callbacks.current.onPoints?.([]);callbacks.current.onLocationChange?.(null);if(!selected){if(catalog.length)setMessage('当前筛选没有可用的设备位置图。');return;}
    let stopped=false;const controller=new AbortController();setMessage('正在读取已发布平面图…');
    void createScreenClient({projectId}).get(selected,true,controller.signal).then(body=>{
      if(stopped)return;
      if(body.revisionId!==revisionId)throw new Error('位置图版本已变化，请重新读取工程。');
      const entry=locationEntry(body.scene,body.rowVersion);
      if(!entry||!scopedLocations([entry],context).length)throw new Error('此画面没有当前设备的位置关联。');
      if(entry.overBudget)throw new Error('此位置图超过32个实时点，请拆分位置图。');
      setScene(body.scene);callbacks.current.onLocationChange?.({projectId,revisionId,screenId:body.scene.screenId,screenName:body.scene.name});setMessage('已打开对应设备平面图，点击设备查看详情。');
      callbacks.current.onPoints?.(locationPointIds(body.scene,devices));
    }).catch(error=>{if(!stopped){setMessage(error.message);callbacks.current.onPoints?.([]);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onLocationChange?.(null);};
  },[projectId,revisionId,selected,context?.reload,overviewGroup]);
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
  const visibleModels=useMemo(()=>new Map(models.filter(model=>model.card.type.id!=='generic').map(model=>[model.id,model])),[models]);
  const markers=useMemo(()=>scene?locationMarkers(scene,devices).filter(marker=>visibleModels.has(marker.equipmentId)):[],[scene,devices,visibleModels]);
  const overlayIds=new Set(markers.map(marker=>marker.equipmentId));
  const art=scene?floorArtwork(locationEntry(scene,'')):null;
  const height=scene?sceneCanvasHeight(scene,true):560;
  const zoom=scene?locationZoom(scene,size,height,0):1;
  const background=scene?{...scene,background:art?'transparent':scene.background,elements:scene.elements.filter(element=>!overlayIds.has(element.equipmentId)&&(!art||element.equipmentId))}:null;
  const onThisMap=scene?.elements.some(element=>element.equipmentId===context?.selectedEquipmentId);
  const selectDevice=id=>{const device=devices.find(item=>item.equipmentId===id);if(device)onSelectDevice(device);};
  return <section className="aux-location" aria-label="已发布设备位置视图">
    {!overviewGroup&&<header className="panel-head">
      {choices.length<=3?<div className="floor-tabs" role="tablist" aria-label="已发布设备位置图">{choices.map(item=><button type="button" role="tab" key={item.screenId} aria-selected={selected===item.screenId} className={selected===item.screenId?'active':''} disabled={item.overBudget} title={item.name} onClick={()=>setSelected(item.screenId)}>{floorArtwork(item)?.label||item.name}</button>)}</div>
      :<label className="aux-location-picker">位置图<select aria-label="已发布设备位置图" value={selected} onChange={event=>setSelected(event.target.value)}>{choices.map(item=><option key={item.screenId} value={item.screenId} disabled={item.overBudget}>{item.name}</option>)}</select></label>}
      <div className="map-controls">{art&&<span className="badge blue">{art.badge}</span>}<button type="button" className="button" onClick={()=>setFit(value=>value+1)}><img className="icon" src={prototypeAsset('expand.svg')} alt=""/>适应画面</button></div>
    </header>}
    <div className="map-body aux-location-body">
      {(!overviewGroup||!scene)&&<div className="plan-top-note" role="status"><span>{scene?'点击编号或清单查看设备摘要':message}</span><span>{scene&&(onThisMap||!context?.selectedEquipmentId)?art?'示意布局':'已发布位置图':scene?'所选设备未在本图定位':''}</span></div>}
      <div ref={canvas} className="aux-location-canvas">{scene&&<div className="site-plan aux-location-plan" data-published-location="true" role="group" aria-label={scene.name} style={{width:scene.width*zoom,height:height*zoom}}>
        {art&&<img src={art.src} alt={art.label+'平面示意图'}/>}
        {(!art||background.elements.length>0)&&<SceneSvg scene={background} readings={readings} zoom={zoom} hideNavigation isElementInteractive={element=>devices.some(device=>device.equipmentId===element.equipmentId)} onElementPointer={activate} onElementActivate={activate}/>}
        {markers.map(marker=>{
          const device=visibleModels.get(marker.equipmentId),presentation=locationDevicePresentation(device),view=overviewGroup?{...presentation,readings:[]}:presentation,x=marker.x/scene.width*100,y=marker.y/height*100,chosen=context?.selectedEquipmentId===marker.equipmentId;
          const nearAbove=view.readings.length&&markers.some(other=>other.key!==marker.key&&marker.y>other.y&&marker.y-other.y<scene.height*.12&&Math.abs(marker.x-other.x)<scene.width*.18);
          const nearRight=view.readings.length&&markers.some(other=>other.key!==marker.key&&other.x>marker.x&&other.x-marker.x<scene.width*.2&&Math.abs(other.y-marker.y)<scene.height*.05);
          const side=y<12?'bottom':y>88||nearRight?'top':x>85||nearAbove?'left':'right';
          return <button type="button" key={marker.key} className={`plan-marker ${view.tone} ${chosen?'selected':''} ${y>85?'label-above':''} ${x>80?'label-left':''} ${view.readings.length?'has-telemetry':''}`} style={{left:x+'%',top:y+'%'}} aria-label={device.name+'，'+view.status} aria-pressed={chosen} data-label={device.name} data-telemetry-side={side} title={[device.name,device.code,view.status,...view.fields.map(field=>field.label+'：'+field.value)].join('\n')} onClick={()=>selectDevice(marker.equipmentId)}>
            <img className="icon" src={prototypeAsset(view.icon+'.svg')} alt=""/>
            {view.readings.length?<span className="marker-telemetry"><span className="marker-telemetry-head"><span className="marker-code">{view.code}</span>{chosen&&<span className="marker-name">{device.name}</span>}</span><span className="marker-values">{view.readings.map(reading=><span className="marker-reading" key={reading.label} aria-label={reading.label}><strong>{reading.value}</strong><small>{reading.unit}</small></span>)}</span>{view.tone==='offline'&&<span className="marker-quality">数据未知 · 待同步</span>}</span>:<><span className="marker-code">{view.code}</span>{chosen&&<span className="marker-name">{device.name}</span>}</>}
          </button>;
        })}
      </div>}</div>
      {!overviewGroup&&<div className="map-legend"><span><span className="dot"/>正常</span><span><span className="dot red"/>告警</span><span><span className="dot amber"/>异常</span><span><span className="dot gray"/>数据未知</span></div>}
    </div>
  </section>;
}
