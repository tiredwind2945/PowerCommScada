import test from 'node:test';
import assert from 'node:assert/strict';
import {planCollectorEquipment} from '../features/screens/collector-equipment.mjs';
import {createDirectory} from '../features/equipment/model.mjs';

const rows=[{key:'one',code:'B11',line:'A线',branchBox:'F02',equipmentId:'',bindings:{},variant:'dual',notApplicable:[]},
 {key:'two',code:'B16',line:'A线',branchBox:'F02',equipmentId:'',bindings:{},variant:'dual',notApplicable:[]}];
test('creates stable station and equipment identities and reuses them without modifying the directory',()=>{
 const original=createDirectory('project-1'),first=planCollectorEquipment(original,'测试站',rows);
 assert.equal(original.stations.length,0);assert.equal(first.directory.stations.length,1);assert.equal(first.created,2);
 assert.equal(first.rows[0].equipmentId,first.directory.equipment[0].equipmentId);
 const second=planCollectorEquipment(first.directory,' 测试站 ',rows);
 assert.equal(second.changed,false);assert.equal(second.created,0);assert.equal(second.rows[0].equipmentId,first.rows[0].equipmentId);
 assert.deepEqual(second.directory,first.directory);
});
test('rejects placeholders, duplicate codes and mismatched existing identities',()=>{
 const original=createDirectory('project-1');
 assert.throws(()=>planCollectorEquipment(original,'测试站',[{...rows[0],code:'设备1',codeNeedsConfirmation:true}]),/真实编号/);
 assert.throws(()=>planCollectorEquipment(original,'测试站',[rows[0],{...rows[1],code:'b11'}]),/编号重复/);
 const first=planCollectorEquipment(original,'测试站',rows);
 assert.throws(()=>planCollectorEquipment(first.directory,'测试站',[{...rows[0],equipmentId:first.rows[1].equipmentId}]),/身份/);
 assert.throws(()=>planCollectorEquipment({...first.directory,stations:[...first.directory.stations,{...first.directory.stations[0],stationId:'other'}]},'测试站',rows),/同名站点/);
});
test('new equipment keeps the explicit measurement binding; existing equipment remains unchanged',()=>{
 const input=[{...rows[0],bindings:{voltage:{nodeId:'node-1',pointId:'point-1',property:'value',unit:'kV',decimals:2,states:[]}}}];
 const first=planCollectorEquipment(createDirectory('project-1'),'测试站',input),equipment=first.directory.equipment[0];
 assert.equal(equipment.slots[0].name,'电压');assert.deepEqual(equipment.slots[0].allowedPointTypes,['analog']);
 assert.equal(equipment.pointBindings[0].pointId,'point-1');assert.equal(equipment.pointBindings[0].slotId,equipment.slots[0].slotId);
 const again=planCollectorEquipment(first.directory,'测试站',[{...input[0],bindings:{}}]);
 assert.deepEqual(again.directory.equipment[0],equipment);
});
