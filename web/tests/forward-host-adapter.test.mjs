import test from 'node:test';
import assert from 'node:assert/strict';
import {createManagementClient} from '../forward/src/api/management.js';
import {forwardConfigurationResult, saveForwardConfiguration} from '../hosts/forward/configuration.mjs';

const json = (data, status = 200) => new Response(JSON.stringify(data), {status});
test('buffered editing never claims persistence; draft save preserves extensions and CAS without applying', async () => {
  const project = {schemaVersion: 6, id: 'local', channels: [{id: 'channel-stable', unknownProtocolField: {raw: 'preserve'}}], extension: {opaque: ['x', 42]}};
  assert.equal(forwardConfigurationResult({modified: true, revision: '9223372036854775806'}).stage, 'buffered');
  const calls = [], client = createManagementClient('memory', async (url, options) => {calls.push({url, options}); return json({data: {draftRevision: '9223372036854775807', project}});});
  const {snapshot, result} = await saveForwardConfiguration(client, {text: JSON.stringify(project), expectedRevision: '9223372036854775806'});
  assert.equal(result.stage, 'draftPersisted'); assert.equal(result.revision, '9223372036854775807'); assert.match(result.message, /尚未应用/);
  assert.equal(calls.length, 1); assert.equal(calls[0].url, '/api/v1/config/draft');
  assert.deepEqual(JSON.parse(calls[0].options.body), {expectedRevision: '9223372036854775806', project});
  assert.deepEqual(snapshot.project, project);
});

test('failed draft persistence returns no success or automatic retry', async () => {
  let calls = 0; const client = createManagementClient('memory', async () => {calls += 1; return json({error: {code: 'revision_conflict', message: '请读取最新草稿'}}, 409);});
  await assert.rejects(saveForwardConfiguration(client, {text: '{}', expectedRevision: 'old'}), {code: 'revision_conflict'});
  assert.equal(calls, 1);
});

test('expired Forward token closes the request scope and notifies the common shell once', async () => {
  let expired = 0, complete, oldSignal;
  const client = createManagementClient('memory', async (url, options) => {
    if (url.endsWith('/system')) return new Promise(resolve => {complete = resolve; oldSignal = options.signal;});
    return json({error: {code: 'unauthorized', message: '凭据已失效'}}, 401);
  }, {onUnauthorized: () => {expired += 1;}});
  const old = client.system(); await assert.rejects(client.configStatus(), {status: 401});
  assert.equal(expired, 1); assert.equal(oldSignal.aborted, true);
  complete(json({data: {apiVersion: '1', activeRevision: 'old'}})); await assert.rejects(old, {name: 'AbortError'});
  await assert.rejects(client.channels(), {name: 'AbortError'}); assert.equal(expired, 1);
});

test('disposing or replacing a Forward scope rejects old replies and permits only new requests', async () => {
  let complete; const client = createManagementClient('memory', async () => new Promise(resolve => {complete = resolve;}));
  const old = client.config(); client.beginScope(); complete(json({data: {draftRevision: 'old'}}));
  await assert.rejects(old, {name: 'AbortError'});
  const fresh = client.config(); complete(json({data: {draftRevision: 'new'}}));
  assert.deepEqual(await fresh, {draftRevision: 'new'}); client.dispose();
});
