import {cardDefinitionForCategory} from '../auxiliary/device-cards/definitions.mjs';
// Product configuration prompts, not mandatory standard clauses or site settings.
const analogPolicies=Object.freeze({
  sensor:{temperature:['analogHigh','analogLow'],humidity:['analogHigh','analogLow']},
  oil:{temperature:['analogHigh'],winding:['analogHigh']},
  level:{level:['analogHigh','analogLow']},
  sf6:{concentration:['analogHigh'],oxygen:['analogLow']},
});
const alarmBits=new Set(['alarm','fault','timeout','tamper','high','low']);
export function slotAlarmRecommendations(device,slot,records){
  const definition=cardDefinitionForCategory(device.category);
  if(!definition||!slot)return {note:'未识别版本化设备角色，按工程要求人工核对。',items:[]};
  const role=definition.roles.find(role=>role.name===slot.name);
  if(!role)return {note:'扩展槽位，按工程要求人工核对。',items:[]};
  if(device.slots.filter(candidate=>candidate.name===role.name).length!==1)return {note:'角色槽重名，请先修正设备目录。',items:[]};
  if(!slot.allowedPointTypes.includes(role.type==='analog'?'analog':'single_point')||!role.units.includes(slot.unit))return {note:'角色类型或单位不匹配，请先修正设备目录。',items:[]};
  const kinds=role.type==='singlePoint'&&alarmBits.has(role.id)?['booleanEquals','qualityAbnormal']:analogPolicies[definition.id]?.[role.id];
  if(!kinds)return {note:'此角色不自动建议告警条件，按工程要求核对。',items:[]};
  const selected=role.type==='analog'?[...kinds,'qualityAbnormal']:kinds;
  return {note:'仅为配置建议；极性、阈值、适用性和来源须人工核对，不代表规范必配或完整覆盖。',items:selected.map(kind=>{
    const matching=records.filter(record=>record.rule.kind===kind || kind==='analogHigh'&&record.rule.kind==='integerHigh' || kind==='analogLow'&&record.rule.kind==='integerLow');
    return {kind,status:matching.some(record=>record.enabled)?'visible':matching.length?'disabled':'unseen'};
  })};
}
export const recommendationStatus=Object.freeze({visible:'已见启用条件，参数待核对',disabled:'仅见停用条件',unseen:'未见此启用条件'});
