import test from 'node:test';
import assert from 'node:assert/strict';
import {validNodeConnection,nodeConnectionLabel} from '../features/alarms/node-connection.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {createRule} from '../features/alarms/model.mjs';
const known={schemaVersion:1,status:'disconnected',sessionEpoch:'7',observedTime:{seconds:'100',nanos:123000000}};
const row={rule:{...createRule('p','r'),ruleId:'rule',pointId:'point',nodeId:'node',bindingId:'binding',channelId:'channel'},state:{rowVersion:'1',active:false,acknowledged:false,synchronized:false,indeterminate:true,occurrenceId:''}};
test('explicit node connection status does not infer device fault or current data',()=>{
 assert.ok(validNodeConnection(known));assert.match(nodeConnectionLabel(known),/不等同现场通道故障/);
 assert.match(nodeConnectionLabel({...known,status:'connected'}),/数据同步另行核对/);
 assert.match(nodeConnectionLabel(undefined),/未知/);
 assert.ok(validNodeConnection({schemaVersion:1,status:'unknown',sessionEpoch:'0',observedTime:null}));
 for(const patch of [{status:'offline'},{status:'unknown'},{sessionEpoch:'0'},{sessionEpoch:'07'},{schemaVersion:2},{observedTime:null},{observedTime:{seconds:'100',nanos:1000000000}},{observedTime:{seconds:'1e5',nanos:0}},{secret:'extra'}])assert.equal(validNodeConnection({...known,...patch}),false);
});
test('states client accepts old responses and validates optional connection evidence without changing alarm state',async()=>{
 for(const evidence of [undefined,known,{...known,status:'connected'}]){
  const record={...structuredClone(row),...(evidence?{nodeConnection:evidence}:{})};
  const client=createAlarmClient({projectId:'p'},async()=>({ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',configRevision:'r',states:[record]})}));
  const body=await client.states();assert.equal(body.states[0].state.synchronized,false);assert.equal(body.states[0].state.active,false);
 }
 const client=createAlarmClient({projectId:'p'},async()=>({ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',configRevision:'r',states:[{...row,nodeConnection:{...known,status:'unknown'}}]})}));
 await assert.rejects(()=>client.states(),/未通过校验/);
});

test('disconnect reasons are constrained evidence, not inferred field faults',()=>{
 const labels={transport_disconnected:'根因待核查',protocol_rejected:'校验拒绝',session_timeout:'期限到达',center_revoked:'中心撤销',configuration_changed:'配置刷新',session_replaced:'会话替换',service_stopped:'服务停止',center_processing_failed:'中心处理失败'};
 for(const [disconnectReason,label] of Object.entries(labels)){
  const evidence={...known,disconnectReason};assert.ok(validNodeConnection(evidence));assert.ok(nodeConnectionLabel(evidence).includes(label));
  assert.equal(validNodeConnection({...evidence,status:'connected'}),false);
  assert.equal(validNodeConnection({...evidence,status:'unknown',sessionEpoch:'0',observedTime:null}),false);
 }
 for(const disconnectReason of ['',null,7,'device_offline','toString','__proto__'])assert.equal(validNodeConnection({...known,disconnectReason}),false);
});
