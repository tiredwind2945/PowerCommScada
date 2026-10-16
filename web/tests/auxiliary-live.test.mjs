import test from 'node:test';
import assert from 'node:assert/strict';
import {subscribeAuxiliaryPoints} from '../features/auxiliary/live.mjs';
test('overview spans four bounded point sets and revocation clears/stops every existing connection',()=>{
  const subscriptions=[],updates=[],failures=[];
  const points=Array.from({length:98},(_,i)=>({pointId:'p'+i}));
  const stop=subscribeAuxiliaryPoints({projectId:'p',activeRevisionId:'r',points},v=>updates.push(v),e=>failures.push(e),(context,update,error)=>{const record={context,update,error,stopped:false};subscriptions.push(record);return ()=>{record.stopped=true;};});
  assert.deepEqual(subscriptions.map(s=>s.context.points.length),[32,32,32,2]);
  subscriptions.forEach((s,i)=>s.update({['group'+i]:{confirmed:true}}));assert.equal(Object.keys(updates.at(-1)).length,4);
  subscriptions[2].error({status:403});assert.ok(subscriptions.every(s=>s.stopped));assert.deepEqual(updates.at(-1),{});assert.equal(failures.length,1);
  subscriptions[0].update({obsolete:{confirmed:true}});assert.deepEqual(updates.at(-1),{});stop();
});
test('scope cleanup stops all groups and synchronous denial cannot open later groups',()=>{
  let count=0,closed=0;
  subscribeAuxiliaryPoints({points:Array(98).fill({})},()=>{},()=>{},(_context,_update,error)=>{count++;error({status:401});return ()=>closed++;});
  assert.equal(count,1);assert.equal(closed,1);
  let overLimit=false;subscribeAuxiliaryPoints({points:Array(129).fill({})},()=>{},()=>{overLimit=true;},()=>assert.fail('over budget opened a socket'));assert.ok(overLimit);
});
