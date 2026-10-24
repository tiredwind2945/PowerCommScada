import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,withSeverity,withCompound,withInhibition,validateRule,sameAlarmRule,inhibitionLabel} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {currentReminderCandidates,createCurrentReminder} from '../features/alarms/reminder.mjs';
const source={...withSeverity(createRule('p','r'),'warning'),ruleId:'maintenance',pointId:'maintenance-point',bindingId:'maintenance-binding',channelId:'channel',nodeId:'node'};
const ordinary={...source,ruleId:'target',pointId:'point',bindingId:'binding'};
const rule=withInhibition(ordinary,source);
const state={rowVersion:'1',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occurrence'};
const record={rule,state,inhibitionStatus:'suppressed'};
test('v7 gate references survive edits and compare by value',()=>{
 assert.deepEqual(validateRule(rule),[]);assert.equal(rule.schemaVersion,7);
 assert.equal(sameAlarmRule(rule,structuredClone(rule)),true);
 assert.equal(sameAlarmRule(rule,{...rule,inhibition:{...rule.inhibition,pointId:'other'}}),false);
 assert.deepEqual(withInhibition(rule,null),ordinary);
 assert.deepEqual(validateRule(withSeverity(rule,'critical')),[]);
 assert.deepEqual(validateRule(withCompound(rule)),[]);
 for(const patch of [{schemaVersion:3},{inhibition:{}},{inhibition:{...rule.inhibition,ruleId:'target'}},{inhibition:{...rule.inhibition,extra:true}},{kind:'nodeConnectionLost'},{kind:'heartbeatTimeout'}])assert.ok(validateRule({...rule,...patch}).length);
});
test('suppressed, unknown and absent condition evidence block sound without removing the occurrence',()=>{
 for(const status of ['suppressed','unknown',undefined])assert.equal(currentReminderCandidates([{...record,inhibitionStatus:status}]).length,0);
 assert.equal(record.state.active,true);assert.equal(record.state.acknowledged,false);
 assert.match(inhibitionLabel(record),/条件抑制中/);
 const reminder=createCurrentReminder();assert.equal(reminder.observe([record],0).sound,false);
 const released={...record,inhibitionStatus:'allowed'};
 assert.equal(reminder.observe([released],100).sound,false);
 assert.equal(reminder.observe([released],200).sound,true);
 assert.equal(currentReminderCandidates([{...released,state:{...state,shelvingActive:true}}]).length,0);
});
test('client requires server inhibition status and retains actual alarm state',async()=>{
 const body={schemaVersion:1,projectId:'p',configRevision:'r',states:[record]};
 const client=createAlarmClient({projectId:'p'},async()=>({ok:true,status:200,json:async()=>body}));
 assert.equal((await client.states()).states[0].state.active,true);
 for(const status of [undefined,true,'clientApproved']){body.states=[{...record,inhibitionStatus:status}];await assert.rejects(()=>client.states(),/未通过校验/);}
});
