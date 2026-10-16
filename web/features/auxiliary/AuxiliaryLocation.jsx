import React,{useEffect,useRef,useState} from 'react';
import {createScreenClient} from '../screens/client.mjs';
import {SceneSvg} from '../screens/SceneSvg.jsx';
import {collectBindings} from '../screens/model.mjs';
export function AuxiliaryLocation({projectId,revisionId,devices,readings,onSelectDevice,onPoints,onSessionExpired}){
  const [list,setList]=useState([]),[selected,setSelected]=useState(''),[scene,setScene]=useState(null),[message,setMessage]=useState('正在读取工程位置图目录…');
  const host=useRef(null),[width,setWidth]=useState(320);
  useEffect(()=>{const element=host.current;if(!element)return;const resize=()=>setWidth(element.clientWidth);resize();const observer=new ResizeObserver(resize);observer.observe(element);return()=>observer.disconnect();},[]);
  const callbacks=useRef({});callbacks.current={onPoints,onSessionExpired};
  useEffect(()=>{let stopped=false;const controller=new AbortController();setList([]);setSelected('');setScene(null);
    void createScreenClient({projectId}).list(true,controller.signal).then(body=>{if(stopped)return;if(body.revisionId!==revisionId)throw new Error('工程已换版，请重新读取。');setList(body.screens);setMessage(body.screens.length?'选择已发布的设备位置图。':'尚未配置工程位置图，可在工程资料中使用 CAD 底图与设备定位。');}).catch(error=>{if(!stopped){setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();callbacks.current.onPoints?.([]);};
  },[projectId,revisionId]);
  useEffect(()=>{setScene(null);callbacks.current.onPoints?.([]);if(!selected)return;let stopped=false;const controller=new AbortController();
    void createScreenClient({projectId}).get(selected,true,controller.signal).then(body=>{if(stopped)return;if(body.revisionId!==revisionId)throw new Error('位置图版本已变化，请重新读取工程。');
      if(!body.scene.cadBackground&&!body.scene.elements.some(element=>element.equipmentId))throw new Error('此画面没有设备位置关联，请选择工程设备定位画面。');
      const bindings=collectBindings(body.scene);if(bindings.length>32)throw new Error('此位置图超过 32 个实时点，请拆分位置图。');
      setScene(body.scene);setMessage('位置来自已发布工程底图；点击关联设备查看详情。');callbacks.current.onPoints?.([...new Set(bindings.map(binding=>binding.pointId))]);
    }).catch(error=>{if(!stopped){setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();};
  },[projectId,revisionId,selected]);
  const activate=(_event,element)=>{const device=devices.find(item=>item.equipmentId===element.equipmentId);if(device)onSelectDevice(device);};
  return <section ref={host} className="aux-panel aux-location"><header><h3>工程设备位置</h3><label>位置图<select aria-label="已发布设备位置图" value={selected} onChange={event=>setSelected(event.target.value)}><option value="">选择位置图</option>{list.map(item=><option key={item.screenId} value={item.screenId}>{item.name}</option>)}</select></label></header><p className="aux-muted" role="status">{message}</p>{scene&&<div className="aux-location-canvas"><SceneSvg scene={scene} readings={readings} zoom={Math.min(1,Math.max(1,width-24)/scene.width)} hideNavigation onElementPointer={activate} onElementActivate={activate}/></div>}</section>;
}
