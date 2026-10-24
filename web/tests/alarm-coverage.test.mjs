import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentAlarmCoverage,loadAlarmCoverage,filterCoverage} from '../features/alarms/coverage.mjs';
const device=(id,slots,pointBindings=[])=>({equipmentId:id,name:`设备 ${id}`,slots,pointBindings});
const slot=(slotId,required=true)=>({slotId,name:slotId,required});
const binding=(slotId,pointId)=>({slotId,pointId});
const record=(pointId,enabled=true,kind='booleanEquals')=>({rule:{ruleId:`r-${pointId}-${kind}`,pointId,kind},enabled});
test('coverage separates required and optional bindings, absent definitions and visible disabled rules',()=>{
  const directory={equipment:[device('A',[slot('required'),slot('optional',false),slot('missing'),slot('off')],[binding('missing','p1'),binding('off','p2')]),device('B',[])]};
  const original=structuredClone(directory);
  const rows=equipmentAlarmCoverage(directory,[record('p2',false),record('unrelated')]);
  assert.deepEqual(rows.map(row=>row.status),['unboundRequired','unboundOptional','unseen','disabled','noSlots']);
  assert.equal(rows[2].rules.length,0);assert.deepEqual(directory,original);
});
test('shared point preserves both device contexts and all visible conditions without asserting completeness',()=>{
  const directory={equipment:[device('A',[slot('temperature')],[binding('temperature','p')]),device('B',[slot('temperature')],[binding('temperature','p')])]};
  const rules=[record('p',true,'analogHigh'),record('p',false,'analogLow'),record('p',true,'qualityAbnormal')];
  const rows=equipmentAlarmCoverage(directory,rules);
  assert.deepEqual(rows.map(row=>row.status),['configured','configured']);assert.equal(rows[0].rules.length,3);
  assert.deepEqual(filterCoverage(rows,' b ').map(row=>row.equipmentId),['B']);assert.equal(filterCoverage(rows,'temperature','configured').length,2);assert.equal(filterCoverage(rows,'','unseen').length,0);
});
const snapshot=(version='7')=>({projectId:'project',revisionId:'draft',revisionRowVersion:version});
const clients=(equipment={},alarms={})=>[
  {draft:async()=>({...snapshot(),directory:{equipment:[device('A',[slot('state')],[binding('state','p')])]},...equipment})},
  {draft:async()=>({...snapshot(),rules:[record('p')],...alarms})}
];
test('snapshot requires identical project, revision and row version including editor baseline',async()=>{
  assert.equal((await loadAlarmCoverage(...clients(),'7'))[0].status,'configured');
  for(const field of ['projectId','revisionId','revisionRowVersion'])await assert.rejects(loadAlarmCoverage(...clients({[field]:'other'}),'7'),/版本已变化/);
  await assert.rejects(loadAlarmCoverage(...clients(),'8'),/版本已变化/);
});
test('restricted rule response is an unseen result, not proof of no configured rules',async()=>{
  const rows=await loadAlarmCoverage(...clients({}, {rules:[]}),'7');
  assert.equal(rows[0].status,'unseen');
});
test('permission failures and cancellation cannot yield a partial coverage result',async()=>{
  const [equipment,alarms]=clients();
  const forbidden=Object.assign(new Error('禁止读取'),{status:403});
  await assert.rejects(loadAlarmCoverage(equipment,{draft:async()=>{throw forbidden;}},'7'),error=>error===forbidden);
  const controller=new AbortController();controller.abort();
  await assert.rejects(loadAlarmCoverage(equipment,alarms,'7',controller.signal),{name:'AbortError'});
});

test('node connection authorization anchor does not count as device point alarm coverage',()=>{
 const directory={equipment:[device('A',[slot('state')],[binding('state','p')])]};
 for(const kind of ['nodeConnectionLost','crossPoint']){const rows=equipmentAlarmCoverage(directory,[record('p',true,kind)]);
 assert.equal(rows[0].status,'unseen');assert.equal(rows[0].rules.length,0);}
});
