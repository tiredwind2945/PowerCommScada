import {createStation,createEquipment,newStableId,validateDirectory} from '../equipment/model.mjs';
import {collectorMetrics,collectorRoles} from './collector-generator.mjs';

const normalized=value=>String(value||'').normalize('NFC').trim().toLowerCase();

// Reuse identities only within the chosen station and never modify existing
// equipment. Directory and screen persistence remain separate transactions.
export function planCollectorEquipment(directory,stationName,rows) {
  const name=stationName.trim();
  if(!name||!Array.isArray(rows)||!rows.length||rows.length>32)throw new Error('请填写站名，并按不超过 32 台分批保存。');
  const next=structuredClone(directory),stations=next.stations.filter(item=>normalized(item.name)===normalized(name));
  if(stations.length>1)throw new Error('存在多个同名站点，请先在站点与设备中区分站名。');
  let station=stations[0],created=0;
  if(!station){station={...createStation(),name};next.stations.push(station);}
  const used=new Set();
  const mapped=rows.map(row=>{
    const code=row.code?.trim()||'',key=normalized(code);
    if(!code||row.codeNeedsConfirmation)throw new Error('请填写每台装置的真实编号。');
    if(used.has(key))throw new Error(`站内装置编号重复：${code}`);
    used.add(key);
    const matches=next.equipment.filter(item=>item.stationId===station.stationId&&normalized(item.code)===key);
    if(matches.length>1)throw new Error(`站内装置编号不唯一：${code}`);
    let equipment=matches[0];
    if(row.equipmentId&&(!equipment||row.equipmentId!==equipment.equipmentId))throw new Error(`${code} 的设备身份与站点或编号不一致，请先核对。`);
    if(!equipment){
      equipment={...createEquipment(station.stationId),name:code,code};
      for(const [role,binding] of Object.entries(row.bindings||{})){
        const metric=collectorMetrics[role],label=metric?.[0]||collectorRoles[role];
        if(!label||!binding?.pointId)throw new Error(`${code} 的点位关联不完整。`);
        const slotId=newStableId('slot');
        equipment.slots.push({slotId,name:label,allowedPointTypes:metric?['analog']:['single_point','double_point','enumeration'],unit:metric?.[1]||'',required:false});
        equipment.pointBindings.push({bindingId:newStableId('binding'),slotId,pointId:binding.pointId});
      }
      next.equipment.push(equipment);created++;
    }
    return {...row,code,equipmentId:equipment.equipmentId};
  });
  const errors=validateDirectory(next);if(errors.length)throw new Error(errors[0]);
  return {directory:next,rows:mapped,created,changed:created>0||stations.length===0};
}
