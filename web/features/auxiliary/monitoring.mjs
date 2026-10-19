import vocabulary from '../../../contracts/equipment/v1/auxiliary-monitoring-profiles.json' with {type:'json'};
import {valueLabel,validValue} from '../data/model.mjs';

export const monitoringProfiles=Object.freeze(vocabulary.profiles);
export const monitoringProfile=id=>monitoringProfiles.find(profile=>profile.id===id)||null;
const object=v=>v&&typeof v==='object'&&!Array.isArray(v);
const keys=(v,required,optional=[])=>object(v)&&required.every(k=>Object.hasOwn(v,k))&&Object.keys(v).every(k=>required.includes(k)||optional.includes(k));
const id=v=>typeof v==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(v);
const text=(v,max)=>typeof v==='string'&&v.length<=max&&!/\p{Cc}/u.test(v)&&(!v||v.trim().length>0)&&!/[\uD800-\uDFFF]/u.test(v);
const optionalId=v=>v===''||id(v);
const media=profile=>['camera','patrol'].includes(profile);
export function createMonitoring(profileId){
  return {schemaVersion:1,profileId,controllerEquipmentId:'',circuit:'',zoneAreaId:'',externalSystemId:'',externalObjectId:'',relatedEquipmentIds:[],signals:[]};
}
export function compatibleMonitoringSlot(role,slot){return !!slot&&Array.isArray(slot.allowedPointTypes)&&slot.allowedPointTypes.length>0&&slot.allowedPointTypes.every(type=>role.types.includes(type))&&role.units.includes(slot.unit);}
export function validateMonitoringDirectory(directory){
  const errors=[],devices=new Map(directory.equipment.map(e=>[e.equipmentId,e])),areas=new Map(directory.areas.map(a=>[a.areaId,a]));
  let relations=directory.equipment.reduce((sum,e)=>sum+['attributeDefinitions','attributeValues','slots','pointBindings'].reduce((n,k)=>n+e[k].length,0),0);
  const fail=message=>errors.push(message);
  for(const e of directory.equipment){
    if(!Object.hasOwn(e,'auxiliaryMonitoring'))continue;
    const m=e.auxiliaryMonitoring;
    if(!keys(m,['schemaVersion','profileId','controllerEquipmentId','circuit','zoneAreaId','externalSystemId','externalObjectId','relatedEquipmentIds','signals'])||m.schemaVersion!==1||!monitoringProfile(m.profileId)||![m.controllerEquipmentId,m.zoneAreaId,m.externalSystemId].every(optionalId)||!text(m.circuit,64)||!text(m.externalObjectId,128)||!Array.isArray(m.relatedEquipmentIds)||m.relatedEquipmentIds.length>16||!Array.isArray(m.signals)||m.signals.length>32){fail('专用监视字段、版本或预算无效。');continue;}
    const profile=monitoringProfile(m.profileId),ready=e.configurationStatus==='ready';
    relations+=m.signals.length+m.relatedEquipmentIds.length+Number(!!m.zoneAreaId)+Number(!!m.controllerEquipmentId);
    if(!!m.externalSystemId!==!!m.externalObjectId)fail('外部系统与对象目录标识须成对填写。');
    if(m.zoneAreaId&&areas.get(m.zoneAreaId)?.stationId!==e.stationId)fail('防火区域/防区缺失或跨站。');
    if(profile.topology!=='fireDevice'&&(m.controllerEquipmentId||m.circuit))fail('仅消防末端可配置主机与回路。');
    if(m.controllerEquipmentId){const target=devices.get(m.controllerEquipmentId);if(!target||target===e||target.stationId!==e.stationId||target.auxiliaryMonitoring?.profileId!=='fireController')fail('消防主机引用缺失、类型不符或跨站。');}
    if(ready&&(!m.signals.length||profile.topology==='fireDevice'&&(!m.controllerEquipmentId||!m.circuit||!m.zoneAreaId)||profile.topology==='security'&&!m.zoneAreaId))fail('已组态专用监视缺少角色、防区或消防主机/回路。');
    const related=new Set();
    for(const targetId of m.relatedEquipmentIds){const target=devices.get(targetId);if(!id(targetId)||media(m.profileId)||related.has(targetId)||!target||target===e||target.stationId!==e.stationId||!media(target.auxiliaryMonitoring?.profileId))fail('视频/巡视关联无效、重复或跨站。');related.add(targetId);}
    const seen=new Set(),slots=new Set();
    for(const signal of m.signals){
      if(!keys(signal,['role','slotId'],['activeValue'])||!id(signal.role)||!id(signal.slotId)){fail('专用监视角色字段无效。');continue;}
      const role=profile.roles.find(r=>r.id===signal.role),slot=e.slots.find(s=>s.slotId===signal.slotId);
      if(!role||seen.has(signal.role)||slots.has(signal.slotId)||!compatibleMonitoringSlot(role,slot)){fail('专用监视角色/槽重复、缺失或类型单位不符。');continue;}
      const bit=role.types.length===1&&role.types[0]==='single_point';
      if(bit?typeof signal.activeValue!=='boolean':Object.hasOwn(signal,'activeValue'))fail('单点角色须显式确认极性，其他类型不接受极性。');
      if(ready&&!e.pointBindings.some(b=>b.slotId===signal.slotId))fail('已组态专用监视角色未绑定逻辑点。');
      seen.add(signal.role);slots.add(signal.slotId);
    }
    if(ready&&profile.roles.some(role=>role.required&&!seen.has(role.id)))fail('已组态专用监视缺少必需角色。');
  }
  if(relations>10000)fail('设备关系与专用监视角色合计超限。');
  return [...new Set(errors)];
}
export function configureMonitoring(device,profileId,makeId=()=>`slot-${crypto.randomUUID()}`){
  const profile=monitoringProfile(profileId);if(!profile)throw Error('未知专用监视类型。');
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
function compatibleValue(role,value){
  if(!validValue(value))return false;
  return role.types.some(type=>({single_point:['singlePoint'],analog:['float64','int64','uint64','decimal'],counter:['int64','uint64','decimal'],enumeration:['enumeration'],text:['text']})[type]?.includes(value.kind));
}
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
