import assert from 'node:assert/strict';
import {test} from 'node:test';
import {localForwardRuntimeTitle,localForwardSaveNotice} from '../features/project/local-forward-status.mjs';

test('saved notice follows current generation runtime transitions',()=>{
  const notice='配置已保存，正在启动。', generation='3';
  assert.equal(localForwardSaveNotice(notice,{state:'starting',generation},generation).message,'配置已保存，正在启动。');
  assert.equal(localForwardSaveNotice(notice,{state:'running',generation},generation).message,'配置已保存，运行中。');
  assert.deepEqual(localForwardSaveNotice(notice,{state:'degraded',generation},generation),{message:'配置已保存并生效，通道状态可在实时数据中查看。',failure:false});
  assert.deepEqual(localForwardSaveNotice(notice,{state:'stopped',generation},generation),{message:'配置已保存，未运行，请检查运行状态。',failure:true});
  assert.deepEqual(localForwardSaveNotice(notice,{state:'error',generation},generation),{message:'配置已保存，未运行，请检查运行状态。',failure:true});
  assert.equal(localForwardSaveNotice(notice,{state:'running',generation:'2'},generation).message,'配置已保存，运行状态待核验。');
  assert.equal(localForwardSaveNotice(notice,{state:'unavailable'},generation).message,'配置已保存，运行状态待核验。');
  assert.equal(localForwardSaveNotice('保存失败。',{state:'running',generation},generation).message,'保存失败。');
  assert.equal(localForwardRuntimeTitle({state:'degraded',generation},generation),'已保存，运行状态需关注');
  assert.equal(localForwardRuntimeTitle({state:'running',generation:'2'},generation),'运行状态待核验');
});
