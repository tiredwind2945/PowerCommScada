import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions} from '../features/auxiliary/device-cards/definitions.mjs';
import {slotAlarmRecommendations} from '../features/alarms/recommendations.mjs';
import {equipmentAlarmCoverage,filterCoverage} from '../features/alarms/coverage.mjs';
import {createMonitoring,monitoringProfile} from '../features/auxiliary/monitoring.mjs';
function fixture(type,roleId){
  const definition=cardDefinitions.find(item=>item.id===type),role=definition.roles.find(item=>item.id===roleId);
  const slot={slotId:'slot',name:role.name,allowedPointTypes:[role.type==='analog'?'analog':'single_point'],unit:role.units[0],required:role.required};
  const device={equipmentId:'device',name:'设备',category:definition.category,slots:[slot],pointBindings:[{slotId:'slot',pointId:'p'}]};
  return {device,slot};
}
const rules=(kind,enabled=true)=>[{enabled,rule:{pointId:'p',kind}}];
test('one quality rule does not mask missing temperature limits',()=>{
  const {device}=fixture('sensor','temperature');
  const rows=equipmentAlarmCoverage({equipment:[device]},rules('qualityAbnormal'));
  assert.equal(rows[0].status,'configured');
  assert.deepEqual(rows[0].recommendations.items.map(item=>[item.kind,item.status]),[['analogHigh','unseen'],['analogLow','unseen'],['qualityAbnormal','visible']]);
  assert.equal(filterCoverage(rows,'','suggestedMissing').length,1);
});
test('smoke and fault roles suggest state and quality without guessing polarity',()=>{
  for(const [type,role] of [['smoke','alarm'],['pump','fault'],['door','tamper']]){
    const {device,slot}=fixture(type,role);const report=slotAlarmRecommendations(device,slot,rules('booleanEquals',false));
    assert.deepEqual(report.items,[{kind:'booleanEquals',status:'disabled'},{kind:'qualityAbnormal',status:'unseen'}]);
    assert.match(report.note,/不代表规范必配/);
  }
});
test('running, setpoint and ordinary switch feedback never imply required alarms',()=>{
  for(const [type,role] of [['fan','running'],['air','setpoint'],['light','state'],['door','open']]){
    const {device,slot}=fixture(type,role);assert.equal(slotAlarmRecommendations(device,slot,[]).items.length,0);
  }
});
test('unknown, duplicated or mismatched role slots are never classified by fuzzy names',()=>{
  for(const mutate of [f=>f.device.category='custom',f=>f.slot.name+='报警',f=>f.device.slots.push({...f.slot,slotId:'other'}),f=>f.slot.unit='m',f=>f.slot.allowedPointTypes=['text']]){
    const f=fixture('sensor','temperature');mutate(f);assert.equal(slotAlarmRecommendations(f.device,f.slot,[]).items.length,0);
  }
});
test('SF6 oxygen suggests low limit and temperature input remains unchanged',()=>{
  const f=fixture('sf6','oxygen'),original=structuredClone(f);
  assert.deepEqual(slotAlarmRecommendations(f.device,f.slot,[]).items.map(item=>item.kind),['analogLow','qualityAbnormal']);assert.deepEqual(f,original);
});
test('all suggested kinds seen does not assert parameter validity and clears missing filter',()=>{
  const {device}=fixture('sensor','temperature');const rows=equipmentAlarmCoverage({equipment:[device]},['analogHigh','analogLow','qualityAbnormal'].flatMap(kind=>rules(kind)));
  assert.equal(filterCoverage(rows,'','suggestedMissing').length,0);assert.match(rows[0].recommendations.note,/参数|阈值/);
});
function specialized(profileId,roleId,activeValue=false){
  const role=monitoringProfile(profileId).roles.find(role=>role.id===roleId);
  const slot={slotId:'stable',name:'不靠名称识别',allowedPointTypes:[...role.types],unit:role.units[0]};
  const device={equipmentId:'e',name:'专用设备',category:'custom',slots:[slot],pointBindings:[{slotId:'stable',pointId:'p'}],auxiliaryMonitoring:{...createMonitoring(profileId),signals:[{role:roleId,slotId:'stable',...(role.types.includes('single_point')?{activeValue}:{})}]}};
  return {device,slot};
}
test('specialized false fire polarity is recognized and opposite enabled rules do not cover it',()=>{
  const {device,slot}=specialized('fireDevice','fire');
  const opposite=[{enabled:true,rule:{pointId:'p',kind:'booleanEquals',booleanValue:true}}];
  const report=slotAlarmRecommendations(device,slot,opposite);
  assert.deepEqual(report.items[0],{kind:'booleanEquals',status:'polarityMismatch',expectedBoolean:false});assert.match(report.note,/原值 false/);
  assert.equal(filterCoverage(equipmentAlarmCoverage({equipment:[device]},opposite),'','suggestedMissing').length,1);
  opposite.push({enabled:true,rule:{pointId:'p',kind:'booleanEquals',booleanValue:false}});
  assert.equal(slotAlarmRecommendations(device,slot,opposite).items[0].status,'visible');
});
test('video and patrol offline suggestion inverts confirmed online polarity',()=>{
  for(const profile of ['camera','patrol'])for(const activeValue of [true,false]){
    const {device,slot}=specialized(profile,'online',activeValue),report=slotAlarmRecommendations(device,slot,[]);
    assert.equal(report.items[0].expectedBoolean,!activeValue);assert.match(report.note,/离线/);
  }
  for(const role of ['mainPowerFault','backupPowerFault']){
    const {device,slot}=specialized('fireController',role,false);assert.equal(slotAlarmRecommendations(device,slot,[]).items[0].expectedBoolean,false);
  }
});
test('professional roles suggest explicit direction without thresholds or generic-card fallback',()=>{
  for(const [profile,role,kinds] of [['fireWater','pressure',['analogLow','qualityAbnormal']],['transformer','hydrogen',['analogHigh','qualityAbnormal']],['gis','density',['analogHigh','analogLow','qualityAbnormal']],['dcPower','voltage',['analogHigh','analogLow','qualityAbnormal']]]){
    const f=specialized(profile,role);assert.deepEqual(slotAlarmRecommendations(f.device,f.slot,[]).items.map(item=>item.kind),kinds);
  }
  for(const [profile,role] of [['access','open'],['intrusion','armed'],['patrol','result'],['breaker','operationCount'],['fireDevice','started']]){
    const f=specialized(profile,role);assert.deepEqual(slotAlarmRecommendations(f.device,f.slot,[]).items,[]);
  }
});
test('invalid specialized role never falls back to same-named legacy semantics',()=>{
  const {device,slot}=specialized('fireDevice','fire');device.category='smoke';slot.name='报警';
  for(const mutate of [d=>d.auxiliaryMonitoring.profileId='missing',d=>d.auxiliaryMonitoring.signals[0].activeValue=undefined,d=>d.auxiliaryMonitoring.signals.push({...d.auxiliaryMonitoring.signals[0]}),d=>d.slots[0].unit='V']){
    const changed=structuredClone(device);mutate(changed);assert.deepEqual(slotAlarmRecommendations(changed,changed.slots[0],[]).items,[]);
  }
});
test('fire communication abnormal alarm inverts explicit online polarity and feedback is not a fire alarm',()=>{
  for(const activeValue of [true,false]){
    const {device,slot}=specialized('fireController','online',activeValue);
    const opposite=[{enabled:true,rule:{kind:'booleanEquals',booleanValue:activeValue}}];
    const report=slotAlarmRecommendations(device,slot,opposite);
    assert.equal(report.items[0].expectedBoolean,!activeValue);assert.equal(report.items[0].status,'polarityMismatch');
    assert.match(report.note,/通信异常/);
  }
  const {device,slot}=specialized('fireDevice','feedback',true);
  assert.deepEqual(slotAlarmRecommendations(device,slot,[]).items,[]);
});
