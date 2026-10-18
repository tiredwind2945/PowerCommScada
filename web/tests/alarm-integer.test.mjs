import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,validateRule,compareIntegerBoundary} from '../features/alarms/model.mjs';
import {chooseGuidedKind} from '../features/alarms/source.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {equipmentAlarmCoverage,filterCoverage} from '../features/alarms/coverage.mjs';
const rule=()=>({...chooseGuidedKind({...createRule('p','d'),ruleId:'r',pointId:'point',channelId:'c',bindingId:'b',nodeId:'n'},'integerHigh'),threshold:40});
test('integer conditions require v2 while existing conditions remain v1',()=>{
  assert.deepEqual(validateRule(rule()),[]);assert.ok(validateRule({...rule(),schemaVersion:1}).length);
  assert.ok(validateRule({...rule(),kind:'analogHigh'}).length);
  assert.deepEqual(validateRule(chooseGuidedKind(rule(),'qualityAbnormal')),[]);
  assert.ok(validateRule({...rule(),hysteresis:1,threshold:1e300}).length);
});
test('int64 sample comparison never rounds above 2^53 or casts outside signed range',()=>{
  for(const [value,boundary,expected] of [['9007199254740993',9007199254740992,1],['9223372036854775807',2**63,-1],['-9223372036854775808',-(2**63),0],['-9223372036854775808',-1e300,1],['9223372036854775807',1e300,-1],['-2',-2.5,1],['-3',-2.5,-1],['2',2.5,-1],['3',2.5,1],['0',-0,0]])assert.equal(compareIntegerBoundary(value,boundary),expected);
});
test('v2 rule passes through existing versioned draft save envelope',async()=>{
  let sent;const selected=rule();
  const client=createAlarmClient({projectId:'p',revisionId:'d',csrfToken:'test'},async(url,options)=>{
    sent=JSON.parse(options.body);return new Response(JSON.stringify({schemaVersion:1,projectId:'p',revisionId:'d',revisionRowVersion:'8',record:{rule:selected,enabled:true,rowVersion:'1'}}));
  });
  await client.save(selected,true,'0','7');assert.equal(sent.rule.schemaVersion,2);assert.equal(sent.schemaVersion,1);
});
test('integer limit satisfies only its corresponding role suggestion',()=>{
  const device={equipmentId:'e',name:'温度',category:'aux.sensor.v1',slots:[{slotId:'s',name:'温度',allowedPointTypes:['analog'],unit:'C'}],pointBindings:[{slotId:'s',pointId:'point'}]};
  const rows=equipmentAlarmCoverage({equipment:[device]},[{enabled:true,rule:rule()}]);
  assert.deepEqual(rows[0].recommendations.items.map(item=>item.status),['visible','unseen','unseen']);assert.equal(filterCoverage(rows,'','suggestedMissing').length,1);
});
