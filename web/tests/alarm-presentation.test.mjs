import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,withSeverity,validateRule,severityLabel,filterCurrentAlarmStates} from '../features/alarms/model.mjs';
import {chooseGuidedKind} from '../features/alarms/source.mjs';
const legacy=()=>({...createRule('p','d'),ruleId:'r',pointId:'point',channelId:'c',bindingId:'b',nodeId:'n'});
test('presentation is explicit v3 and legacy removal preserves condition version',()=>{
 const old=legacy(),rule={...withSeverity(old,'critical'),guidance:'核对现场\n<img src=x onerror=alert(1)>'};
 assert.deepEqual(validateRule(rule),[]);assert.equal(rule.schemaVersion,3);assert.equal(severityLabel(rule),'紧急');
 assert.equal(severityLabel(old),'未分级');assert.equal(old.schemaVersion,1);assert.deepEqual(withSeverity(rule,''),old);
 const integer={...chooseGuidedKind(rule,'integerHigh'),threshold:40};assert.equal(integer.schemaVersion,3);assert.equal(integer.guidance,rule.guidance);assert.deepEqual(validateRule(integer),[]);assert.equal(withSeverity(integer,'').schemaVersion,2);
});
test('presentation rejects invalid level, missing text, oversized and control text',()=>{
 const rule=withSeverity(legacy(),'warning');
 for(const change of [{severity:''},{severity:'unknown'},{guidance:null},{guidance:'x'.repeat(1025)},{guidance:'\x01'},{schemaVersion:1}])assert.ok(validateRule({...rule,...change}).length);
 const missing={...rule};delete missing.guidance;assert.ok(validateRule(missing).length);
 assert.deepEqual(validateRule({...rule,guidance:'x'.repeat(1024)}),[]);
});
test('severity filter composes with synchronization without assigning legacy severity',()=>{
 const state={active:true,acknowledged:false,synchronized:true,indeterminate:false};
 const records=[{rule:legacy(),state},{rule:withSeverity(legacy(),'critical'),state},{rule:withSeverity(legacy(),'critical'),state:{...state,synchronized:false}}];
 assert.equal(filterCurrentAlarmStates(records,{severity:'critical'}).length,2);
 assert.equal(filterCurrentAlarmStates(records,{severity:'critical',certainty:'true'}).length,1);
 assert.deepEqual(filterCurrentAlarmStates(records,{severity:'unclassified'}),[records[0]]);
 assert.equal(filterCurrentAlarmStates(records,{severity:'unknown'}).length,0);
});
