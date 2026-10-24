import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,validateRule,validConnectionEvidence,validateState,validateAlarmHistoryPage,withSeverity} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
const rule={...createRule('p','r'),nodeId:'node',pointId:'point',bindingId:'binding',channelId:'channel',ruleId:'rule',schemaVersion:6,kind:'nodeConnectionLost',severity:'warning',guidance:'核对节点连接',activationDelayMillis:1000};
const connection={schemaVersion:1,runtimeId:'runtime',sessionEpoch:'7',connected:false,observedTime:{seconds:'100',nanos:0},disconnectReason:'transport_disconnected'};
const identity={projectId:'p',nodeId:'node',instanceId:'runtime',configRevision:'r',streamId:'node-connection'};
const state={rowVersion:'3',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occurrence',lastPoint:null,lastSequence:'7',identity,connection};
const response=body=>({ok:true,status:200,json:async()=>body});
test('connection rules require explicit v6 severity and safe delay without fake point conditions',()=>{
 assert.deepEqual(validateRule(rule),[]);assert.deepEqual(validateRule(withSeverity(rule,'major')),[]);
 for(const patch of [{schemaVersion:4},{activationDelayMillis:99},{recoveryDelayMillis:1},{severity:''},{threshold:1}])assert.ok(validateRule({...rule,...patch}).length);
 assert.equal(validConnectionEvidence(connection),true);
 for(const patch of [{sessionEpoch:'07'},{sessionEpoch:'0'},{connected:true},{disconnectReason:'device_offline'},{observedTime:null},{extra:true}])assert.equal(validConnectionEvidence({...connection,...patch}),false);
});
test('current state requires connection evidence and null point, normal rules cannot smuggle it',()=>{
 assert.ok(validateState(state,rule));
 for(const patch of [{lastPoint:{}},{lastSequence:'8'},{connection:{...connection,runtimeId:'other'}},{identity:{...identity,streamId:'point-stream'}}])assert.equal(validateState({...state,...patch},rule),false);
 assert.equal(validateState(state,{...rule,kind:'booleanEquals'}),false);
});
test('current states client retains committed occurrence while independent connection status changes',async()=>{
 const body={schemaVersion:1,projectId:'p',configRevision:'r',states:[{rule,state,nodeConnection:{schemaVersion:1,status:'connected',sessionEpoch:'8',observedTime:{seconds:'102',nanos:0}}}]};
 const client=createAlarmClient({projectId:'p'},async()=>response(body));
 const result=await client.states();assert.equal(result.states[0].state.active,true);assert.equal(result.states[0].state.lastPoint,null);
 body.states[0].state={...state,lastPoint:{value:true}};await assert.rejects(()=>client.states(),/未通过校验/);
});
test('history validates separate center evidence, delay and authorization anchor without point or quality',()=>{
 const query={pointId:'point',from:{seconds:'99',nanos:0},through:{seconds:'104',nanos:0},timeBasis:'received'};
 const transition={transitionId:'transition',occurrenceId:'occurrence',projectId:'p',ruleId:'rule',ruleVersion:'v1',configRevision:'r',pointId:'point',kind:'activated',inputId:'node-connection-delay',operatorId:'',sequence:'7',identity,point:null,processedTime:{seconds:'101',nanos:0},connection};
 const body={schemaVersion:1,projectId:'p',pointId:'point',filters:{from:query.from,through:query.through,timeBasis:'received',configRevision:null,ruleId:null,transitionKind:null,afterOrdinal:'0',limit:100},events:[{ordinal:'1',rule,transition}],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};
 assert.ok(validateAlarmHistoryPage(body,'p',query));
 for(const patch of [{point:{}},{processedTime:{seconds:'100',nanos:0}},{connection:{...connection,disconnectReason:'configuration_changed'}},{sequence:'8'}]){
  const changed=structuredClone(body);Object.assign(changed.events[0].transition,patch);assert.equal(validateAlarmHistoryPage(changed,'p',query),false);
 }
});
