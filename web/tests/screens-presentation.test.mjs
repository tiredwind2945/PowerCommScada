import assert from 'node:assert/strict';
import test from 'node:test';
import {formatPointTime, exactPointTime, qualityLabel, statusLabel, pointKindLabel, usesValueLegend} from '../features/screens/presentation.mjs';

test('readable UTC time retains every nanosecond and source trust', () => {
  const time = {seconds: '0', nanos: 123456789, precision: 'nanosecond', trust: 'untrusted'};
  assert.equal(formatPointTime(time), '1970-01-01 00:00:00.123456789 UTC · 纳秒精度 · 不可信');
  assert.equal(exactPointTime(time), '秒 0 · 纳秒 123456789');
  assert.equal(formatPointTime({seconds: '-1', nanos: 1}), '1969-12-31 23:59:59.000000001 UTC');
});
test('out-of-calendar 64-bit seconds and missing source times are not fabricated', () => {
  const time = {seconds: '9223372036854775807', nanos: 999999999, precision: 'unknown', trust: 'trusted'};
  assert.equal(formatPointTime(time), '秒 9223372036854775807 · 纳秒 999999999 · 精度未知 · 可信');
  assert.equal(formatPointTime(null), '缺失');
  assert.equal(formatPointTime({seconds: '1', nanos: 1000000000}), '时间格式无效');
  assert.equal(formatPointTime({seconds: 1, nanos: 0}), '时间格式无效');
});
test('quality presentation preserves freshness, test and substituted flags', () => {
  assert.equal(qualityLabel({validity: 'bad', freshness: 'stale', test: true, substituted: true}), '无效 · 陈旧 · 测试 · 替代');
  assert.equal(qualityLabel({validity: 'good', freshness: 'fresh', test: false, substituted: false}), '良好');
  assert.equal(qualityLabel(null), '质量未知');
  assert.equal(statusLabel('unknown'), '待同步');
  assert.equal(statusLabel('indeterminate'), '不确定态');
  assert.equal(pointKindLabel('uint64'), '无符号 64 位整数');
});

 test('CAD and static layout shapes do not turn raw auxiliary values into switch-position legends', () => {
  const scene={elements:[{kind:'roundRectangle'},{kind:'text'},{kind:'value',binding:{pointId:'p'}}]};
  assert.equal(usesValueLegend(scene),true);
  scene.elements.push({kind:'breaker',binding:{pointId:'switch'}});
  assert.equal(usesValueLegend(scene),false);
});

test('counter BCR flags have their own labels and do not imply QDS substituted or stale', () => {
  const quality={validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104-bcr',bits:'127'}};
  assert.equal(qualityLabel(quality),'良好 · BCR 序号 31 · 进位 CY · 调整 CA');
  assert.equal(qualityLabel({...quality,validity:'bad',raw:{protocol:'iec104-bcr',bits:'255'}}),'无效 · BCR 序号 31 · 进位 CY · 调整 CA · 无效 IV');
  assert.equal(qualityLabel({...quality,raw:{protocol:'iec104',bits:'127'}}),'良好');
});
