import test from 'node:test';
import assert from 'node:assert/strict';
import {isPendingAlarm, summarizeAuxiliaryAlarms} from '../prototypes/aux-control-review/alarm-summary.mjs';
const alarm = (state, ack, extra = {}) => ({state, ack, severity: 'warning', ...extra});
test('recovery retains pending confirmation and contributes to the same overview and module total', () => {
  const records = Array.from({length: 5}, () => alarm('recovered', false));
  const summary = summarizeAuxiliaryAlarms(records);
  assert.equal(summary.pending.length, 5);assert.equal(summary.active.length, 0);assert.equal(summary.recoveredPending.length, 5);
  assert.equal(summary.message, '发生中 0 条 · 已恢复未确认 5 条 · 待确认共 5 条');
  assert.ok(summary.pending.every(isPendingAlarm));
});
test('acknowledging an active occurrence does not report that it recovered', () => {
  const summary = summarizeAuxiliaryAlarms([alarm('active', true), alarm('recovered', true)]);
  assert.equal(summary.active.length, 1);assert.equal(summary.pending.length, 0);assert.equal(summary.recovered.length, 1);
  assert.match(summary.message, /^发生中 1 条/);
});
test('pending active occurrences take priority without dropping recovered pending occurrences', () => {
  const recovered = alarm('recovered', false, {severity: 'danger'}), active = alarm('active', false);
  assert.deepEqual(summarizeAuxiliaryAlarms([recovered, active]).pending, [active, recovered]);
});
test('a rule with no occurrence is neither recovered nor awaiting confirmation', () => {
  const summary = summarizeAuxiliaryAlarms([alarm('recovered', false, {record: {state: {occurrenceId: ''}}})]);
  assert.equal(summary.pending.length, 0);assert.equal(summary.recovered.length, 0);
  assert.equal(summarizeAuxiliaryAlarms([]).message, '发生中 0 条 · 已恢复未确认 0 条 · 待确认共 0 条');
});
