import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ArrowsOutSimple,Minus,Plus,Stack,Tag} from '@phosphor-icons/react';
import {createAuxiliaryLocationClient} from '../../screens/client.mjs';
import {floorRelief} from '../floor-relief.mjs';
import {locationAlarm} from '../module-location-rooms.mjs';
import {locationDevicePresentation} from '../location-presentation.mjs';
import {buildFloorGeometry} from './floor-geometry.mjs';
import {authorizeFloorStack,floorStackEntries} from './floor-stack.mjs';

function placeLabels(host,points){
  if(!host)return;
  const occupied=[];
  for(const [id,{x,y}] of points){
    if(id.startsWith('device:'))occupied.push({x:x-7,y:y-7,right:x+7,bottom:y+7});
  }
  const w=host.clientWidth,h=host.clientHeight;
  for(const label of host.children){
    const point=points.get(label.dataset.anchor);
    label.hidden=!point;
    if(!point)continue;
    const width=label.offsetWidth,height=label.offsetHeight;
    const x=Math.max(4,Math.min(w-width-4,point.x-width/2));
    const device=label.hasAttribute('data-device-label');
    const offsets=device?[-height/2-12,height/2+12]:[0,-height/2-12,height/2+12];
    const candidates=offsets.map(offset=>Math.max(4,Math.min(h-height-4,point.y-height/2+offset)));
    const y=candidates.find(y=>!occupied.some(box=>box.x<x+width+3&&box.right+3>x&&box.y<y+height+3&&box.bottom+3>y))
      ??(device?candidates[0]:undefined);
    if(y===undefined){label.hidden=true;continue;}
    label.style.transform='translate('+Math.round(x)+'px,'+Math.round(y)+'px)';
    occupied.push({x,y,right:x+width,bottom:y+height});
  }
}

function FloorTools({ready,viewer,showNames,setShowNames,stacked}){
  const tools=[[Minus,'缩小',()=>viewer.current.zoom(.8)],[Plus,'放大',()=>viewer.current.zoom(1.25)],
    [ArrowsOutSimple,'恢复楼层全景',()=>viewer.current.reset()]];
  return <div className="floor3d-tools">
    {!stacked&&<button className="button" type="button" title="显示房间名称" aria-label="显示房间名称"
      aria-pressed={showNames} onClick={()=>setShowNames(!showNames)}><Tag size={17}/></button>}
    {tools.map(([Icon,name,action])=><button className="button" type="button" key={name}
      title={name} aria-label={name} disabled={!ready} onClick={action}><Icon size={17}/></button>)}
  </div>;
}

export function SpatialFloor({geometry,screenId,projectId,revisionId,stationId,stackEntries,areas,rooms,roomKey,markers,models,
  selectedId,fit,hint,onRoom,onDevice,onSelectFloor,onReset,onFailure,onInvalid,onSessionExpired}){
  const host=useRef(null),labels=useRef(null),viewer=useRef(null),callbacks=useRef(null);
  const [ready,setReady]=useState(false),[showNames,setShowNames]=useState(true);
  const [split,setSplit]=useState(false),[distance,setDistance]=useState(12),[stack,setStack]=useState(null);
  const [notice,setNotice]=useState('');
  const [hover,setHover]=useState('');
  const stackKey=JSON.stringify(stackEntries);
  const layers=useMemo(()=>split&&stack?.key===stackKey?stack.layers:[{geometry,screenId}],
    [split,stack,stackKey,geometry,screenId]);
  const stacked=layers.length>1;
  useEffect(()=>{
    if(!split)return;
    const abort=new AbortController();
    const client=createAuxiliaryLocationClient({projectId,revisionId});
    const entries=JSON.parse(stackKey);
    setStack(null);setNotice('');
    const timeout=setTimeout(()=>{
      abort.abort();setNotice('楼层读取超时，保留当前楼层。');setSplit(false);
    },20000);
    authorizeFloorStack(entries,client,revisionId,stationId,abort.signal,screenId).then(list=>{
      if(abort.signal.aborted)return;
      // Only wall and room geometry leaves the fresh authorization pass.
      // The current location remains the only realtime point subscription.
      const verified=floorStackEntries({scene:list.find(item=>item.screenId===screenId)?.scene,
        entries:list.map(entry=>({...entry,stationId})),areas,stationId});
      if(JSON.stringify(verified)!==stackKey)throw Error('楼层归属已变化，请刷新。');
      const layers=list.map(({scene,screenId,label})=>({screenId,label,geometry:buildFloorGeometry(scene,floorRelief(scene))}));
      if(layers.some(layer=>!layer.geometry))throw Error('楼层轮廓已变化。');
      setStack({key:stackKey,layers});
    }).catch(error=>{
      if(abort.signal.aborted)return;
      setSplit(false);setStack(null);setNotice('无法核对全部楼层的读取权限或版本，已取消分离。');
      if(error.invalidCurrent||error.status===401)callbacks.current.onInvalid();
      if(error.status===401)callbacks.current.onSessionExpired?.();
    }).finally(()=>clearTimeout(timeout));
    return ()=>{clearTimeout(timeout);abort.abort();};
  },[split,stackKey,screenId,projectId,revisionId,stationId]);

  useEffect(()=>{
    setStack(null);setSplit(false);
  },[roomKey,selectedId]);

  const roomMap=useMemo(()=>new Map(rooms.map(room=>[room.key,room])),[rooms]);
  const devices=useMemo(()=>markers.map(marker=>{
    const device=models.get(marker.equipmentId);
    return {...marker,tone:locationAlarm(device)?'alarm':device.status,provisional:marker.placementStatus==='provisional'};
  }),[markers,models]);
  const selected=devices.find(item=>item.equipmentId===selectedId);
  const active=devices.find(item=>item.equipmentId===hover)||selected;
  const device=active&&models.get(active.equipmentId);
  const ordered=geometry.zones.map(zone=>roomMap.get(zone.key)).filter(room=>room&&!room.void)
    .sort((a,b)=>Number(b.key===roomKey)-Number(a.key===roomKey)||b.alarms-a.alarms||b.members.length-a.members.length);
  function choose(hit){
    if(hit?.type==='floor'){
      setSplit(false);setStack(null);
      if(hit.key!==screenId)onSelectFloor(hit.key);
    }else if(hit?.type==='device')onDevice(hit.key);
    else if(hit?.type==='room'&&roomMap.has(hit.key))onRoom(roomMap.get(hit.key));
    else if(!stacked)onReset();
  }
  callbacks.current={choose,onFailure,onInvalid,onSessionExpired};
  useEffect(()=>{
    const abort=new AbortController(),{signal}=abort;
    const fail=()=>{
      if(signal.aborted)return;
      abort.abort();
      callbacks.current.onFailure('三维楼层不可用，已切回原视图。请检查 WebGL 2 支持。');
    };
    import('./floor-renderer.mjs').then(({mountFloorViewport})=>{
      if(signal.aborted)return;
      viewer.current=mountFloorViewport(host.current,{signal,onFail:fail,onHover:setHover,
        onProject:points=>placeLabels(labels.current,points),onSelect:hit=>callbacks.current.choose(hit)});
      setReady(true);
    }).catch(fail);
    return ()=>{abort.abort();viewer.current=null;};
  },[]);
  useEffect(()=>{
    if(!ready)return;
    try{viewer.current.build(layers,screenId);setHover('');}
    catch{callbacks.current.onFailure('楼层几何无法绘制，已返回原视图。');}
  },[ready,layers,screenId]);
  useEffect(()=>{
    if(ready&&stacked)viewer.current.separate(distance);
  },[ready,stacked,distance]);
  useEffect(()=>{
    if(ready)viewer.current.update(devices,selectedId,roomMap,roomKey);
  },[ready,layers,devices,selectedId,roomMap,roomKey]);
  useEffect(()=>{
    if(ready)viewer.current.redraw();
  },[ready,showNames,hover]);
  useEffect(()=>{
    if(ready&&!stacked)viewer.current.focus(roomKey,selectedId);
  },[ready,roomKey,selectedId,stacked]);
  useEffect(()=>{if(fit)viewer.current?.reset();},[fit]);
  function toggleSplit(){
    setNotice('');setStack(null);setSplit(!split);
  }
  return <div className="aux-floor3d" data-separated={stacked} aria-label="三维楼层">
    <div className="floor3d-controls">
      {stackEntries.length>1&&<button type="button" className="button" disabled={!ready} aria-pressed={split}
        onClick={toggleSplit}><Stack size={17}/>{stacked?'返回单层':split?'取消读取':'楼层分离'}</button>}
      {stacked&&<label>层间距<input aria-label="楼层间距" type="range" min="7" max="22" value={distance}
        onChange={event=>setDistance(Number(event.target.value))}/></label>}
      <span className="muted">{stacked?'结构示意 · 点击楼层进入':hint}</span>
      <FloorTools {...{ready,viewer,showNames,setShowNames,stacked}}/>
    </div>
    <div className="floor3d-stage">
      <div ref={host} className="floor3d-canvas"/>
      <div ref={labels} className="floor3d-labels">
        {stacked?layers.map(layer=><button type="button" className="floor3d-level" key={layer.screenId}
          data-anchor={'floor:'+layer.screenId} aria-pressed={screenId===layer.screenId}
          onClick={()=>choose({type:'floor',key:layer.screenId})}>{layer.label}</button>):<>
          {device&&<span data-device-label="" data-anchor={'device:'+device.id} data-tone={active.tone}>
            <strong>{device.name}</strong>
            <span>{active.provisional?'位置待复核 · ':''}{device.card.sample.unknown?device.statusLabel:locationDevicePresentation(device,{fieldLimit:2}).summary}
              {locationAlarm(device)?' · 告警':''}</span>
          </span>}
          {showNames&&ordered.map(room=><button type="button" className="floor3d-room" key={room.key}
            data-anchor={'room:'+room.key} aria-pressed={roomKey===room.key} data-alarm={room.alarms>0||undefined}
            title={room.name+' · '+room.equipmentIds.length+' 台设备'} onClick={()=>onRoom(room)}>
            {room.name}{room.alarms>0&&<b>{room.alarms}</b>}
          </button>)}
        </>}
      </div>
      {(!ready||split&&!stacked||notice)&&<span className="floor3d-notice" role="status">
        {notice||(!ready?'正在生成三维楼层…':'正在核对楼层图纸…')}
      </span>}
    </div>
  </div>;
}
