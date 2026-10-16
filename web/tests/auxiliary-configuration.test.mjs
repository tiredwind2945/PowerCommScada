import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions,configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {cardBindingReport,cardTypeChange} from '../features/auxiliary/device-cards/configuration.mjs';
import {enabledModulesFor} from '../features/auxiliary/model.mjs';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
const directory=()=>({schemaVersion:1,projectId:'p1',stations:[{stationId:'station',name:'站点',code:'',description:''}],areas:[],equipment:[{equipmentId:'door',stationId:'station',areaId:'',name:'门磁',code:'',description:'',category:'aux.door.v1',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[{slotId:'open',name:'门开启',allowedPointTypes:['single_point'],unit:'',required:true}],pointBindings:[{bindingId:'binding-open',slotId:'open',pointId:'point-open'}]}]});
test('legacy module derivation, explicit empty and enabled empty modules have distinct persistent semantics',()=>{
 const d=directory();assert.deepEqual(enabledModulesFor(d),['security']);assert.deepEqual(validateDirectory(d),[]);
 d.auxiliaryPresentation={schemaVersion:1,enabledModules:[]};assert.deepEqual(validateDirectory(d),[]);assert.deepEqual(enabledModulesFor(d),[]);
 assert.deepEqual(projectAuxiliarySnapshot({directory:d,revisionId:'r1'}).sites.station.modules,[]);
 d.auxiliaryPresentation.enabledModules=['water','security'];const snapshot=projectAuxiliarySnapshot({directory:d,revisionId:'r1'});
 assert.deepEqual(snapshot.sites.station.modules,['security','water']);assert.equal(snapshot.devices.length,1,'hiding presentation never deletes a configured device');
});
test('invalid module keys, duplicates, unknown fields and versions are rejected',()=>{
 for(const value of [null,{schemaVersion:1,enabledModules:['water','water']},{schemaVersion:1,enabledModules:['unknown']},{schemaVersion:2,enabledModules:[]},{schemaVersion:1,enabledModules:[],extra:true}]){const d=directory();d.auxiliaryPresentation=value;assert.ok(validateDirectory(d).length);}
});
test('hiding every module retains recovered pending alarms and stable point identities',()=>{
 const d=directory();d.auxiliaryPresentation={schemaVersion:1,enabledModules:[]};const alarms=[{rule:{ruleId:'alarm1',kind:'singlePoint',pointId:'point-open'},state:{active:false,occurrenceId:'occ1',acknowledged:false,synchronized:true,indeterminate:false}}];
 const snapshot=projectAuxiliarySnapshot({directory:d,revisionId:'r1',alarms});assert.equal(snapshot.alarms.length,1);assert.equal(snapshot.devices[0].readings[0].pointId,'point-open');
});
test('binding checks distinguish unread, missing, duplicate role, mismatched declaration and actual point',()=>{
 const d=directory().equipment[0],point={id:'point-open',name:'开门信号',type:'single_point',unit:''};
 assert.equal(cardBindingReport(d)[0].status,'绑定点尚未核验');assert.equal(cardBindingReport(d,[],{complete:true})[0].status,'绑定点不存在');
 assert.equal(cardBindingReport(d,[point])[0].status,'已核验');assert.equal(cardBindingReport(d,[{...point,type:'double_point'}])[0].status,'绑定点类型或单位不符');
 const duplicate=structuredClone(d);duplicate.slots.push({...duplicate.slots[0],slotId:'open2'});assert.equal(cardBindingReport(duplicate,[point])[0].status,'角色槽重名');
 const wrong=structuredClone(d);wrong.slots[0].unit='V';assert.equal(cardBindingReport(wrong,[point])[0].status,'角色类型或单位不符');
});
test('type change preview does not mutate equipment; explicit application preserves all existing identities and bindings',()=>{
 const d=directory().equipment[0],before=structuredClone(d),plan=cardTypeChange(d,'pump');assert.equal(plan.to,'aux.pump.v1');assert.equal(plan.retained[0].slotId,'open');assert.deepEqual(d,before);
 let next=0;const changed=configureCardType(d,'pump',()=>`slot-${++next}`);assert.deepEqual(changed.pointBindings,d.pointBindings);assert.deepEqual(changed.slots[0],d.slots[0]);assert.equal(changed.configurationStatus,'pending');assert.equal(changed.category,'aux.pump.v1');
 for(const type of cardDefinitions)assert.match(type.category,/\.v1$/,'no implicit latest-version upgrade');
});
