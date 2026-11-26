import test from 'node:test';
import assert from 'node:assert/strict';
import {v2Snapshot} from '../features/auxiliary/v2/project-snapshot.mjs';
import {sectionForModule,sectionForDevice,sectionDevices,auxiliarySections} from '../features/auxiliary/v2/navigation.mjs';
import {monitoringItem} from '../features/auxiliary/v2/monitoring-presentation.mjs';
import {buildStationRegions} from '../features/auxiliary/v2/station-regions.mjs';
const device=(overrides={})=>({id:'door1',name:'空调01',module:'security',status:'normal',readings:[],card:{type:{id:'door',roles:[{id:'open',current:true,type:'singlePoint'}]},sample:{values:{open:false},thresholds:{}}},...overrides});
const snapshot=devices=>({projectId:'p',revisionId:'r',sites:{s:{modules:['security']}},devices,alarms:[]});
test('v2 uses published typed roles, preserves identity and does not infer devices or control permissions from names',()=>{
 const input=snapshot([device()]),next=v2Snapshot(input),d=next.devices[0];
 assert.equal(d.id,'door1');assert.equal(d.type,'door');assert.equal(d.value,'关闭');assert.equal(d.control.writable,false);assert.deepEqual(d.history,[]);assert.equal(input.devices[0].value,undefined);
});
test('missing or stale typed roles never become an observed off state or a numeric zero',()=>{
 const d=v2Snapshot(snapshot([device({status:'offline',card:{type:{id:'door',roles:[{id:'open',current:false}]},sample:{values:{open:false}}}})])).devices[0];
 assert.equal(d.value,'待同步');assert.equal(d.quality,'unknown');assert.equal(d.temperature,null);assert.equal(d.control.writable,false);
});
test('monitoring thresholds and numbers come only from current published roles',()=>{
 const d=v2Snapshot(snapshot([device({module:'monitoring',card:{type:{id:'oil',roles:[{id:'temperature',type:'analog',current:true,unit:'℃'}]},sample:{values:{temperature:0},thresholds:{temperature:{value:85}}}}})])).devices[0];
 assert.equal(d.value,0);assert.equal(d.unit,'℃');assert.equal(d.limits.value.upper,85);assert.equal(d.temperature,0);
});
test('coincidental legacy demo IDs cannot assign a real device to the example transformer',()=>{
 const d=v2Snapshot(snapshot([device({id:'oil1',module:'monitoring',name:'独立油温仪',card:{type:{id:'oil',roles:[]},sample:{values:{}}}})])).devices[0];
 assert.equal(monitoringItem(d).object,'独立油温仪');
 const regions=buildStationRegions([d],[],{production:true});assert.equal(regions.outdoor.find(r=>r.key==='transformers').total,0);assert.equal(regions.building.total,1);
});
test('v2 fixes eight business modules and keeps legacy categories reachable in their actual sections',()=>{
 assert.deepEqual(auxiliarySections.map(s=>[s.id,s.label]),[['environment','环境监控'],['monitoring','在线监测'],['security','安全防卫'],['fire','火灾消防'],['water','给排水监控'],['lighting','灯光控制'],['emergency','应急照明'],['inspection','智能巡视']]);
 assert.equal(sectionForModule('monitoring'),'monitoring');assert.equal(sectionForModule('equipment'),'monitoring');
 assert.equal(sectionForDevice({module:'water',type:'level'}),'water');
 const devices=['environment','monitoring','security','fire','water','lighting','power','general'].map((module,id)=>({id,module}));
 const enabled=devices.map(d=>d.module),members=auxiliarySections.flatMap(s=>sectionDevices(devices,s.id,enabled));
 assert.deepEqual(members.map(d=>d.id).sort(),devices.map(d=>d.id).sort());
 assert.deepEqual(sectionDevices(devices,'water',enabled).map(d=>d.module),['water']);
 assert.deepEqual(sectionDevices(devices,'monitoring',enabled).map(d=>d.module),['monitoring','power','general']);
 assert.deepEqual(auxiliarySections.filter(s=>s.deferred).map(s=>s.id),['emergency','inspection']);
});

test('UPS voltage and load never assert a supply mode without an explicit published role',()=>{
 const d=v2Snapshot(snapshot([device({module:'monitoring',card:{type:{id:'ups',roles:[{id:'outputVoltage',name:'输出电压',type:'analog',current:true,unit:'V'}]},sample:{values:{outputVoltage:230}}}})])).devices[0];
 const item=monitoringItem(d);assert.equal(d.type,'quantity');assert.equal(item.metric,'输出电压');assert.equal(item.reading,'230');assert.equal(item.unit,'V');
});

test('exact integer strings retain all digits and do not participate in rounded threshold comparisons',()=>{
 const value='9007199254740993',d=v2Snapshot(snapshot([device({module:'monitoring',card:{type:{id:'oil',roles:[{id:'temperature',name:'量测',type:'analog',current:true,unit:'℃'}]},sample:{values:{temperature:value},thresholds:{temperature:{value:10}}}}})])).devices[0];
 const item=monitoringItem(d);assert.equal(item.reading,value);assert.equal(item.insight.available,false);assert.equal(d.temperature,null);
});
