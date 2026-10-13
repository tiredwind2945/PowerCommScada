import test from 'node:test';
import assert from 'node:assert/strict';
import {createDiagnosticQuery} from '../features/diagnostics/query.mjs';

function setup() {
  const states = [], requests = [];let expired = 0;
  const query = createDiagnosticQuery({read: (scope, signal) => new Promise((resolve, reject) => requests.push({scope, signal, resolve, reject})), onState: value => states.push(value), onSessionExpired: () => expired++});
  return {query, states, requests, expired: () => expired};
}
test('manual requery clears its previous result and authorization failure leaves no old data', async () => {
  const state = setup();const scope = {projectId: 'project', pointId: 'point'};
  const first = state.query.run(scope);state.requests[0].resolve({value: 'old'});await first;
  assert.equal(state.states.at(-1).result.value, 'old');
  const second = state.query.run(scope);assert.equal(state.states.at(-1).result, null);assert.equal(state.states.at(-1).busy, true);
  state.requests[1].reject(Object.assign(new Error('denied'), {status: 403}));await second;
  assert.equal(state.states.at(-1).result, null);assert.equal(state.states.at(-1).error.status, 403);assert.equal(state.expired(), 0);
});
test('changing conditions or leaving the workspace aborts a request and ignores late data', async () => {
  const state = setup();const pending = state.query.run({projectId: 'project', pointId: 'old'});
  state.query.clear();assert.equal(state.requests[0].signal.aborted, true);
  const afterClear = state.states.length;state.requests[0].resolve({value: 'late'});await pending;
  assert.equal(state.states.length, afterClear);assert.deepEqual(state.states.at(-1), {busy: false, result: null, error: null});
});
test('a superseded 401 cannot expire a replacement session', async () => {
  const state = setup();const old = state.query.run({pointId: 'old'}), current = state.query.run({pointId: 'current'});
  state.requests[0].reject(Object.assign(new Error('expired'), {status: 401}));await old;
  assert.equal(state.expired(), 0);assert.equal(state.states.at(-1).busy, true);
  state.requests[1].resolve({pointId: 'current'});await current;assert.equal(state.states.at(-1).result.pointId, 'current');
});
test('a current 401 clears data and notifies session expiry once', async () => {
  const state = setup();const pending = state.query.run({pointId: 'point'});
  state.requests[0].reject(Object.assign(new Error('expired'), {status: 401}));await pending;
  assert.equal(state.expired(), 1);assert.equal(state.states.at(-1).result, null);assert.equal(state.states.at(-1).busy, false);
});
test('disposed epoch does not produce results or start new requests', async () => {
  const state = setup();const pending = state.query.run({pointId: 'point'});state.query.dispose();
  assert.equal(state.requests[0].signal.aborted, true);const count = state.states.length;
  state.requests[0].reject(Object.assign(new Error('expired'), {status: 401}));await pending;
  await state.query.run({pointId: 'other'});assert.equal(state.states.length, count);assert.equal(state.requests.length, 1);assert.equal(state.expired(), 0);
});
