import test from 'node:test';
import assert from 'node:assert/strict';
import {outputDisplayState} from '../features/forwarding/runtime-model.mjs';
test('running endpoint with rejections and no accepted output is blocked, past failures do not override successful output',()=>{
  const row={state:'running',submittedRequests:'0',failedRequests:'9007199254740994'};
  assert.equal(outputDisplayState(row),'outputBlocked');
  assert.equal(outputDisplayState({...row,submittedRequests:'1'}),'running');
  assert.equal(outputDisplayState({...row,failedRequests:'0'}),'running');
  assert.equal(outputDisplayState({...row,state:'disconnected'}),'disconnected');
  assert.equal(outputDisplayState({...row,udp:{sentDatagrams:'0',rejectedRequests:'3'}}),'outputBlocked');
  assert.equal(outputDisplayState(undefined),undefined);
});
