import test from 'node:test';
import assert from 'node:assert/strict';
import fixture from '../../tests/fixtures/channel-state.json' with {type:'json'};
import {validChannelState,channelStateLabel,remainingChannelValidity,markChannelStateReceived} from '../features/alarms/channel-state.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {createRule} from '../features/alarms/model.mjs';
const row={rule:{...createRule('p','r'),ruleId:'rule',pointId:'point',nodeId:'node',bindingId:'binding',channelId:'channel'},state:{rowVersion:'1',active:false,acknowledged:false,synchronized:false,indeterminate:true,occurrenceId:''}};
const response=record=>({ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',configRevision:'r',states:[record]})});
test('typed channel evidence keeps exact generations, timestamps and scope without asserting device health',()=>{
  const value=structuredClone(fixture.public);assert.ok(validChannelState(value,row.rule));
  assert.match(channelStateLabel(value,1),/通信连接已断开/);assert.equal(value.evidence.channel.generation,'9007199254740993');assert.equal(value.evidence.sequence,'18446744073709551615');
  value.evidence.channel.state='stopped';assert.match(channelStateLabel(value,1),/不等同通信故障/);
  value.evidence.channel.state='running';assert.match(channelStateLabel(value,1),/点值质量另查/);
  value.evidence.channel.state='unavailable';value.evidence.channel.generation='0';assert.ok(validChannelState(value));assert.match(channelStateLabel(value,1),/未能取得/);
});
test('expiry uses remaining server budget and request-start monotonic time with no mutation or wall clock assumptions',()=>{
  const value=structuredClone(fixture.public),before=structuredClone(value);markChannelStateReceived(value,100);
  assert.equal(remainingChannelValidity(value,101),5999);assert.equal(remainingChannelValidity(value,6099),1);
  assert.equal(remainingChannelValidity(value,6100),0);assert.match(channelStateLabel(value,0),/未知.*已过期/);
  assert.equal(remainingChannelValidity(value,99),0);assert.equal(remainingChannelValidity(value,NaN),0);
  assert.deepEqual(value,before);assert.equal(remainingChannelValidity(structuredClone(value),101),0);
});
test('stale and absent evidence remain unknown regardless of previous reported state',()=>{
  assert.match(channelStateLabel(undefined),/状态未知/);
  const unknown={schemaVersion:1,status:'unknown',reason:'not_observed',evidence:null,receivedTime:null,validForMillis:0};assert.ok(validChannelState(unknown));
  for(const reason of ['expired','session_unavailable','configuration_changed']){
    const value={...structuredClone(fixture.public),status:'stale',reason,validForMillis:0};assert.ok(validChannelState(value));assert.match(channelStateLabel(value,5000),/状态未知/);
  }
});
test('rejects forged contexts, coercion, unknown fields and inconsistent status/freshness',()=>{
  for(const mutate of [v=>v.evidence.requestId='00000000-0000-0000-0000-000000000000',v=>v.evidence.instanceId+='\n',v=>v.evidence.channel.generation+='\n',v=>v.evidence.nodeId='other',v=>v.evidence.projectId='other',v=>v.evidence.configRevision='old',v=>v.evidence.channel.channelId='other',v=>v.evidence.sequence='18446744073709551616',v=>v.evidence.channel.generation='0',v=>v.evidence.channel.state='toString',v=>v.evidence.channel.state='__proto__',v=>v.evidence.sampledTime.nanos=1e9,v=>v.evidence.sampledTime.seconds='9223372036854775808',v=>v.validForMillis=0,v=>v.validForMillis=6001,v=>v.approved=true,v=>v.reason='expired',v=>v.status='offline',v=>v.evidence.channels=[]]){
    const value=structuredClone(fixture.public);mutate(value);assert.equal(validChannelState(value,row.rule),false);
  }
});
test('state client validates optional scoped evidence and records deadline without changing alarm state',async()=>{
  for(const state of [undefined,structuredClone(fixture.public),{...structuredClone(fixture.public),status:'stale',reason:'expired',validForMillis:0}]){
    const record={...structuredClone(row),...(state?{channelState:state}:{})};
    const client=createAlarmClient({projectId:'p'},async()=>response(record));const body=await client.states();
    assert.deepEqual(body.states[0].state,row.state);
    if(state?.status==='current')assert.ok(remainingChannelValidity(body.states[0].channelState)>0);
  }
  const invalid=structuredClone(fixture.public);invalid.evidence.channel.channelId='ungranted';
  const client=createAlarmClient({projectId:'p'},async()=>response({...row,channelState:invalid}));await assert.rejects(()=>client.states(),/未通过校验/);
});
