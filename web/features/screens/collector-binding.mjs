import {collectorMetrics,collectorRoles} from './collector-generator.mjs';

export function collectorSlots(row) {
  const switches=['isolator','lv1','out1',...(row.variant==='dual'?['lv2','out2']:[])];
  return [...switches,...Object.keys(collectorMetrics)].map(role=>({role,label:collectorMetrics[role]?.[0]||collectorRoles[role],unit:collectorMetrics[role]?.[1]||'',metric:!!collectorMetrics[role]}));
}

export function collectorSlotIncomplete(row,role) {
  if(row.notApplicable?.includes(role))return false;
  const binding=row.bindings?.[role];
  return !binding;
}

export function collectorCompatibilityError(role,point) {
  const metric=collectorMetrics[role];
  if(metric){
    if(point.type!=='analog')return '此项需要模拟量，请选择其他点位。';
    if(point.unit!==metric[1])return `单位不匹配：此项需要 ${metric[1]}，所选点位单位为 ${point.unit||'未设置'}。`;
    return '';
  }
  return !collectorRoles[role]||!['single_point','double_point','enumeration'].includes(point.type)?'此项需要单点、双点或枚举状态点，请选择其他点位。':'';
}

export function collectorManualBinding(role,point,nodeId) {
  const metric=collectorMetrics[role];
  if(!point?.id||!nodeId)throw new Error('请选择点位和来源节点。');
  const incompatible=collectorCompatibilityError(role,point);if(incompatible)throw new Error(incompatible);
  if(metric){
    return {nodeId,pointId:point.id,property:'value',unit:metric[1],decimals:2,states:[]};
  }
  return {nodeId,pointId:point.id,property:'state',unit:'',decimals:0,states:[]};
}
