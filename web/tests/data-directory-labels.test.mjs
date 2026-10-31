import test from 'node:test';
import assert from 'node:assert/strict';
import {channelDisplayName} from '../features/data/directory-labels.mjs';

test('通道显示名优先保留工程名称，内部标识不作为目录名称', () => {
  const channel = {channelId:'channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48', name:'channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48', channelKey:'opaque-key'};
  const copy = {...channel};
  assert.equal(channelDisplayName(channel), '采集通道');
  assert.equal(channelDisplayName({...channel, name:'荡田变主站采集'}), '荡田变主站采集');
  assert.equal(channelDisplayName({...channel, name:''}), '采集通道');
  assert.equal(channelDisplayName({channelId:'104-01', name:'104-01'}), '采集通道');
  assert.equal(channelDisplayName({channelId:'source-a', name:'channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48'}), '采集通道');
  assert.equal(channelDisplayName(channel, 1, 3), '采集通道 2');
  assert.deepEqual(channel, copy, '展示名称不能修改筛选与订阅使用的身份');
});
