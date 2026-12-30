import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ArrowsOutSimple,Minus,Plus,Stack,Tag} from '@phosphor-icons/react';
import {createAuxiliaryLocationClient} from '../../screens/client.mjs';
import {floorRelief} from '../floor-relief.mjs';
import {FloorLabels} from './FloorLabels.jsx';
import {floorSymbols} from './floor-labels.mjs';
import {buildFloorGeometry} from './floor-geometry.mjs';
import {authorizeFloorStack,floorStackEntries} from './floor-stack.mjs';

function FloorTools({ready,viewer,showNames,setShowNames,stacked,reset}){
  const tools=[[Minus,'缩小',()=>viewer.current.zoom(.8)],[Plus,'放大',()=>viewer.current.zoom(1.25)],
    [ArrowsOutSimple,'恢复楼层全景',reset]];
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
  const [onlyIssues,setOnlyIssues]=useState(false);
  const [expanded,setExpanded]=useState('');
  const pinPick=useRef(null),previousDevice=useRef('');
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
  const zones=useMemo(()=>geometry.zones.map(zone=>roomMap.get(zone.key)).filter(room=>room&&!room.void),[geometry,roomMap]);
  const devices=useMemo(()=>floorSymbols(markers,models,zones),[markers,models,zones]);
  function reset(){
    if(!stacked){pinPick.current=null;setExpanded('');setOnlyIssues(false);onReset();}
    viewer.current?.reset();
  }
  function choose(hit){
    pinPick.current=null;
    if(hit?.type==='floor'){
      setSplit(false);setStack(null);
      if(hit.key!==screenId)onSelectFloor(hit.key);
    }else if(hit?.type==='device'){
      // A pin is already on screen. Its directory and selection updates may
      // arrive separately, but neither should change the current viewpoint.
      pinPick.current={before:selectedId,after:selectedId===hit.key?'':hit.key,room:hit.room};
      onDevice(hit.key,roomMap.get(hit.room));
    }else if(hit?.type==='room'&&roomMap.has(hit.key))onRoom(roomMap.get(hit.key),hit.id);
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
      viewer.current=mountFloorViewport(host.current,{signal,onFail:fail,
        onProject:(points,scale)=>labels.current?.({points,scale,width:host.current.clientWidth,height:host.current.clientHeight}),
        onSelect:hit=>callbacks.current.choose(hit)});
      setReady(true);
    }).catch(fail);
    return ()=>{abort.abort();viewer.current=null;};
  },[]);
  useEffect(()=>{
    if(!ready)return;
    try{viewer.current.build(layers,screenId);}
    catch{callbacks.current.onFailure('楼层几何无法绘制，已返回原视图。');}
  },[ready,layers,screenId]);
  useEffect(()=>{
    if(ready&&stacked)viewer.current.separate(distance);
  },[ready,stacked,distance]);
  useEffect(()=>{
    if(ready)viewer.current.update(devices,roomMap,roomKey,selectedId,onlyIssues);
  },[ready,layers,devices,roomMap,roomKey,selectedId,onlyIssues]);
  useEffect(()=>{
    if(!ready||stacked)return;
    const cleared=previousDevice.current&&!selectedId;
    previousDevice.current=selectedId;
    const pick=pinPick.current;
    if(pick){
      const accepted=(selectedId||'')===pick.after;
      if(accepted&&(!pick.room||pick.room===roomKey))pinPick.current=null;
      if(accepted||selectedId===pick.before)return;
      pinPick.current=null;
    }
    if(cleared)return;
    if(selectedId)setOnlyIssues(false);
    else setExpanded(roomKey);
    viewer.current.focus(roomKey,selectedId);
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
      {!stacked&&<button type="button" className="button" aria-pressed={onlyIssues}
        title="仅显示告警、异常和数据未知的设备" onClick={()=>setOnlyIssues(!onlyIssues)}>只看异常</button>}
      <FloorTools {...{ready,viewer,showNames,setShowNames,stacked,reset}}/>
    </div>
    <div className="floor3d-stage">
      <div ref={host} className="floor3d-canvas"/>
      <FloorLabels ref={labels} rooms={zones} symbols={devices} selected={selectedId} focused={roomKey} expanded={expanded}
        levels={stacked?layers:null} {...{screenId,showNames,onlyIssues,choose}}/>
      {onlyIssues&&!split&&ready&&!notice&&!zones.some(room=>room.alarms)&&!devices.some(item=>item.priority<3)&&<span className="floor3d-notice" role="status">图上暂无异常设备</span>}
      {(!ready||split&&!stacked||notice)&&<span className="floor3d-notice" role="status">
        {notice||(!ready?'正在生成三维楼层…':'正在核对楼层图纸…')}
      </span>}
    </div>
  </div>;
}
