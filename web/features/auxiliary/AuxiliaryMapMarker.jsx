import React from 'react';
import {Tooltip} from '../../shared/ui/Tooltip.jsx';
import {MapDeviceStatus} from './MapDeviceStatus.jsx';
import {EquipmentMapIcon} from './EquipmentMapIcon.jsx';
import './map-marker.css';

// One marker markup and the original prototype assets in preview, operation and
// placement. Position uncertainty is explained by the map hint / status card, never
// by replacing the device icon or layering another status ring over it.
export function AuxiliaryMapMarker({marker,device,view,chosen=false,x,y,side='right',offset={dx:0,dy:0},onClick,onPointerDown,tooltipBoundary}){
  const group=marker.memberCount>1,dx=offset.dx,dy=offset.dy;
  return <>{(dx!==0||dy!==0)&&<span aria-hidden="true" className="marker-leader" style={{left:x+'%',top:y+'%',width:Math.hypot(dx,dy),transform:`rotate(${Math.atan2(dy,dx)}rad)`}}/>}<Tooltip asChild dismissOnPointerDown placement="top" containWithin={tooltipBoundary} content={<MapDeviceStatus marker={marker} device={device} view={view}/>}><button type="button" data-equipment-id={marker.equipmentId} data-placement-status={marker.placementStatus} data-room-group={group?'true':undefined}
    className={`plan-marker ${view.tone} ${chosen?'selected':''} ${y>85?'label-above':''} ${x>80?'label-left':''} ${view.readings.length?'has-telemetry':''}`}
    style={{left:`calc(${x}% + ${dx}px)`,top:`calc(${y}% + ${dy}px)`}} aria-label={group?`${marker.groupLabel}，${marker.memberCount}台，${marker.alarmCount||0}台告警，${view.status}，查看设备`:device.name+'，'+device.code+'，'+view.status+(marker.placementStatus==='provisional'?'，临时位置待调整':'')}
    aria-pressed={chosen} data-label={marker.groupLabel||device.name} data-telemetry-side={side}
    onClick={onClick} onPointerDown={onPointerDown}>
    <EquipmentMapIcon view={view}/>
    {marker.memberCount>1&&<span className="marker-group-count">{marker.memberCount}</span>}
    {marker.alarmCount>0&&<span className="marker-alarm-count">{marker.alarmCount} 告警</span>}
    {view.readings.length?<span className="marker-telemetry"><span className="marker-telemetry-head"><span className="marker-code">{marker.label||view.code}</span>{chosen&&!group&&<span className="marker-name">{device.displayName||device.name}</span>}</span><span className="marker-values">{view.readings.map(r=><span className="marker-reading" key={r.label} aria-label={r.label}><strong>{r.value}</strong><small>{r.unit}</small></span>)}</span>{view.tone==='offline'&&<span className="marker-quality">数据未知 · 待同步</span>}</span>:<><span className="marker-code">{marker.label||view.code}</span>{chosen&&!group&&<span className="marker-name">{device.displayName||device.name}</span>}</>}
  </button></Tooltip></>;
}
