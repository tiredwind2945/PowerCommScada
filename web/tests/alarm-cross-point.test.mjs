import test from 'node:test';import assert from 'node:assert/strict';
import {a,b,rule,record,transition} from './fixtures/alarm-cross-point.mjs';
import {validateRule,validateState,withCrossPoint,sameAlarmRule,compositeEvidence,validateAlarmHistoryPage} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {currentReminderCandidates} from '../features/alarms/reminder.mjs';
test('cross-point reference encoding and equality preserve ordinary source IDs',()=>{
 assert.deepEqual(validateRule(rule),[]);assert.deepEqual(validateRule(withCrossPoint({...a,ruleId:'new'},[a,b])),[]);
 assert.equal(sameAlarmRule(rule,structuredClone(rule)),true);
 for(const patch of [{schemaVersion:7},{activationDelayMillis:1},{inputs:[]},{inputs:[rule.inputs[0],rule.inputs[0]]},{inhibition:{}},{conditions:[]}])assert.ok(validateRule({...rule,...patch}).length);
 const changed=structuredClone(rule);changed.inputs[1].bindingId='other';assert.equal(sameAlarmRule(rule,changed),false);
});
test('typed evidence retains integer precision and original anchor and trigger clocks',()=>{
 assert.equal(validateState(record.state,rule),true);const proof=compositeEvidence(record.state.composite,rule,record.state.identity,'2');
 assert.equal(proof.condition,true);assert.equal(proof.anchor.receivedTime.seconds,'100');assert.equal(proof.received.seconds,'101');
 assert.equal(record.state.composite.inputs[1].state.lastPoint.value.value,'9007199254740993');
 const bad=structuredClone(record);bad.state.composite.inputs[1].state.identity={...bad.state.composite.inputs[1].state.identity,streamId:'other'};assert.equal(validateState(bad.state,rule),false);
 const leaked=structuredClone(record);leaked.state.composite.inputs[1].checkpointBase64='YQ==';assert.equal(validateState(leaked.state,rule),false);
 const old=structuredClone(record);old.state.lastSequence='1';assert.equal(validateState(old.state,rule),false);
});
test('ANY never hides an unknown source; current reminders follow combined certainty',()=>{
 const any=structuredClone(record);any.rule.combination='any';const source=any.state.composite.inputs[1].state;source.lastPoint.quality.validity='bad';source.indeterminate=true;
 assert.equal(validateState(any.state,any.rule),false);any.state.indeterminate=true;assert.equal(validateState(any.state,any.rule),true);
 assert.equal(currentReminderCandidates([any]).length,0);assert.equal(any.state.active,true);
 const stale=structuredClone(record);stale.state.synchronized=false;stale.state.indeterminate=true;assert.equal(validateState(stale.state,rule),true);
});
test('history uses actual trigger receive time and rejects mismatched source proof',()=>{
 const query={pointId:'point-a',from:{seconds:'101',nanos:0},through:{seconds:'102',nanos:0},timeBasis:'received'};
 const body={schemaVersion:1,projectId:'p',pointId:'point-a',filters:{...query,pointId:undefined,configRevision:null,ruleId:null,transitionKind:null,afterOrdinal:'0',limit:100},events:[{ordinal:'1',rule,transition}],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};delete body.filters.pointId;
 assert.equal(validateAlarmHistoryPage(body,'p',query),true);
 const bad=structuredClone(body);bad.events[0].transition.composite.inputs[1].state.active=false;assert.equal(validateAlarmHistoryPage(bad,'p',query),false);
});
test('current client rejects incomplete composite evidence',async()=>{
 const body={schemaVersion:1,projectId:'p',configRevision:'r',states:[structuredClone(record)]};
 const client=createAlarmClient({projectId:'p'},async()=>({ok:true,status:200,json:async()=>body}));assert.equal((await client.states()).states[0].state.active,true);
 delete body.states[0].state.composite;await assert.rejects(()=>client.states(),/未通过校验/);
});
