import React from 'react';

export function MapDeviceStatus({marker,device,view,passThrough=false}){
 const group=marker.memberCount>1;
 const location=device.locationContext;
 const room=(marker.room?.name!=='图内房间'?marker.room?.name:'')||(location?.source==='directory'||location?.source==='name'?location.label:'');
 const inferred=!marker.room&&location?.source==='name';
 return <span className="aux-map-status" data-map-pass-through={passThrough||undefined}>
  <strong className="aux-map-status-name">{group?marker.groupLabel:device.name}</strong>
  {group?<>
   <span>{marker.memberCount} 台设备 · {marker.alarmCount||0} 台告警</span>
   <span className="aux-map-status-fields">{marker.members?.slice(0,6).map(({device:member,view:state})=><span className="aux-map-status-row" key={member.id}><span>{member.name}</span><b data-tone={state.tone}>{state.status||'数据未知'}</b></span>)}</span>
   <small>点击查看{marker.memberCount>6?'全部':''}设备</small>
  </>:<>
   <span className="aux-map-status-code">{device.code||view.code}{view.typeLabel?' · '+view.typeLabel:''}</span>
   <span className="aux-map-status-row"><span>设备状态</span><b data-tone={view.tone}>{view.status||'数据未知'}</b></span>
   {view.status==='草稿预览'&&<small>数据未知 · 草稿不读取运行数据</small>}
   {view.fields.length?<span className="aux-map-status-fields">{view.fields.map((field,index)=><span className="aux-map-status-row" key={index}><span>{field.label}</span><b>{field.value}</b></span>)}</span>:<small>未绑定可展示测点</small>}
   <small>位置：{room||'未分配房间'}{room&&inferred?'（待核对）':''}</small>
   {device.sourceTime&&device.sourceTime!=='未提供'&&device.sourceTime!=='—'&&<small>数据时间：{device.sourceTime}</small>}
  </>}
  {marker.placementStatus==='provisional'&&<small>图纸候选位置 · 待核对</small>}
 </span>;
}
