import {cardDefinitionForCategory} from '../auxiliary/device-cards/definitions.mjs';
import {templateRoleSlotId} from '../auxiliary/device-cards/template-model.mjs';
import {monitoringProfile,compatibleMonitoringSlot} from '../auxiliary/monitoring.mjs';
// Product configuration prompts, not mandatory standard clauses or site settings.
const analogPolicies=Object.freeze({
  sensor:{temperature:['analogHigh','analogLow'],humidity:['analogHigh','analogLow']},
  oil:{temperature:['analogHigh'],winding:['analogHigh']},
  level:{level:['analogHigh','analogLow']},
  sf6:{concentration:['analogHigh'],oxygen:['analogLow']},
});
const alarmBits=new Set(['alarm','fault','timeout','tamper','high','low']);
const specializedBits=new Set(['fire','fault','supervisory','disabled','powerFault','mainPowerFault','backupPowerFault','intrusion','tamper','timeout','groundFault','acLoss']);
const specializedAnalog={
  fireWater:{level:['analogLow'],pressure:['analogLow']},
  transformer:{oilTemperature:['analogHigh'],hydrogen:['analogHigh'],acetylene:['analogHigh'],ironCurrent:['analogHigh']},
  gis:{pressure:['analogHigh','analogLow'],density:['analogHigh','analogLow'],temperature:['analogHigh']},
  arrester:{leakageCurrent:['analogHigh'],resistiveCurrent:['analogHigh']},breaker:{pressure:['analogLow']},
  dcPower:{voltage:['analogHigh','analogLow'],current:['analogHigh'],batteryVoltage:['analogHigh','analogLow']},
  acPower:{voltage:['analogHigh','analogLow'],current:['analogHigh']},
  ups:{outputVoltage:['analogHigh','analogLow'],inputVoltage:['analogHigh','analogLow'],batteryVoltage:['analogHigh','analogLow'],load:['analogHigh']},
};
function recommendations(kinds,records,expectedBoolean){
  return kinds.map(kind=>{
    const matching=records.filter(record=>record.rule.kind===kind || kind==='analogHigh'&&record.rule.kind==='integerHigh' || kind==='analogLow'&&record.rule.kind==='integerLow');
    const exact=kind==='booleanEquals'&&typeof expectedBoolean==='boolean'?matching.filter(record=>record.rule.booleanValue===expectedBoolean):matching;
    const status=exact.some(record=>record.enabled)?'visible':kind==='booleanEquals'&&typeof expectedBoolean==='boolean'&&matching.some(record=>record.enabled&&record.rule.booleanValue!==expectedBoolean)?'polarityMismatch':exact.length?'disabled':'unseen';
    return {kind,status,...(kind==='booleanEquals'&&typeof expectedBoolean==='boolean'?{expectedBoolean}:{})};
  });
}
function specializedRecommendations(device,slot,records){
  const monitoring=device.auxiliaryMonitoring,profile=monitoringProfile(monitoring?.profileId);
  if(!profile)return {note:'未识别专用监视版本，按工程要求人工核对。',items:[]};
  const bindings=monitoring.signals.filter(signal=>signal.slotId===slot?.slotId);
  const signal=bindings[0],role=profile.roles.find(role=>role.id===signal?.role);
  if(bindings.length!==1||!role||monitoring.signals.filter(item=>item.role===role.id).length!==1||!compatibleMonitoringSlot(role,slot))return {note:'未配置有效的专用角色映射，按工程要求人工核对。',items:[]};
  const bit=role.types.includes('single_point');
  if(bit&&typeof signal.activeValue!=='boolean')return {note:'专用角色极性尚未确认，请先修正设备目录。',items:[]};
  const offline=role.id==='online'&&['fireController','camera','patrol'].includes(profile.id);
  const kinds=bit?(specializedBits.has(role.id)||offline?['booleanEquals','qualityAbnormal']:null):specializedAnalog[profile.id]?.[role.id];
  if(!kinds)return {note:`${profile.label} / ${role.label}：此角色不自动建议告警，按工程要求核对。`,items:[]};
  const expectedBoolean=offline?!signal.activeValue:signal.activeValue;
  return {note:`${profile.label} / ${role.label}${bit?`：建议关注“${offline?role.off:role.on}”（原值 ${expectedBoolean}）`:'：上下限仅为配置方向，阈值/单位与专业判据须工程确认'}。仅为配置建议，不代表规范必配或完整覆盖；绑定、极性、阈值、等级与延时仍须核对。`,items:recommendations(bit?kinds:[...kinds,'qualityAbnormal'],records,expectedBoolean)};
}
export function slotAlarmRecommendations(device,slot,records){
  if(device.auxiliaryMonitoring)return specializedRecommendations(device,slot,records);
  const definition=cardDefinitionForCategory(device.category);
  if(!definition||!slot)return {note:'未识别版本化设备角色，按工程要求人工核对。',items:[]};
  const role=definition.roles.find(role=>device.cardTemplate?templateRoleSlotId(device,role)===slot.slotId:role.name===slot.name);
  if(!role)return {note:'扩展槽位，按工程要求人工核对。',items:[]};
  if(!device.cardTemplate&&device.slots.filter(candidate=>candidate.name===role.name).length!==1)return {note:'角色槽重名，请先修正设备目录。',items:[]};
  if(!slot.allowedPointTypes.includes(role.type==='analog'?'analog':'single_point')||!role.units.includes(slot.unit))return {note:'角色类型或单位不匹配，请先修正设备目录。',items:[]};
  const kinds=role.type==='singlePoint'&&alarmBits.has(role.id)?['booleanEquals','qualityAbnormal']:analogPolicies[definition.id]?.[role.id];
  if(!kinds)return {note:'此角色不自动建议告警条件，按工程要求核对。',items:[]};
  const selected=role.type==='analog'?[...kinds,'qualityAbnormal']:kinds;
  const activeValue=device.cardTemplate?.roles.find(r=>r.roleId===role.id)?.activeValue;
  return {note:'仅为配置建议；极性、阈值、适用性和来源须人工核对，不代表规范必配或完整覆盖。',items:recommendations(selected,records,activeValue)};
}
export const recommendationStatus=Object.freeze({visible:'已见启用条件，参数待核对',disabled:'仅见停用条件',unseen:'未见此启用条件',polarityMismatch:'已见启用条件与建议极性不同，请核对'});
