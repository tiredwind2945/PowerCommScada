import {validateRule} from './model.mjs';
// Match AlarmRule.cpp equality semantics; zero hysteresis uses strict recovery.
export function alarmConditionSummary(rule){
  if(validateRule(rule).length)return '参数尚未完整填写';
  let condition;
  switch(rule.kind){
    case 'booleanEquals':condition=`告警状态：${rule.booleanValue?'合 / 真':'分 / 假'}`;break;
    case 'doublePointEquals':condition=`告警双点状态：${rule.doublePointValue==='on'?'合':'分'}`;break;
    case 'integerHigh':
    case 'analogHigh':condition=`激活 ≥ ${rule.threshold}；恢复 ${rule.hysteresis===0?'<':'≤'} ${rule.threshold-rule.hysteresis}`;break;
    case 'integerLow':
    case 'analogLow':condition=`激活 ≤ ${rule.threshold}；恢复 ${rule.hysteresis===0?'>':'≥'} ${rule.threshold+rule.hysteresis}`;break;
    default:condition='质量异常（按服务端判定）';
  }
  return `${condition}；激活延时 ${rule.activationDelayMillis} ms；恢复延时 ${rule.recoveryDelayMillis} ms`;
}
