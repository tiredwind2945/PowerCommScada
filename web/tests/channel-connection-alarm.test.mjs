import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {validateRule,validateState,validConnectionEvidence,validateAlarmHistoryPage,withSeverity,ordinaryCombinationSource} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {equipmentAlarmCoverage} from '../features/alarms/coverage.mjs';
import {alarmConditionSummary} from '../features/alarms/summary.mjs';
const fixture=JSON.parse(readFileSync(new URL('../../tests/fixtures/channel-connection-alarm.json',import.meta.url),'utf8'));
const {rule,state,transition}=fixture;
test('channel loss requires explicit v9, cannot become a point condition or composite source',()=>{
 assert.deepEqual(validateRule(rule),[]);assert.deepEqual(validateRule(withSeverity(rule,'major')),[]);
 for(const patch of [{schemaVersion:6},{kind:'nodeConnectionLost'},{severity:''},{activationDelayMillis:99},{recoveryDelayMillis:1},{threshold:1},{inhibition:{ruleId:'gate',pointId:'g',bindingId:'b',channelId:'c'}}])assert.ok(validateRule({...rule,...patch}).length);
 assert.equal(ordinaryCombinationSource(rule),false);assert.match(alarmConditionSummary(rule),/采集通道明确断开/);
});
test('committed channel proof retains exact sequence/generation and validates every source scope',()=>{
 assert.ok(validateState(state,rule));assert.ok(validConnectionEvidence(state.connection,rule));
 assert.equal(state.connection.channel.sequence,'9007199254740993');assert.equal(state.connection.channel.channel.generation,'9007199254740995');
 for(const patch of [{lastPoint:{}},{lastSequence:'7'},{identity:{...state.identity,streamId:'node-connection'}}])assert.equal(validateState({...state,...patch},rule),false);
 for(const key of ['projectId','nodeId','configRevision']){const bad=structuredClone(state);bad.connection.channel[key]='other';assert.equal(validateState(bad,rule),false);}
 const bad=structuredClone(state);bad.connection.channel.channel.channelId='other';assert.equal(validateState(bad,rule),false);
 assert.equal(validateState(state,{...rule,kind:'nodeConnectionLost'}),false);
});
test('unknown evidence retains durable occurrence and acknowledgement independently of current diagnostics',async()=>{
 const retained={...state,synchronized:false,indeterminate:true,acknowledged:true,acknowledgedBy:'operator',acknowledgementId:'ack',acknowledgedTime:{seconds:'102',nanos:0}};
 const body={schemaVersion:1,projectId:'project',configRevision:'revision',states:[{rule,state:retained}]};
 const client=createAlarmClient({projectId:'project'},async()=>({ok:true,status:200,json:async()=>body}));
 const result=await client.states();assert.equal(result.states[0].state.active,true);assert.equal(result.states[0].state.acknowledged,true);
 const invalid=structuredClone(state.connection);invalid.channel.channel.state='stopped';assert.equal(validConnectionEvidence(invalid,rule),false);
 invalid.disconnectReason='configuration_changed';assert.ok(validConnectionEvidence(invalid,rule));
});
test('history verifies original channel evidence and center phase delay without inventing source event time',()=>{
 const query={pointId:'point',from:{seconds:'99',nanos:0},through:{seconds:'104',nanos:0},timeBasis:'received'};
 const body={schemaVersion:1,projectId:'project',pointId:'point',filters:{...query,configRevision:null,ruleId:null,transitionKind:null,afterOrdinal:'0',limit:100},events:[{ordinal:'1',rule,transition}],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};delete body.filters.pointId;
 assert.ok(validateAlarmHistoryPage(body,'project',query));
 for(const patch of [{point:{}},{sequence:'7'},{inputId:'node-connection-delay'},{processedTime:{seconds:'100',nanos:0}}]){
  const bad=structuredClone(body);Object.assign(bad.events[0].transition,patch);assert.equal(validateAlarmHistoryPage(bad,'project',query),false);
 }
 const bad=structuredClone(body);bad.events[0].transition.connection.channel.sequence=9007199254740993;assert.equal(validateAlarmHistoryPage(bad,'project',query),false);
});
test('channel diagnostics do not count as device point alarm coverage',()=>{
 const directory={equipment:[{equipmentId:'device',name:'设备',slots:[{slotId:'alarm',name:'告警',required:true}],pointBindings:[{slotId:'alarm',pointId:'point'}]}]};
 const rows=equipmentAlarmCoverage(directory,[{rule,enabled:true}]);assert.equal(rows[0].status,'unseen');assert.equal(rows[0].rules.length,0);
});
