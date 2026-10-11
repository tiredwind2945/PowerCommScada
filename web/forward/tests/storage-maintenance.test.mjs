import assert from 'node:assert/strict';
import test from 'node:test';
import {beginStorageDraft, storageDraftConflict, storageWriteRequest, storageBytes, validateStoragePolicy} from '../src/features/management/storageMaintenance.mjs';

const snapshot = () => ({policyRevision: '9007199254740993', policy: {revisionCount: 20, operationsDays: 30, operationsCount: 2000,
  auditDays: 90, auditCount: 10000, importHistoryDays: 90, importHistoryCount: 2000, logsDays: 7, logsCount: 2000,
  autoMaintenanceEnabled:false,autoMaintenanceIntervalMinutes:60,autoMaintenanceBatchRows:200,lowSpaceWarningMiB:256},
preview: {asOf: '2026-10-03T00:00:00Z', delete: {revisions: 2, operations: 4, audit: 0, importHistory: 1, logs: 8}}});

test('storage edits preserve exact revision preconditions and never alter the read snapshot', () => {
  const source = snapshot();
  const state = beginStorageDraft({snapshot: source, draftRevision: '9223372036854775806', mode: 'policy'});
  state.policy.logsCount = 100;
  assert.deepEqual(storageWriteRequest({state, snapshot: source, draftRevision: '9223372036854775806'}), {
    expectedDraftRevision: '9223372036854775806', expectedPolicyRevision: '9007199254740993', policy: {...source.policy, logsCount: 100},
  });
  assert.equal(source.policy.logsCount, 2000);
  assert.notEqual(state.preview, source.preview);
});

test('maintenance needs explicit confirmation and uses the captured preview revisions', () => {
  const source = snapshot(), state = beginStorageDraft({snapshot: source, draftRevision: '3', mode: 'maintenance'});
  assert.throws(() => storageWriteRequest({state, snapshot: source, draftRevision: '3'}), /明确确认/);
  state.confirmed = true;
  assert.deepEqual(storageWriteRequest({state, snapshot: source, draftRevision: '3'}), {expectedDraftRevision: '3', expectedPolicyRevision: '9007199254740993', confirm: true});
  state.pending = true;
  assert.throws(() => storageWriteRequest({state, snapshot: source, draftRevision: '3'}), /正在执行/);
});

test('external draft and policy changes block requests without discarding local policy or confirmation', () => {
  const source = snapshot(), state = beginStorageDraft({snapshot: source, draftRevision: '3', mode: 'policy'});
  state.policy.logsCount = 120;
  assert.match(storageDraftConflict(state, source, '4'), /工程草稿已变化/);
  assert.throws(() => storageWriteRequest({state, snapshot: source, draftRevision: '4'}), /工程草稿已变化/);
  assert.throws(() => storageWriteRequest({state, snapshot: {...source, policyRevision: '9007199254740994'}, draftRevision: '3'}), /存储策略已变化/);
  assert.equal(state.policy.logsCount, 120);
});

test('policy validation rejects unsupported, incomplete, fractional and coerced values', () => {
  const {policy} = snapshot();
  assert.deepEqual(validateStoragePolicy(policy), policy);
  for (const changed of [{...policy, revisionCount: 1}, {...policy, logsCount: 2001}, {...policy, logsDays: 1.5}, {...policy, auditDays: '90'},
    {...policy, auditCount: ''}, {...policy, autoMaintenanceEnabled:1}, {...policy,autoMaintenanceIntervalMinutes:4}, {...policy,autoMaintenanceBatchRows:1001}, {...policy,lowSpaceWarningMiB:63}, {...policy, extra: true}, Object.fromEntries(Object.entries(policy).filter(([key]) => key !== 'logsCount'))]) {
    assert.throws(() => validateStoragePolicy(changed));
  }
});

test('large disk sizes stay exact while unavailable diagnostics remain unavailable', () => {
  assert.equal(storageBytes('9223372036854775806'), '8796093022207.99 MiB（9223372036854775806 字节）');
  assert.equal(storageBytes('0'), '0.00 MiB（0 字节）');
  assert.equal(storageBytes(null), '不可用');
});
