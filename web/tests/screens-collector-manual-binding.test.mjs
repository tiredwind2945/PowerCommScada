import test from 'node:test';
import assert from 'node:assert/strict';
import {collectorManualBinding,collectorSlotIncomplete,collectorSlots} from '../features/screens/collector-binding.mjs';
import {matchCollectorMeasurements} from '../features/screens/collector-match.mjs';
import {generateCollectorPack} from '../features/screens/collector-generator.mjs';

test('manual association checks point type without guessing switch states',()=>{
 const voltage={id:'p-v',type:'analog',unit:'kV'};
 assert.equal(collectorManualBinding('voltage',voltage,'n1').pointId,'p-v');
 assert.throws(()=>collectorManualBinding('voltage',{...voltage,unit:'V'},'n1'),/单位不匹配/);
 assert.throws(()=>collectorManualBinding('voltage',{...voltage,type:'single_point'},'n1'),/模拟量/);
 for(const type of ['single_point','double_point','enumeration']) {
  const binding=collectorManualBinding('isolator',{id:'p-s',type,unit:''},'n1');
  assert.equal(binding.pointId,'p-s');assert.deepEqual(binding.states,[]);
  assert.equal(collectorSlotIncomplete({bindings:{isolator:binding}},'isolator'),false);
 }
});

test('suppressed manual removal survives explicit and save-time automatic matching',()=>{
 const row={key:'d1',code:'A01',line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:[]};
 const point={id:'p1',name:'测试站 A01 电压',type:'analog',unit:'kV'},authorized={pointId:'p1',nodes:['n1']};
 const blocked=new Set([JSON.stringify(['d1','voltage'])]);
 assert.equal(matchCollectorMeasurements('测试站',[row],[point],[authorized],blocked).matched,0);
 assert.equal(matchCollectorMeasurements('测试站',[row],[point],[authorized]).matched,1);
 const manual=collectorManualBinding('voltage',{...point,id:'p2'},'n1');
 assert.equal(matchCollectorMeasurements('测试站',[{...row,bindings:{voltage:manual}}],[point],[authorized]).rows[0].bindings.voltage.pointId,'p2');
});

test('not-applicable and mapped slots reflect generation readiness without guessing statuses',()=>{
 const row={key:'d1',code:'A01',line:'线路1',branchBox:'',equipmentId:'',variant:'single',bindings:{},notApplicable:['isolator']};
 assert.equal(collectorSlots(row).length,7);assert.equal(collectorSlotIncomplete(row,'isolator'),false);
 assert.equal(collectorSlots({...row,variant:'dual'}).length,9);
 const pack=generateCollectorPack({projectId:'project-1',prefix:'manual',stationName:'测试站',rows:[row]});
 assert.ok(!pack.issues.some(issue=>issue.includes('高压刀闸')));
});
