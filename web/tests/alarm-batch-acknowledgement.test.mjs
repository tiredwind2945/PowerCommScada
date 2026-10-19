import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {acknowledgementCandidates,prepareAcknowledgements,acknowledgeSequentially} from '../features/alarms/batch-acknowledgement.mjs';
const record = id => ({rule:{...createRule('p','r'),nodeId:'n',ruleId:`rule-${id}`,pointId:`point-${id}`,bindingId:'b',channelId:'c'},state:{rowVersion:'2',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:`occ-${id}`}});
const prepare = (records=[record(1),record(2),record(3)]) => prepareAcknowledgements(records,'p','r',item=>`ack-${item.rule.ruleId}`);
const response = item => ({schemaVersion:1,projectId:'p',configRevision:'r',record:{rule:item.rule,state:{...item.state,rowVersion:'3',acknowledged:true,acknowledgementId:item.acknowledgementId}}});

test('batch selection excludes normal and confirmed but retains recovered occurrences; preview freezes CAS and identities',()=>{
  const records=[record(1),record(2),record(3),record(4)];records[0].state.occurrenceId='';records[1].state.acknowledged=true;records[2].state.active=false;
  assert.deepEqual(acknowledgementCandidates(records).map(item=>item.rule.ruleId),['rule-3','rule-4']);
  const batch=prepare(acknowledgementCandidates(records));records[2].state.rowVersion='9';records[2].state.occurrenceId='new';
  assert.equal(batch.items[0].state.rowVersion,'2');assert.equal(batch.items[0].state.occurrenceId,'occ-3');
  for(const rows of [[],Array.from({length:51},(_,i)=>record(i)),[record(1),record(1)],[{...record(1),rule:{...record(1).rule,configRevision:'other'}}]])assert.throws(()=>prepare(rows));
});
test('batch sends sequential original CAS and CSRF via existing authorized single-ack API',async()=>{
  const batch=prepare(),sent=[];let inflight=0;
  const client=createAlarmClient({projectId:'p',csrfToken:'token'},async(url,options)=>{
    assert.equal(++inflight,1);assert.equal(url,'/api/v1/alarms/ack');assert.equal(options.headers['X-CSRF-Token'],'token');
    const input=JSON.parse(options.body);sent.push(input);await Promise.resolve();inflight--;
    return {ok:true,status:200,json:async()=>response(batch.items[sent.length-1])};
  });
  const report=await acknowledgeSequentially(batch,client,new AbortController().signal);
  assert.deepEqual(report.results.map(item=>item.status),['confirmed','confirmed','confirmed']);
  assert.equal(report.error,null);assert.deepEqual(sent.map(item=>[item.ruleId,item.occurrenceId,item.expectedRowVersion]),[['rule-1','occ-1','2'],['rule-2','occ-2','2'],['rule-3','occ-3','2']]);
});
test('revocation or conflict stops after first failure without undoing successful acknowledgement',async()=>{
  for(const status of [401,403,409]){
    const batch=prepare();let calls=0;
    const report=await acknowledgeSequentially(batch,{acknowledge:async()=>{if(++calls===2)throw Object.assign(new Error('拒绝'),{status});return response(batch.items[0]);}},new AbortController().signal);
    assert.equal(calls,2);assert.deepEqual(report.results.map(item=>item.status),['confirmed','rejected','notSubmitted']);
  }
});
test('transport and response ambiguity is unknown and never automatically retried',async()=>{
  for(const mutate of [()=>{throw Object.assign(new Error('timeout'),{status:0});},body=>({...body,configRevision:'new'}),body=>({...body,record:{...body.record,state:{...body.record.state,acknowledgementId:'other'}}})]){
    const batch=prepare();let calls=0;
    const report=await acknowledgeSequentially(batch,{acknowledge:async()=>{calls++;return mutate(response(batch.items[0]));}},new AbortController().signal);
    assert.equal(calls,1);assert.deepEqual(report.results.map(item=>item.status),['unknown','notSubmitted','notSubmitted']);
  }
});
test('cancel before dispatch sends nothing; cancel between confirmed items leaves remainder unsubmitted',async()=>{
  const batch=prepare(),controller=new AbortController();let calls=0;
  const client={acknowledge:async()=>{calls++;controller.abort();return response(batch.items[0]);}};
  const report=await acknowledgeSequentially(batch,client,controller.signal);
  assert.equal(calls,1);assert.deepEqual(report.results.map(item=>item.status),['confirmed','notSubmitted','notSubmitted']);
  const cancelled=await acknowledgeSequentially(batch,client,controller.signal);assert.equal(calls,1);assert.ok(cancelled.results.every(item=>item.status==='notSubmitted'));
});
test('cancel in-flight does not label a potentially committed request unsubmitted',async()=>{
  const controller=new AbortController();let calls=0;
  const report=await acknowledgeSequentially(prepare(),{acknowledge:async()=>{calls++;controller.abort();throw new Error('aborted');}},controller.signal);
  assert.equal(calls,1);assert.deepEqual(report.results.map(item=>item.status),['unknown','notSubmitted','notSubmitted']);
});
