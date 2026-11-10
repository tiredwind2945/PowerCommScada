import test from 'node:test';
import assert from 'node:assert/strict';
import {savePointHistory} from '../features/points/bulk-history.mjs';

test('bulk history sets type defaults and preserves configured policies and other point fields', async () => {
  let version = 4;
  const writes = [];
  const custom = {schemaVersion: 1, onValueChange: true, onQualityChange: true, periodicMillis: 120000, maximumGapMillis: null, floatDeadband: 1, inputSource: 'realtime'};
  const points = [{id: 'a', type: 'analog', inputs: [{ioa: 3}], historyPolicy: null},
    {id: 'b', type: 'single_point', inputs: [{ioa: 4}], historyPolicy: null},
    {id: 'c', type: 'analog', inputs: [], historyPolicy: custom}];
  const client = {save: async (revision, expected, point, editing) => {
    assert.equal(expected, String(version)); assert.equal(editing, true); writes.push(point); version++; return point;
  }, list: async () => ({revisionRowVersion: String(version)})};
  const result = await savePointHistory({client, revisionId: 'r', revisionRowVersion: '4', points, enabled: true});
  assert.equal(result.saved, 2); assert.equal(result.unchanged, 1);
  assert.equal(writes[0].historyPolicy.periodicMillis, 60000);
  assert.equal(writes[0].historyPolicy.onValueChange, false);
  assert.equal(writes[1].historyPolicy.onValueChange, true);
  assert.equal(writes[1].historyPolicy.periodicMillis, null);
  assert.deepEqual(writes[0].inputs, points[0].inputs);
  assert.deepEqual(points[2].historyPolicy, custom);
});

test('bulk history stops after unknown result and never sends later writes', async () => {
  const calls = [];
  const client = {save: async (r, v, p) => {calls.push(p.id); if (p.id === 'b') throw Object.assign(Error('unknown'), {status: 503}); return p;},
    list: async () => ({revisionRowVersion: '2'})};
  await assert.rejects(savePointHistory({client, revisionId: 'r', revisionRowVersion: '1', enabled: true,
    points: ['a', 'b', 'c'].map(id => ({id, type: 'single_point', historyPolicy: null}))}), error => error.saved === 1 && error.status === 503);
  assert.deepEqual(calls, ['a', 'b']);
});

test('bulk history disables only selected points and stops on concurrent change', async () => {
  const writes = [];
  const client = {save: async (r, v, p) => {writes.push(p); return p;}, list: async () => ({revisionRowVersion: '3'})};
  const points = [{id: 'a', type: 'analog', historyPolicy: {onValueChange: true}}, {id: 'b', type: 'analog', historyPolicy: {onValueChange: true}}];
  await assert.rejects(savePointHistory({client, revisionId: 'r', revisionRowVersion: '1', points, enabled: false}), error => error.saved === 1);
  assert.equal(writes.length, 1); assert.equal(writes[0].historyPolicy, null);
});

test('bulk history stops if a successful response does not confirm the requested policy', async () => {
  const calls = [];
  const client = {save: async (r, v, p) => {calls.push(p.id); return {...p, historyPolicy: null};}};
  await assert.rejects(savePointHistory({client, revisionId: 'r', revisionRowVersion: '1', enabled: true,
    points: [{id: 'a', type: 'analog', historyPolicy: null}, {id: 'b', type: 'analog', historyPolicy: null}]}),
  error => error.saved === 0 && error.status === 502);
  assert.deepEqual(calls, ['a']);
});
