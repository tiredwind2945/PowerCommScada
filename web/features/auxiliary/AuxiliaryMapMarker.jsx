import React from 'react';
import {Tooltip} from '../../shared/ui/Tooltip.jsx';
import {MapDeviceStatus} from './MapDeviceStatus.jsx';
import {EquipmentMapIcon} from './EquipmentMapIcon.jsx';
import './map-marker.css';

// Position uncertainty is explained by the map hint and status card.
export function AuxiliaryMapMarker({marker,device,view,compactIcon=false,showCode=true,showTooltip=true,tooltipPassThrough=false,dragging=false,chosen=false,x,y,side='right',offset={dx:0,dy:0},onClick,onPointerDown,tooltipBoundary}){
  const group=marker.memberCount>1,dx=offset.dx,dy=offset.dy;
  const code=(showCode||group)&&<span className="marker-code">{marker.label||view.code}</span>;
  const name=chosen&&!group&&<span className="marker-name">{device.displayName||device.name}</span>;
  const deviceLabel=showCode?device.name+'，'+device.code:device.displayName||device.name;
  return <>{(dx!==0||dy!==0)&&<span aria-hidden="true" className="marker-leader" style={{left:x+'%',top:y+'%',width:Math.hypot(dx,dy),transform:`rotate(${Math.atan2(dy,dx)}rad)`}}/>}<Tooltip asChild dismissOnPointerDown placement="top" containWithin={tooltipBoundary} content={showTooltip?<MapDeviceStatus marker={marker} device={device} view={view} passThrough={tooltipPassThrough}/>:null}><button type="button" data-equipment-id={marker.equipmentId} data-placement-status={marker.placementStatus} data-room-group={group?'true':undefined}
    className={`plan-marker ${view.tone} ${chosen?'selected':''} ${y>85?'label-above':''} ${x>80?'label-left':''} ${view.readings.length?'has-telemetry':''}`}
    style={{left:`calc(${x}% + ${dx}px)`,top:`calc(${y}% + ${dy}px)`}} aria-label={group?`${marker.groupLabel}，${marker.memberCount}台，${marker.alarmCount||0}台告警，${view.status}，查看设备`:deviceLabel+'，'+view.status+(marker.placementStatus==='provisional'?'，临时位置待调整':'')}
    aria-pressed={chosen} data-label={marker.groupLabel||device.name} data-telemetry-side={side} data-icon-dragging={dragging||undefined}
    onClick={onClick} onPointerDown={onPointerDown}>
    <EquipmentMapIcon view={view} compact={compactIcon}/>
    {marker.memberCount>1&&<span className="marker-group-count">{marker.memberCount}</span>}
    {marker.alarmCount>0&&<span className="marker-alarm-count">{group?marker.alarmCount+' 台告警':'告警'}</span>}
    {view.readings.length?<span className="marker-telemetry"><span className="marker-telemetry-head">{code}{name}</span><span className="marker-values">{view.readings.map(r=><span className="marker-reading" key={r.label} aria-label={r.label}><strong>{r.value}</strong><small>{r.unit}</small></span>)}</span>{view.tone==='offline'&&<span className="marker-quality">数据未知 · 待同步</span>}</span>:<>{code}{name}</>}
  </button></Tooltip></>;
}
