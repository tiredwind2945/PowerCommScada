import assert from 'node:assert/strict';
import test from 'node:test';
import {beginQueueDisposition,queueDispositionRequest,queueRestoreRequest} from '../src/features/management/forwardQueueManagement.mjs';
const scope={scope:'a'.repeat(64),contentWatermark:'b'.repeat(64),count:'9007199254740993',bytes:'9223372036854775806',active:false};

test('explicit discard keeps exact content watermark, scope and count across confirmation',()=>{
  const form=beginQueueDisposition('discardScope',scope);
  assert.equal(form.count,scope.count);assert.equal(form.bytes,scope.bytes);
  assert.throws(()=>queueDispositionRequest(form,'c'.repeat(64),scope),/明确确认/);
  form.confirmed=true;form.reason='已导出，经管理员核对后处置';
  assert.deepEqual(queueDispositionRequest(form,'c'.repeat(64),scope),{action:'discardScope',scope:scope.scope,expectedWatermark:scope.contentWatermark,reason:form.reason,confirm:true});
});
test('changed content, newly active scope, pending operation and invalid reasons cannot be submitted',()=>{
  const form={...beginQueueDisposition('discardScope',scope),confirmed:true,reason:'核对完成'};
  assert.throws(()=>queueDispositionRequest(form,'c'.repeat(64),{...scope,contentWatermark:'d'.repeat(64)}),/内容已变化/);
  assert.throws(()=>queueDispositionRequest(form,scope.scope,scope),/运行配置/);
  assert.throws(()=>queueDispositionRequest(form,'c'.repeat(64),scope,true),/正在执行/);
  for (const reason of ['', ' ', 'x'.repeat(257),'包含\n换行']) assert.throws(()=>queueDispositionRequest({...form,reason},'c'.repeat(64),scope),/处置原因/);
  assert.throws(()=>beginQueueDisposition('discardScope',{...scope,active:true}),/不能整体丢弃/);
  assert.throws(()=>beginQueueDisposition('discardScope',{...scope,contentWatermark:null}),/完整/);
});
test('damaged head quarantine is distinct from discard and requires an exact channel',()=>{
  const form={...beginQueueDisposition('quarantineHead',{...scope,active:true},'target'),confirmed:true,reason:'队首摘要损坏，保留原件隔离'};
  assert.equal(queueDispositionRequest(form,scope.scope,scope).channelId,'target');
  assert.throws(()=>beginQueueDisposition('quarantineHead',scope),/通道/);
});
test('restoring old scope creates a draft with exact revisions and refuses unrelated models or newer drafts',()=>{
  const preview={revision:'9007199254740993',forwardScope:scope.scope};
  assert.deepEqual(queueRestoreRequest(preview,scope.scope,'9223372036854775806','9223372036854775806',true),{revision:preview.revision,expectedDraftRevision:'9223372036854775806',expectedScope:scope.scope});
  assert.throws(()=>queueRestoreRequest(preview,'e'.repeat(64),'3','3',true),/不匹配/);
  assert.throws(()=>queueRestoreRequest(preview,scope.scope,'3','4',true),/草稿已变化/);
  assert.throws(()=>queueRestoreRequest(preview,scope.scope,'3','3',false),/明确确认/);
});
