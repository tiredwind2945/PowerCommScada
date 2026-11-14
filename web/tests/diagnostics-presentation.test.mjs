import test from 'node:test';
import assert from 'node:assert/strict';
import {compactDiagnosticTime, diagnosticQueryTime, diagnosticVersionSummary, diagnosticQualityTone, kindLabel, formatBeijingPointTime} from '../features/diagnostics/presentation.mjs';
import {issueDescription} from '../features/diagnostics/model.mjs';

const versions = () => ({published: {revisionId: 'published'}, runtime: {expectedRevision: 'published', reportedRevision: 'published', snapshot: {configRevision: 'published'}}});
test('version summary distinguishes complete matching, contradictory and missing evidence', () => {
  const body = versions();
  assert.equal(diagnosticVersionSummary(body).tone, 'good');
  body.runtime.reportedRevision = 'old';
  assert.deepEqual(diagnosticVersionSummary(body), {tone: 'bad', label: '1 项与已发布版本不一致'});
  body.runtime.snapshot = null;
  assert.equal(diagnosticVersionSummary(body).tone, 'bad', 'known contradictions stay visible with other evidence missing');
  body.runtime.reportedRevision = 'published';
  assert.equal(diagnosticVersionSummary(body).tone, 'warning');
  body.runtime = null;
  assert.equal(diagnosticVersionSummary(body).label, '版本信息不完整');
  body.published.revisionId = null;
  assert.equal(diagnosticVersionSummary(body).label, '尚无已发布版本');
});
test('synchronization evidence never implies good quality, fresh input or a live device', () => {
  const body = versions(), quality = {validity: 'bad', freshness: 'fresh', test: false, substituted: false};
  assert.equal(diagnosticVersionSummary(body).tone, 'good');
  assert.equal(diagnosticQualityTone(quality), 'bad');
  for (const change of [{validity:'suspect'}, {freshness:'stale'}, {freshness:'unknown'}, {test:true}, {substituted:true}]) {
    assert.equal(diagnosticQualityTone({validity:'good',freshness:'fresh',test:false,substituted:false,...change}), 'warning');
  }
  assert.equal(diagnosticQualityTone(null), 'warning');
});
test('Beijing timestamps roll over correctly, retain source trust and preserve nanoseconds in details', () => {
  const time = {seconds: '0', nanos: 123456789, precision: 'nanosecond', trust: 'untrusted'}, before = structuredClone(time);
  assert.match(compactDiagnosticTime(time), /1970-01-01 08:00:00\.123 UTC\+8 · 纳秒精度 · 不可信/);
  assert.match(formatBeijingPointTime(time), /\.123456789 UTC\+8/);
  assert.deepEqual(time, before);
  assert.equal(compactDiagnosticTime(null), '缺失');
  assert.equal(diagnosticQueryTime('2026-11-13T23:30:00.500Z'), '2026-11-14 07:30:00.500 UTC+8');
  assert.equal(diagnosticQueryTime('invalid'), '时间格式无效');
});
test('business types and issues use readable labels without swallowing unknown evidence', () => {
  assert.equal(kindLabel('analog'), '遥测');assert.equal(kindLabel('double_point'), '遥信 · 双点');
  assert.equal(issueDescription('node_offline'), '节点认证连接离线');
  assert.equal(issueDescription('future_issue'), 'future_issue');
  assert.equal(issueDescription('__proto__'), '__proto__');
});
