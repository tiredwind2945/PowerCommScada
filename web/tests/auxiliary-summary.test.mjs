import test from 'node:test';
import assert from 'node:assert/strict';
import {compactSignalLabel,binarySignalPresentation,compactPointTime} from '../prototypes/aux-control-review/summary-presentation.mjs';
const bit=(value,current=true)=>({valueKind:'singlePoint',value:String(value),current});
test('approved signal vocabulary separates operating state, mode and faults',()=>{
  assert.deepEqual(binarySignalPresentation(bit(true),'运行状态'),{role:'operation',active:true,text:'运行中'});
  assert.deepEqual(binarySignalPresentation(bit(false),'运行状态'),{role:'operation',active:false,text:'已停止'});
  assert.equal(binarySignalPresentation(bit(true),'自动模式').text,'自动');
  assert.equal(binarySignalPresentation(bit(false),'自动模式').text,'手动');
  assert.equal(binarySignalPresentation(bit(true),'设备故障').role,'fault');
});
test('stale booleans and invalid values cannot assert running, mode or faults',()=>{
  assert.deepEqual(binarySignalPresentation(bit(true,false),'运行状态'),{role:'operation',active:null,text:'未知'});
  assert.equal(binarySignalPresentation(bit(false,false),'自动模式').text,'模式未知');
  assert.equal(binarySignalPresentation(bit(true,false),'设备故障').active,null);
  assert.equal(binarySignalPresentation({...bit(true),value:'1'},'设备故障').active,null);
});
test('text, double points, arbitrary labels and equipment names cannot become binary signal roles',()=>{
  assert.equal(binarySignalPresentation({...bit(true),valueKind:'text'},'设备故障'),null);
  assert.equal(binarySignalPresentation({...bit(true),valueKind:'doublePoint'},'运行状态'),null);
  assert.equal(binarySignalPresentation(bit(false),'故障复归'),null);
  assert.equal(binarySignalPresentation(bit(true),'控制室空调'),null);
  assert.equal(binarySignalPresentation(bit(true),'constructor'),null);
});
test('only the exact repeated equipment prefix is removed from configured signal labels',()=>{
  assert.equal(compactSignalLabel('控制室空调','控制室空调 · 运行状态'),'运行状态');
  assert.equal(compactSignalLabel('控制室空调','控制室空调联动运行状态'),'控制室空调联动运行状态');
  assert.equal(compactSignalLabel('风机','别处风机 · 设备故障'),'别处风机 · 设备故障');
});
test('compact point time truncates to milliseconds without changing seconds or source trust',()=>{
  assert.equal(compactPointTime('2026-10-16 13:50:55.453000000 UTC · 毫秒精度 · 可信'),'2026-10-16 13:50:55.453 UTC · 毫秒精度 · 可信');
  assert.equal(compactPointTime('1969-12-31 23:59:59.999999999 UTC · 纳秒精度 · 不可信'),'1969-12-31 23:59:59.999 UTC · 纳秒精度 · 不可信');
  assert.equal(compactPointTime('1970-01-01 00:00:00.000000017 UTC'),'1970-01-01 00:00:00.000 UTC');
});
test('compact point time preserves absent, invalid and exact out-of-calendar fallbacks',()=>{
  for(const text of ['缺失','未提供','—','时间格式无效','秒 9223372036854775807 · 纳秒 999999999 · 精度未知 · 可信','2026-10-16 13:50:55.453 UTC'])assert.equal(compactPointTime(text),text);
});
