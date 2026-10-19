import {createMonitoring,monitoringProfile,compatibleMonitoringSlot} from './monitoring.mjs';
import {validateDirectory,validId,newStableId} from '../equipment/model.mjs';
export const monitoringImportMaximumBytes=512*1024;
const fields=(value,required,optional=[])=>value&&typeof value==='object'&&!Array.isArray(value)&&required.every(k=>Object.hasOwn(value,k))&&Object.keys(value).every(k=>required.includes(k)||optional.includes(k));
const fail=message=>{throw Error(message);};
const byteLength=text=>new TextEncoder().encode(text).length;
const monitoringFields=Object.keys(createMonitoring('fireDevice'));

export function parseMonitoringImport(text){
  if(typeof text!=='string'||byteLength(text)>monitoringImportMaximumBytes)fail('接入清单最多512KiB。');
  // Check key identity before JSON.parse can silently discard duplicates. The
  // lexer only tracks structure; JSON.parse remains the grammar validator.
  const stack=[];let tokens=0;
  for(const match of text.matchAll(/"(?:\\[\s\S]|[^"\\])*"|[{}\[\]:,]/g)){
    if(++tokens>100000)fail('接入清单结构超限。');
    const token=match[0],top=stack.at(-1);
    if(token==='{'||token==='['){stack.push({object:token==='{',key:token==='{',keys:new Set()});if(stack.length>16)fail('接入清单最多16层。');}
    else if(token==='}'||token===']')stack.pop();
    else if(token===','&&top?.object)top.key=true;
    else if(token===':'&&top?.object)top.key=false;
    else if(token[0]==='"'&&top?.object&&top.key){let key;try{key=JSON.parse(token);}catch{fail('接入清单不是有效JSON。');}if(top.keys.has(key))fail('接入清单包含重复对象键。');top.keys.add(key);top.key=false;}
  }
  let body;try{body=JSON.parse(text);}catch{fail('接入清单不是有效JSON。');}
  if(!fields(body,['schemaVersion','kind','projectId','devices'])||body.schemaVersion!==1||body.kind!=='auxiliaryMonitoringImport'||!validId(body.projectId)||!Array.isArray(body.devices)||!body.devices.length||body.devices.length>128)fail('接入清单格式、版本或128台设备预算无效。');
  const seen=new Set();
  for(const entry of body.devices){
    if(!fields(entry,['equipmentId','auxiliaryMonitoring'])||!validId(entry.equipmentId)||seen.has(entry.equipmentId))fail('清单设备ID无效或重复。');seen.add(entry.equipmentId);
    const m=entry.auxiliaryMonitoring;
    if(!fields(m,monitoringFields)||m.schemaVersion!==1||!monitoringProfile(m.profileId)||!Array.isArray(m.signals)||m.signals.length>32||!Array.isArray(m.relatedEquipmentIds)||m.relatedEquipmentIds.length>16)fail(`设备 ${entry.equipmentId} 的专用配置格式或版本无效。`);
    for(const signal of m.signals)if(!fields(signal,['role','slotId','pointId','unit'],['activeValue'])||![signal.role,signal.slotId].every(validId)||!(signal.pointId===''||validId(signal.pointId))||typeof signal.unit!=='string'||signal.unit.length>64)fail(`设备 ${entry.equipmentId} 的角色、槽、逻辑点或单位无效。`);
  }
  return body;
}
export function createMonitoringImport(directory){
  const devices=directory.equipment.filter(e=>e.auxiliaryMonitoring).map(e=>({equipmentId:e.equipmentId,auxiliaryMonitoring:{...structuredClone(e.auxiliaryMonitoring),signals:e.auxiliaryMonitoring.signals.map(signal=>({...signal,pointId:e.pointBindings.find(b=>b.slotId===signal.slotId)?.pointId||'',unit:e.slots.find(s=>s.slotId===signal.slotId)?.unit||''}))}}));
  if(!devices.length)fail('当前目录尚无专用配置，请先为设备选择监视类型或按契约准备清单。');
  const text=JSON.stringify({schemaVersion:1,kind:'auxiliaryMonitoringImport',projectId:directory.projectId,devices},null,2);parseMonitoringImport(text);return text;
}
export function previewMonitoringImport(text,directory,evidence,makeId=newStableId){
  const body=parseMonitoringImport(text);
  if(body.projectId!==directory.projectId)fail('清单工程与当前工程不匹配。');
  if(!evidence||evidence.projectId!==directory.projectId)fail('请先完成当前草稿的角色与采集来源核验。');
  const next=structuredClone(directory),byId=new Map(next.equipment.map(e=>[e.equipmentId,e])),points=new Map(evidence.points.map(p=>[p.id,p]));
  const changes=[];
  for(const entry of body.devices){
    const device=byId.get(entry.equipmentId);if(!device)fail(`清单设备不在当前目录中：${entry.equipmentId}`);
    const before=structuredClone(device),m=structuredClone(entry.auxiliaryMonitoring),profile=monitoringProfile(m.profileId);
    const newSlots=[],newBindings=[];
    for(const signal of m.signals){
      const role=profile.roles.find(r=>r.id===signal.role),point=points.get(signal.pointId);
      if(!role||!role.units.includes(signal.unit))fail(`设备 ${device.equipmentId} 的角色或单位与专用类型不符。`);
      if(signal.pointId&&(!point||!role.types.includes(point.type)||point.unit!==signal.unit))fail(`设备 ${device.equipmentId} 的逻辑点未在可读草稿中找到，或类型/单位不符：${signal.pointId}`);
      let slot=device.slots.find(s=>s.slotId===signal.slotId);
      if(slot){if(!compatibleMonitoringSlot(role,slot)||slot.unit!==signal.unit||point&&!slot.allowedPointTypes.includes(point.type))fail(`设备 ${device.equipmentId} 的已有槽类型/单位冲突：${signal.slotId}`);}
      else{slot={slotId:signal.slotId,name:role.label,allowedPointTypes:point?[point.type]:[...role.types],unit:signal.unit,required:false};device.slots.push(slot);newSlots.push(slot.slotId);}
      const binding=device.pointBindings.find(b=>b.slotId===signal.slotId);
      if(binding&&binding.pointId!==signal.pointId)fail(`设备 ${device.equipmentId} 的已有槽将被改绑或解绑，已拒绝整批：${signal.slotId}`);
      if(!binding&&signal.pointId){const binding={bindingId:makeId('binding'),slotId:signal.slotId,pointId:signal.pointId};device.pointBindings.push(binding);newBindings.push(binding);}
      delete signal.pointId;delete signal.unit;
    }
    device.auxiliaryMonitoring=m;device.configurationStatus='pending';
    changes.push({equipmentId:device.equipmentId,name:device.name,before,after:structuredClone(device),newSlots,newBindings});
  }
  const errors=validateDirectory(next);if(errors.length)fail(`候选目录校验失败，整批未应用：${errors.join(' ')}`);
  return {nextDirectory:next,changes,baseKey:JSON.stringify(directory),evidence};
}
export function applyMonitoringImport(plan,directory,evidence){
  if(!plan||plan.baseKey!==JSON.stringify(directory)||plan.evidence!==evidence)fail('本地目录或核验证据已变化，请重新预览接入清单。');
  return structuredClone(plan.nextDirectory);
}
