import {valueLabel,validValue} from '../data/model.mjs';
import {spatialCompatibilityError} from '../equipment/auxiliary-spatial.mjs';
import {monitoringProfiles,monitoringProfile,createMonitoring,compatibleMonitoringSlot,
  isMediaMonitoringProfile as media} from '../equipment/monitoring-schema.mjs';
export {monitoringProfiles,monitoringProfile,createMonitoring,compatibleMonitoringSlot,
  validateMonitoringDirectory} from '../equipment/monitoring-schema.mjs';

export function configureMonitoring(device,profileId,makeId=()=>`slot-${crypto.randomUUID()}`){
  const profile=monitoringProfile(profileId);if(!profile)throw Error('未知专用监视类型。');
  const spatialError=spatialCompatibilityError({...device,auxiliaryMonitoring:{profileId}});
  if(spatialError)throw Error(spatialError);
  const slots=[...device.slots],old=device.auxiliaryMonitoring;
  // Only an existing mapping to the same versioned role can be retained.
  const signals=profile.roles.flatMap(role=>{
    const existing=old?.profileId===profileId?old.signals.find(s=>s.role===role.id):null;
    if(existing)return [existing];
    if(!role.required&&(old?.profileId===profileId||role.id!==profile.initialRole))return [];
    const slotId=makeId();slots.push({slotId,name:role.label,allowedPointTypes:[...role.types],unit:role.units[0],required:false});
    // This local draft is unsaveable until its boolean polarity is explicitly confirmed.
    return [{role:role.id,slotId}];
  });
  if(slots.length>128)throw Error('设备槽位超过128项，请先整理现有槽位。');
  const monitoring=old?.profileId===profileId?{...old,signals}:{...createMonitoring(profileId),signals};
  return {...device,configurationStatus:'pending',slots,auxiliaryMonitoring:monitoring};
}
export function removeMonitoring(device){
  const next={...device,configurationStatus:'pending'};
  delete next.auxiliaryMonitoring;
  const spatialError=spatialCompatibilityError(next);
  if(spatialError)throw Error(spatialError);
  return next;
}
const valueKindsByType={single_point:['singlePoint'],analog:['float64','int64','uint64','decimal'],counter:['int64','uint64','decimal'],enumeration:['enumeration'],text:['text']};
export const monitoringRoleTypes=role=>[...new Set(role.types.flatMap(type=>valueKindsByType[type]||[]))];
const compatibleValue=(role,value)=>validValue(value)&&monitoringRoleTypes(role).includes(value.kind);
export function projectMonitoring(device,rows,directory,{preview=false}={}){
  const m=device.auxiliaryMonitoring,profile=monitoringProfile(m?.profileId);if(!profile)return null;
  const roles=profile.roles.map(role=>{
    const binding=m.signals.find(signal=>signal.role===role.id),slot=binding&&device.slots.find(s=>s.slotId===binding.slotId),row=binding&&rows.find(r=>r.slotId===binding.slotId);
    const configured=!!binding,compatible=compatibleMonitoringSlot(role,slot),bit=role.types.includes('single_point');
    const current=!preview&&configured&&compatible&&!!row?.current&&compatibleValue(role,row.typedValue)&&(!bit||typeof binding.activeValue==='boolean');
    const active=current&&bit?row.typedValue.value===binding.activeValue:null;
    return {id:role.id,label:role.label,on:role.on,off:role.off,isBoolean:bit,required:role.required,configured,current,active,pointId:row?.pointId||'',slotId:binding?.slotId||'',
      value:current?(bit?(active?role.on:role.off):valueLabel(row.typedValue)):'—',unit:slot?.unit||'',
      status:preview?'草稿预览':!configured?(role.required?'必需角色未配置':'未配置'):!row?.pointId?'未绑定':!compatible?'类型/单位不符':current?'当前有效':row?.status||'数据未知',
      tone:current?(active?role.tone||'normal':role.offTone||'normal'):'unknown',sourceTime:row?.sourceTime||'未提供',receivedTime:row?.receivedTime||'—',quality:row?.quality||'待同步'};
  });
  const zone=directory.areas.find(a=>a.areaId===m.zoneAreaId),controller=directory.equipment.find(e=>e.equipmentId===m.controllerEquipmentId);
  const missing=roles.some(r=>r.required&&!r.configured),current=!preview&&!missing&&roles.some(r=>r.configured)&&roles.filter(r=>r.configured).every(r=>r.current);
  const alarm=roles.find(r=>r.tone==='danger')||roles.find(r=>r.tone==='warning');
  return {profileId:profile.id,label:profile.label,module:profile.module,roles,current,tone:!current?'unknown':alarm?.tone||'normal',
    status:preview?'草稿预览':missing?'必需角色未配置':!current?'专用监视待同步':alarm?alarm.value:'监视数据有效',
    zone:zone?{id:zone.areaId,name:zone.name}:null,controller:controller?{id:controller.equipmentId,name:controller.name}:null,circuit:m.circuit,
    externalSystemId:m.externalSystemId,externalObjectId:m.externalObjectId,
    relatedIds:[...m.relatedEquipmentIds],related:m.relatedEquipmentIds.map(id=>directory.equipment.find(e=>e.equipmentId===id)).filter(Boolean).map(e=>({id:e.equipmentId,name:e.name,profileId:e.auxiliaryMonitoring?.profileId})),
    externalPending:media(profile.id)};
}
