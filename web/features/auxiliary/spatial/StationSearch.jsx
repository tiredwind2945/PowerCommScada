import React,{useState} from 'react';
import {CaretRight,X} from '@phosphor-icons/react';
import {stationMarkers} from './station-layout.mjs';

// Directory matches only navigate. The floor view reauthorizes the requested
// published drawing and checks its version before showing any geometry.
export function StationSearch({devices,floors,entries,onClose,onFloor,onPreviewDevice}){
  const byDevice=new Map();
  for(const floor of floors){
    const {scene}=entries.find(e=>e.screenId===floor.screenId);
    for(const {equipmentId} of stationMarkers(scene,devices)){
      if(!byDevice.has(equipmentId))byDevice.set(equipmentId,floor);
    }
  }
  function onSelect(device){
    onClose();
    const floor=byDevice.get(device.id);
    if(floor)onFloor(floor.screenId,device.id);
    else onPreviewDevice(device.id);
  }
  const [query,setQuery]=useState(''),[missing,setMissing]=useState(false);
  const term=query.trim().toLowerCase();
  const list=devices.filter(d=>(!missing||!byDevice.has(d.id))&&(d.name+' '+(d.code||'')).toLowerCase().includes(term));
  return <section className="station-search-panel" aria-label="站区设备目录">
    <div><input type="search" placeholder="搜索设备名称或编号" aria-label="搜索站区设备" autoFocus
      value={query} onChange={e=>setQuery(e.target.value)}/>
      <button type="button" className="button" aria-label="关闭目录" onClick={onClose}><X/></button></div>
    <div><span>共 {list.length} 台</span><label><input type="checkbox" checked={missing}
      onChange={e=>setMissing(e.target.checked)}/>只看未定位</label></div>
    <section>{list.map(d=><button type="button" key={d.id} data-equipment-id={d.id} onClick={()=>onSelect(d)}>
      <span>{d.name}</span><b>{byDevice.get(d.id)?.label||'未定位'}</b><CaretRight/></button>)}
      {!list.length&&<p className="empty">没有符合条件的设备</p>}</section>
  </section>;
}
