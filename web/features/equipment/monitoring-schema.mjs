// Compatibility validation for the versioned equipment directory.
import vocabulary from '../../../contracts/equipment/v1/auxiliary-monitoring-profiles.json' with {type:'json'};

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
  let relations=directory.equipment.reduce((sum,e)=>sum+Number(!!e.auxiliarySpatial)+['attributeDefinitions','attributeValues','slots','pointBindings'].reduce((n,k)=>n+e[k].length,0),0);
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

export {media as isMediaMonitoringProfile};
