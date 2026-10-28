import test from 'node:test';
import assert from 'node:assert/strict';
import {overviewInventory,renderOverviewV2} from '../features/auxiliary/overview-v2.mjs';
import {equipmentControlTargets} from '../features/control/equipment-scope.mjs';
const devices=[{id:'a',module:'lighting',room:'真实区域',value:'关闭',readings:[{current:true}]},{id:'b',module:'lighting',readings:[{current:false}]},{id:'c',module:'fire',readings:[]}];
test('inventory distinguishes missing and stale readings from current and never guesses alarms',()=>{
 assert.deepEqual(overviewInventory(devices,{alarmReady:true}),{total:3,unknown:2,current:1,alarmsKnown:true});
 for(const flags of [{},{alarmReady:true,alarmUncertain:true},{alarmReady:true,preview:true}])assert.equal(overviewInventory(devices,flags).alarmsKnown,false);
});
test('scoped controls require exact published equipment ownership, never point/name inference',()=>{
 const targets=[{targetId:'1',equipmentId:'a'},{targetId:'2',equipmentId:'ab'},{targetId:'3',equipmentId:''},{targetId:'4',pointId:'a'}];
 assert.deepEqual(equipmentControlTargets(targets,'a'),[targets[0]]);
 assert.deepEqual(equipmentControlTargets(targets,'missing'),[]);
 assert.equal(equipmentControlTargets(targets),targets);
});
test('overview uses supplied map and actual identities and shows unknown alarm state',()=>{
 const html=renderOverviewV2({devices,snapshot:{},esc:v=>String(v??'').replaceAll('<','&lt;').replaceAll('"','&quot;'),statusBadge:()=>'<span>待核验</span>',deviceName:d=>d.id,pending:[],alarmItem:()=>'',map:'<div data-aux-overview-root></div>',scopeSwitch:'',environment:'',monitoring:'',canConfigure:false,canControl:false});
 assert.match(html,/data-aux-overview-root/);assert.match(html,/告警数据待同步/);assert.match(html,/v2-light-grid/);assert.match(html,/真实区域/);assert.doesNotMatch(html,/data-device-control|data-action="config"|当前无待确认告警/);
});

test('overview puts abnormal and unknown devices before healthy entries without mutating input',async()=>{
 const {overviewPriority}=await import('../features/auxiliary/overview-v2.mjs');
 const input=[{id:'ok',status:'normal'},{id:'lost',status:'offline'},{id:'alarm',status:'danger'}];
 assert.deepEqual(overviewPriority(input).map(d=>d.id),['alarm','lost','ok']);
 assert.deepEqual(input.map(d=>d.id),['ok','lost','alarm']);
});
