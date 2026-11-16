import test from 'node:test';
import assert from 'node:assert/strict';
import {captureReceiveTimes} from '../features/data/time-sort.mjs';

test('time sort reads only the current page in bounded authorized batches', async()=>{
  const points=Array.from({length:70},(_,i)=>({pointId:`p${i}`,canReadRealtime:true,sourceStatus:'active',sources:[{enabled:true,nodeId:'n'}]}));
  const calls=[];const signal=new AbortController().signal;
  const client={pointSet:async(refs,revision,catalog,receivedSignal)=>{calls.push(refs.length);assert.equal(revision,'r');assert.equal(catalog,points);assert.equal(receivedSignal,signal);return {points:refs.map(({pointId})=>({pointId,state:{point:{receivedTime:{seconds:pointId.slice(1),nanos:1}}}}))};}};
  const result=await captureReceiveTimes({client,projectId:'p',revisionId:'r',points,signal});
  assert.deepEqual(calls,[32,32,6]);assert.equal(Object.keys(result).length,70);assert.equal(result.p69.seconds,'69');
});
test('time sort propagates a failed or revoked read instead of presenting partial ordering',async()=>{
  const points=[{pointId:'p1',canReadRealtime:true,sourceStatus:'active',sources:[{enabled:true,nodeId:'n'}]}];
  const error=Object.assign(new Error('denied'),{status:403});
  await assert.rejects(captureReceiveTimes({client:{pointSet:async()=>{throw error;}},projectId:'p',revisionId:'r',points,signal:new AbortController().signal}),error);
});
