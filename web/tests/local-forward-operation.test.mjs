import assert from 'node:assert/strict';
import {test} from 'node:test';
import {beginLocalForwardOperation,currentLocalForwardOperation,subscribeLocalForwardOperation} from '../features/project/local-forward-operation.mjs';

test('overlapping operations keep the page locked until both finish',()=>{
  const changes=[];const unsubscribe=subscribeLocalForwardOperation(()=>changes.push(currentLocalForwardOperation()));
  const first=beginLocalForwardOperation(),second=beginLocalForwardOperation('正在恢复并生效');
  first();first();assert.equal(currentLocalForwardOperation(),'正在恢复并生效');
  second();assert.equal(currentLocalForwardOperation(),'');unsubscribe();
  assert.deepEqual(changes,['正在保存并生效','正在恢复并生效','正在恢复并生效','']);
});
