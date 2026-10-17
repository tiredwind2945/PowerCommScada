import React from 'react';
import {prototypeAsset} from './native-assets.mjs';

// One marker markup and the original prototype assets in preview, operation and
// placement. Position uncertainty is explained by the map hint / title, never
// by replacing the device icon or layering another status ring over it.
export function AuxiliaryMapMarker({marker,device,view,chosen=false,x,y,side='right',onClick,onPointerDown}){
  return <button type="button" data-equipment-id={marker.equipmentId} data-placement-status={marker.placementStatus} data-room-group={marker.memberCount?'true':undefined}
    className={`plan-marker ${view.tone} ${chosen?'selected':''} ${y>85?'label-above':''} ${x>80?'label-left':''} ${view.readings.length?'has-telemetry':''}`}
    style={{left:x+'%',top:y+'%'}} aria-label={marker.memberCount?`${marker.groupLabel}，${marker.memberCount}台，${marker.alarmCount||0}台告警，${view.status}，查看设备`:device.name+'，'+view.status+(marker.placementStatus==='provisional'?'，临时位置待调整':'')}
    aria-pressed={chosen} data-label={marker.groupLabel||device.name} data-telemetry-side={side}
    title={[marker.memberCount?`${marker.groupLabel} · ${marker.memberCount} 台设备`:device.name,device.code,marker.placementStatus==='provisional'?'临时位置 · 待拖动调整':'人工位置',view.status,...view.fields.map(f=>f.label+'：'+f.value)].join('\n')}
    onClick={onClick} onPointerDown={onPointerDown}>
    <img className="icon" src={prototypeAsset(view.icon+'.svg')} alt=""/>
    {marker.memberCount>1&&<span className="marker-group-count">{marker.memberCount}</span>}
    {marker.alarmCount>0&&<span className="marker-alarm-count">{marker.alarmCount} 告警</span>}
    {view.readings.length?<span className="marker-telemetry"><span className="marker-telemetry-head"><span className="marker-code">{marker.label||view.code}</span>{chosen&&!marker.memberCount&&<span className="marker-name">{device.displayName||device.name}</span>}</span><span className="marker-values">{view.readings.map(r=><span className="marker-reading" key={r.label} aria-label={r.label}><strong>{r.value}</strong><small>{r.unit}</small></span>)}</span>{view.tone==='offline'&&<span className="marker-quality">数据未知 · 待同步</span>}</span>:<><span className="marker-code">{marker.label||view.code}</span>{chosen&&!marker.memberCount&&<span className="marker-name">{device.displayName||device.name}</span>}</>}
  </button>;
}
