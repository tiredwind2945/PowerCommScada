import test from 'node:test';
import assert from 'node:assert/strict';
import {createDiagnosticsClient} from '../features/diagnostics/client.mjs';
import {validId, validUnsigned, validateDiagnosticReport, issueLabel, diagnosticErrorMessage} from '../features/diagnostics/model.mjs';

const report = () => ({schemaVersion: 1, projectId: 'project', pointId: 'point', published: {revisionId: 'published-1', name: '进线状态', unit: '', valueKind: 'double_point', sourceStatus: 'enabled', sources: [{nodeId: 'node', channelId: 'channel', channelName: '进线采集', bindingId: 'binding', enabled: true}]}, availability: 'current', issues: [], runtime: {nodeId: 'node', nodeOnline: true, projectRegistered: true, expectedRevision: 'published-1', reportedRevision: 'published-1', authenticatedSessionEpoch: '9007199254740993', snapshot: {configRevision: 'published-1', instanceId: 'instance', streamId: 'stream', snapshotId: 'snapshot', sessionEpoch: '9007199254740993', nextSequence: '18446744073709551615', availability: 'current', expectedSourceGeneration: '9007199254740994', point: {pointId: 'point', bindingId: 'binding', channelId: 'channel', sourceGeneration: '9007199254740994', quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: {protocol: 'IEC104', bits: '18446744073709551615'}}, sourceTime: {seconds: '1', nanos: 123456789, precision: 'nanosecond', trust: 'untrusted'}, receivedTime: {seconds: '2', nanos: 987654321}}}}});
const response = body => ({ok: true, status: 200, json: async () => body});
test('single-point diagnostic request has only center endpoint and its two authorized identifiers', async () => {
  const calls = [], body = report();
  const client = createDiagnosticsClient(async (url, options) => {calls.push({url, options});return response(body);});
  const result = await client.point({projectId: 'project', pointId: 'point'});
  assert.equal(calls.length, 1);assert.equal(calls[0].url, '/api/v1/diagnostics/point?projectId=project&pointId=point');
  assert.equal(calls[0].options.credentials, 'same-origin');assert.equal(calls[0].options.cache, 'no-store');assert.equal(calls[0].options.body, undefined);
  assert.equal(result.runtime.snapshot.sessionEpoch, '9007199254740993');assert.equal(result.runtime.snapshot.nextSequence, '18446744073709551615');
  assert.equal(result.runtime.snapshot.point.quality.raw.bits, '18446744073709551615');assert.equal(result.runtime.snapshot.point.sourceTime.nanos, 123456789);
});
test('input identifiers and 64-bit counters reject trailing newlines, unsafe numbers and overflow', async () => {
  for (const value of ['project\n', 'project ', 'a/b', '', 'a'.repeat(65)]) assert.equal(validId(value), false);
  for (const value of ['1\n', '01', '-1', '18446744073709551616', 9007199254740993]) assert.equal(validUnsigned(value), false);
  const client = createDiagnosticsClient(() => {throw new Error('must not fetch');});
  await assert.rejects(client.point({projectId: 'project', pointId: 'bad/id'}), error => error.status === 400);
});
test('responses reject query identity swaps, hidden value payloads and unknown outer fields', async () => {
  for (const change of [body => {body.schemaVersion = '1';}, body => {body.projectId = 'other';}, body => {body.pointId = 'other';}, body => {body.runtime.snapshot.point.pointId = 'other';}, body => {body.runtime.nodeId = 'other';}, body => {body.runtime.snapshot.point.value = {kind: 'float64', value: 1};}, body => {body.deviceAddress = 'private';}]) {
    const body = report();change(body);
    const client = createDiagnosticsClient(async () => response(body));await assert.rejects(client.point({projectId: 'project', pointId: 'point'}), error => error.status === 502);
  }
});
test('a current synchronization claim requires matching baseline, binding and both generations', () => {
  assert.equal(validateDiagnosticReport(report(), 'project', 'point'), true);
  for (const change of [body => {body.runtime.nodeOnline = false;}, body => {body.runtime.projectRegistered = false;}, body => {body.runtime.expectedRevision = 'old';}, body => {body.runtime.reportedRevision = 'old';}, body => {body.runtime.snapshot.configRevision = 'old';}, body => {body.runtime.snapshot.sessionEpoch = '1';}, body => {body.runtime.snapshot.expectedSourceGeneration = null;}, body => {body.runtime.snapshot.point.sourceGeneration = '1';}, body => {body.runtime.snapshot.point.bindingId = 'old-binding';}, body => {body.runtime.snapshot.point.channelId = 'old-channel';}, body => {body.runtime.snapshot.point.quality.freshness = 'stale';}, body => {body.runtime.snapshot.point = null;}]) {
    const body = report();change(body);assert.equal(validateDiagnosticReport(body, 'project', 'point'), false);
  }
});
test('bad validity and missing source time stay independent of synchronized observation', () => {
  const body = report();body.runtime.snapshot.point.quality.validity = 'bad';body.runtime.snapshot.point.quality.test = true;body.runtime.snapshot.point.sourceTime = null;
  assert.equal(validateDiagnosticReport(body, 'project', 'point'), true);assert.equal(body.runtime.snapshot.point.sourceTime, null);
});
test('stale and pending observations preserve mismatching provenance for diagnosis', () => {
  const body = report();body.availability = 'awaiting_sync';body.runtime.snapshot.configRevision = 'old';body.runtime.snapshot.point.bindingId = 'old-binding';body.runtime.snapshot.point.channelId = 'old-channel';body.runtime.snapshot.point.sourceGeneration = '1';body.runtime.snapshot.sessionEpoch = '1';body.issues = ['snapshot_revision_mismatch', 'binding_mismatch', 'future_issue'];
  const original = structuredClone(body);assert.equal(validateDiagnosticReport(body, 'project', 'point'), true);assert.deepEqual(body, original);assert.equal(issueLabel('future_issue'), 'future_issue');assert.equal(issueLabel('__proto__'), '__proto__');assert.equal(issueLabel('constructor'), 'constructor');assert.match(issueLabel('binding_mismatch'), /观测绑定/);
});
test('missing, disabled and conflicting sources have no node observation', () => {
  for (const status of ['missing', 'disabled', 'ambiguous']) {
    const body = report();body.availability = 'no_observation';body.runtime = null;body.published.sourceStatus = status;
    if (status === 'missing') body.published.sources = [];
    else if (status === 'disabled') body.published.sources[0].enabled = false;
    else body.published.sources.push({...body.published.sources[0], bindingId: 'binding-other'});
    assert.equal(validateDiagnosticReport(body, 'project', 'point'), true);
    body.runtime = report().runtime;assert.equal(validateDiagnosticReport(body, 'project', 'point'), false);
  }
});
test('response validation bounds source rows and rejects duplicate or inconsistent source status', () => {
  for (const change of [body => {body.published.sources.push(body.published.sources[0]);}, body => {body.published.sourceStatus = 'ambiguous';}, body => {body.issues = ['same', 'same'];}, body => {body.runtime.snapshot.point.sourceTime.nanos = 1000000000;}, body => {body.runtime.snapshot.point.quality.raw.bits = '18446744073709551616';}]) {
    const body = report();change(body);assert.equal(validateDiagnosticReport(body, 'project', 'point'), false);
  }
  const body = report();body.published.sources = Array.from({length: 65}, (_, index) => ({...body.published.sources[0], bindingId: `binding-${index}`}));assert.equal(validateDiagnosticReport(body, 'project', 'point'), false);
});
test('authorization and baseline errors stay observable and require a manual requery', async () => {
  for (const status of [401, 403, 409, 503]) {
    let calls = 0;const client = createDiagnosticsClient(async () => {calls++;return {ok: false, status, json: async () => ({message: 'rejected'})};});
    await assert.rejects(client.point({projectId: 'project', pointId: 'point'}), error => error.status === status);
    assert.equal(calls, 1);
  }
  assert.match(diagnosticErrorMessage({status: 403}), /诊断读取权限/);assert.match(diagnosticErrorMessage({status: 409}), /版本发生变化/);assert.doesNotMatch(diagnosticErrorMessage({status: 0}), /保存结果/);
});

test('detail diagnosis refuses a different published version without changing the request scope', async () => {
  const calls = [];
  const client = createDiagnosticsClient(async url => {calls.push(url);return response(report());});
  await assert.rejects(client.point({projectId:'project', pointId:'point', expectedRevisionId:'previous'}), error => error.status === 409);
  assert.equal(calls[0], '/api/v1/diagnostics/point?projectId=project&pointId=point');
  assert.equal((await client.point({projectId:'project',pointId:'point',expectedRevisionId:'published-1'})).pointId,'point');
});
