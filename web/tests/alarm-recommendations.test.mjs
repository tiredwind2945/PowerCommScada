import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions} from '../features/auxiliary/device-cards/definitions.mjs';
import {slotAlarmRecommendations} from '../features/alarms/recommendations.mjs';
import {equipmentAlarmCoverage,filterCoverage} from '../features/alarms/coverage.mjs';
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
