import React,{useEffect,useLayoutEffect,useRef,useState} from 'react';
import {CaretRight} from '@phosphor-icons/react';
import {createAuxiliaryLocationClient} from '../../screens/client.mjs';
import {floorRelief} from '../floor-relief.mjs';
import {buildFloorGeometry} from './floor-geometry.mjs';
import {authorizeFloorStack,controlBuildingFloors} from './floor-stack.mjs';
import {stationFloorStatus} from './live.mjs';
import {stationLayers,stationLayout} from './station-layout.mjs';

export function StationFloors({viewer,floors,entries,areas,projectId,revisionId,context,snapshot,onFloor,onSessionExpired,positionLabels,
  buildingDevices,onSiteDevices}){
  const labels=useRef(null),points=useRef([]),callbacks=useRef(null);
  callbacks.current={onFloor,onSessionExpired};
  const {stationId}=context;
  const key=JSON.stringify(floors);
  const devices=JSON.stringify(buildingDevices?.map(({id,model})=>({id,model})).sort((a,b)=>a.id.localeCompare(b.id)));
  const [loaded,setLoaded]=useState(null);
  const [notice,setNotice]=useState('正在核对已发布楼层…');
  useEffect(()=>{
    const controller=new AbortController(),{signal}=controller;
    const client=createAuxiliaryLocationClient({projectId,revisionId});
    setLoaded(null);
    let close;
    const timeout=setTimeout(()=>{
      controller.abort();setNotice('楼层读取超时，请收起后重试。');
    },20000);
    authorizeFloorStack(JSON.parse(key),client,revisionId,stationId,signal).then(async list=>{
      if(signal.aborted)return;
      const identify=devices?stationLayout:controlBuildingFloors;
      const verified=identify(list.map(entry=>({...entry,stationId})),areas,stationId,projectId);
      if(JSON.stringify(verified)!==key)throw Error('楼层归属已变化');
      const layers=devices?stationLayers(list,JSON.parse(devices)):
        list.map(({screenId,scene})=>({screenId,geometry:buildFloorGeometry(scene,floorRelief(scene))}));
      if(layers.some(layer=>!layer.geometry))throw Error('缺少建筑轮廓');
      let kit;
      if(layers.some(layer=>layer.markers?.length)){
        const {equipmentKit}=await import('./equipment-kit.mjs');
        signal.throwIfAborted();
        kit=await equipmentKit(signal).catch(()=>null);
        signal.throwIfAborted();
      }
      close=viewer.showFloors(layers,projected=>{
        points.current=projected;
        positionLabels(labels.current,projected);
      },(id,equipmentId)=>callbacks.current.onFloor(id,equipmentId),kit);
      if(devices)setLoaded(layers);
      setNotice('');
    }).catch(error=>{
      if(signal.aborted)return;
      controller.abort();
      if(error.status===401)callbacks.current.onSessionExpired?.();
      setNotice(error.status===403?'当前账号无法读取控制楼的全部楼层。':'楼层图纸不可用或已变化，请刷新后重试。');
    }).finally(()=>clearTimeout(timeout));
    return ()=>{controller.abort();clearTimeout(timeout);close?.();};
  },[key,devices,viewer,projectId,revisionId,stationId,areas,positionLabels]);
  useEffect(()=>{
    if(!loaded)return;
    onSiteDevices(stationId,loaded.flatMap(layer=>layer.equipmentIds));
    return ()=>onSiteDevices(stationId,null);
  },[loaded,onSiteDevices,stationId]);
  useLayoutEffect(()=>positionLabels(labels.current,points.current));
  if(notice)return <span role="status" className="station-floor-notice">{notice}</span>;
  const states=stationFloorStatus(snapshot,context,loaded||entries);
  return <div className="spatial-labels station-floor-labels" role="group" aria-label="控制楼分层" ref={labels}>
    {floors.map(({screenId:id,label})=>{
      const {text,tone}=states.get(id);
      return <button type="button" hidden key={id} data-instance={id} data-tone={tone}
        className="spatial-badge station-floor-badge" aria-label={'进入控制楼 '+label+'，'+text}
        onMouseEnter={()=>viewer.highlightFloor(id)} onMouseLeave={()=>viewer.highlightFloor('')}
        onFocus={()=>viewer.highlightFloor(id)} onBlur={()=>viewer.highlightFloor('')}
        onClick={()=>viewer.openFloor(id)}>
        <strong>{label}</strong><span>{loaded&&loaded.find(l=>l.screenId===id).equipmentIds.length+' 台 · '}{text}</span><CaretRight size={14} weight="bold"/>
      </button>;
    })}
  </div>;
}
