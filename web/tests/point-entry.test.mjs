import test from 'node:test';
import assert from 'node:assert/strict';
import {canInsertPoint,createPointEntry,maintenancePointTypeLabel,suggestedPointAddress} from '../features/points/point-entry.mjs';
const reference={id:'old',name:'旧点',type:'analog',unit:'kV',inputs:[{bindingId:'a',channelId:'channel-a',ioa:100,typeId:13,enabled:false},{bindingId:'b',channelId:'channel-b',ioa:200,typeId:36,enabled:true}],historyPolicy:{preserve:'old'},stateSemantics:{preserve:'old'}};
test('new entry preselects the only available channel and requires an explicit address',()=>{
 const point=createPointEntry({channelOptions:[{id:'channel-a',name:'装置一'}],makeId:p=>p+'-new'});
 assert.equal(point.inputs[0].channelId,'channel-a');assert.equal(point.inputs[0].typeId,1);assert.equal(point.inputs[0].ioa,'');assert.equal(point.name,'');
 assert.equal(createPointEntry({channelOptions:[{id:'a'},{id:'b'}],makeId:p=>p}).inputs[0].channelId,'');
});
test('insertion carries channel/type/unit but creates independent point and binding identities',()=>{
 const original=structuredClone(reference),point=createPointEntry({reference,channelId:'channel-b',makeId:p=>p+'-new'});
 assert.equal(point.id,'p-new');assert.equal(point.inputs[0].bindingId,'b-new');assert.equal(point.inputs[0].channelId,'channel-b');assert.equal(point.inputs[0].typeId,36);assert.equal(point.unit,'kV');assert.equal(point.type,'analog');
 assert.equal(point.inputs[0].ioa,'');assert.equal(point.name,'');assert.equal(point.historyPolicy,null);assert.equal(point.stateSemantics,undefined);assert.equal(point.inputs[0].enabled,true);assert.deepEqual(reference,original);
});
test('insertion supports counter inputs and rejects unsupported or out-of-scope rows',()=>{
 assert.equal(createPointEntry({reference:{...reference,type:'counter',inputs:[{...reference.inputs[0],typeId:15}]},makeId:p=>p}).inputs[0].typeId,15);
 assert.equal(canInsertPoint({...reference,inputs:[]}),false);assert.equal(canInsertPoint(reference,'other'),false);assert.equal(canInsertPoint({...reference,type:'enumeration'}),false);
 assert.throws(()=>createPointEntry({reference,channelId:'other'}),/IEC 104/);
});
test('local insertion automatically places the new input after its reference',()=>{
 const point=createPointEntry({reference,channelId:'channel-b',makeId:p=>p+'-new',automaticAddress:true});
 assert.equal(point.inputs[0].ioa,201);assert.equal(maintenancePointTypeLabel('single_point'),'单点遥信');assert.equal(maintenancePointTypeLabel('double_point'),'双点遥信');
 assert.throws(()=>createPointEntry({reference:{...reference,inputs:[{...reference.inputs[0],ioa:0xffffff}]},channelId:'channel-a',makeId:p=>p,automaticAddress:true}),/上限|无法继续/);
});
test('new entries can start in the active type and default empty groups to one',()=>{
 const point=createPointEntry({type:'analog',channelId:'c1',makeId:p=>p});
 assert.equal(point.type,'analog');assert.equal(point.inputs[0].typeId,13);
 assert.equal(suggestedPointAddress({c1:{signal:9,measurement:4}},'c1','double_point'),9);
 assert.equal(suggestedPointAddress({c1:{signal:9}},'c1','analog'),1);
 assert.equal(suggestedPointAddress({c1:{counter:''}},'c1','counter'),'');
 assert.equal(suggestedPointAddress({},'','analog'),'');
});
