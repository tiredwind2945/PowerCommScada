import test from 'node:test';
import assert from 'node:assert/strict';
import {alarmConditionSummary} from '../features/alarms/summary.mjs';
import {createRule} from '../features/alarms/model.mjs';
const rule={...createRule('p','d'),ruleId:'r',pointId:'point',nodeId:'n',channelId:'c',bindingId:'b',kind:'analogHigh',threshold:40,hysteresis:2};
test('condition summary reflects inclusive activation and positive-hysteresis recovery',()=>{
  assert.match(alarmConditionSummary(rule),/激活 ≥ 40；恢复 ≤ 38/);
  assert.match(alarmConditionSummary({...rule,kind:'analogLow'}),/激活 ≤ 40；恢复 ≥ 42/);
});
test('zero hysteresis requires strict recovery and displays delays independently',()=>{
  assert.equal(alarmConditionSummary({...rule,hysteresis:0,activationDelayMillis:200,recoveryDelayMillis:500}),'激活 ≥ 40；恢复 < 40；激活延时 200 ms；恢复延时 500 ms');
  assert.match(alarmConditionSummary({...rule,kind:'analogLow',hysteresis:0}),/恢复 > 40/);
});
test('state polarity and invalid drafts cannot be mistaken for a complete threshold',()=>{
  assert.match(alarmConditionSummary({...rule,kind:'booleanEquals',threshold:0,hysteresis:0,booleanValue:false}),/告警状态：分 \/ 假/);
  assert.match(alarmConditionSummary({...rule,kind:'doublePointEquals',threshold:0,hysteresis:0,doublePointValue:'off'}),/告警双点状态：分/);
  assert.equal(alarmConditionSummary({...rule,threshold:''}),'参数尚未完整填写');
});
