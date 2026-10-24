import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {prepareMaintenance,maintainSequentially,maintenanceReleaseCandidates} from '../features/alarms/batch-maintenance.mjs';
const record=id=>({rule:{...createRule('p','r'),ruleId:`rule-${id}`,pointId:`point-${id}`,nodeId:'n',bindingId:'b',channelId:'c'},state:{rowVersion:'2',active:false,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:''}});
const prepare=(rows=[record(1),record(2),record(3)],duration=900)=>prepareMaintenance(rows,'p','r',duration,'计划检修',item=>`op-${item.rule.ruleId}`);
const response=(batch,index)=>{const item=batch.items[index];return {schemaVersion:1,projectId:'p',configRevision:'r',record:{rule:item.rule,state:{...item.state,rowVersion:'3',shelvingActive:batch.durationSeconds>0,shelving:{scope:'rule',operationId:item.operationId,occurrenceId:item.rule.ruleId,operatorId:'u',reason:batch.reason,time:{seconds:'100',nanos:0},until:{seconds:String(100+batch.durationSeconds),nanos:0}}}}};};
test('normal no-occurrence rules can be reviewed; preview is detached and validates full scope',()=>{
 const rows=[record(1)],batch=prepare(rows);rows[0].state.rowVersion='9';assert.equal(batch.items[0].state.rowVersion,'2');assert.equal(batch.items[0].state.occurrenceId,'');
 for(const rows of [[],Array.from({length:51},(_,i)=>record(i)),[record(1),record(1)],[{...record(1),rule:{...record(1).rule,configRevision:'other'}}]])assert.throws(()=>prepare(rows));
 for(const patch of [{synchronized:false},{indeterminate:true}])assert.throws(()=>prepare([{...record(1),state:{...record(1).state,...patch}}]));
 assert.throws(()=>prepareMaintenance([record(1),record(2)],'p','r',900,'检修',()=> 'same'));
 for(const [duration,reason]of [[-1,'检修'],[86401,'检修'],[1.5,'检修'],[900,' '],[900,'a\0b'],[900,'a'.repeat(513)]])assert.throws(()=>prepareMaintenance([record(1)],'p','r',duration,reason,()=> 'op'));
});
test('release selects only rule maintenance and allows stale release without clearing occurrence shelving',()=>{
 const batch=prepare();const row=response(batch,0).record;row.state.synchronized=false;row.state.indeterminate=true;
 const occurrence=structuredClone(row);delete occurrence.state.shelving.scope;
 assert.deepEqual(maintenanceReleaseCandidates([row,occurrence,record(3)]),[row]);assert.equal(prepare([row],0).durationSeconds,0);
 assert.throws(()=>prepare([occurrence],0));assert.throws(()=>prepare([record(1)],0));
});
test('sequential requests use reviewed CAS, v2 scope, distinct operation IDs and CSRF',async()=>{
 const batch=prepare(),sent=[];let index=0;
 const client=createAlarmClient({projectId:'p',csrfToken:'token'},async(url,options)=>{
  assert.equal(url,'/api/v2/alarms/shelve');assert.equal(options.headers['X-CSRF-Token'],'token');
  const body=JSON.parse(options.body);sent.push(body);return {ok:true,status:200,json:async()=>response(batch,index++)};
 });
 const report=await maintainSequentially(batch,client,new AbortController().signal);
 assert.deepEqual(report.results.map(item=>item.status),['applied','applied','applied']);
 assert.deepEqual(sent.map(body=>[body.schemaVersion,body.scope,body.ruleId,body.occurrenceId,body.expectedRowVersion]),batch.items.map(item=>[2,'rule',item.rule.ruleId,item.rule.ruleId,'2']));
});
test('revocation/conflict stops immediately and retains successful prefix',async()=>{
 for(const status of [401,403,409]){
  const batch=prepare();let calls=0;
  const report=await maintainSequentially(batch,{shelve:async()=>{if(++calls===2)throw Object.assign(new Error('拒绝'),{status});return response(batch,0);}},new AbortController().signal);
  assert.equal(calls,2);assert.deepEqual(report.results.map(item=>item.status),['applied','rejected','notSubmitted']);
 }
});
test('mismatched responses and network failures remain unknown without retry',async()=>{
 for(const mutate of [body=>{body.configRevision='other';},body=>{body.record.state.shelving.operationId='wrong';},body=>{body.record.state.shelving.reason='other';},body=>{body.record.state.shelving.until.seconds='200';},body=>{body.record.state.rowVersion='2';},()=>{throw new Error('transport');}]){
  const batch=prepare();let calls=0;
  const report=await maintainSequentially(batch,{shelve:async()=>{calls++;const body=response(batch,0);mutate(body);return body;}},new AbortController().signal);
  assert.equal(calls,1);assert.deepEqual(report.results.map(item=>item.status),['unknown','notSubmitted','notSubmitted']);
 }
});
test('abort sends no new requests and breaks a transport that ignores cancellation',async()=>{
 const batch=prepare(),cancelled=new AbortController();cancelled.abort();let calls=0;
 const skipped=await maintainSequentially(batch,{shelve:()=>{calls++;}},cancelled.signal);assert.equal(calls,0);assert.ok(skipped.results.every(item=>item.status==='notSubmitted'));
 const active=new AbortController();let lateResolve;
 const pending=maintainSequentially(batch,{shelve:()=>{calls++;queueMicrotask(()=>active.abort());return new Promise(resolve=>lateResolve=resolve);}},active.signal);
 const report=await pending;assert.equal(calls,1);assert.deepEqual(report.results.map(item=>item.status),['unknown','notSubmitted','notSubmitted']);lateResolve(response(batch,0));
 await new Promise(resolve=>setImmediate(resolve));assert.equal(calls,1);assert.equal(report.results[0].status,'unknown');
});
