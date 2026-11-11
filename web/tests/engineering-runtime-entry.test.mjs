import test from 'node:test';
import assert from 'node:assert/strict';
import {runtimeEntry} from '../features/project/runtime-entry.mjs';

test('runtime destinations follow business and installed capabilities', () => {
  const full=new Set(['monitoring','screens']);
  assert.deepEqual(runtimeEntry('forward',full),{view:'realtime',label:'查看实时数据'});
  assert.deepEqual(runtimeEntry('auxiliary',full),{view:'screen',label:'进入辅控运行画面'});
  assert.deepEqual(runtimeEntry('central',full),{view:'realtime',label:'查看实时数据'});
  assert.deepEqual(runtimeEntry('central',new Set(['screens'])),{view:'screen',label:'进入运行监控'});
  assert.deepEqual(runtimeEntry('auxiliary',new Set(['monitoring'])),{view:'realtime',label:'查看实时数据'});
  assert.equal(runtimeEntry('forward',new Set(['screens'])),null);
  assert.equal(runtimeEntry('central',new Set()),null);
});
