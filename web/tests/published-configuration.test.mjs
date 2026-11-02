import test from 'node:test';
import assert from 'node:assert/strict';
import {createPublishedConfigurationClient, validatePublishedConfiguration} from '../features/project/published-client.mjs';
import {publishedFixture} from './fixtures/published-configuration.mjs';

test('published configuration reads actual connections, point bindings and directory using only GET', async () => {
  const calls = [], snapshot = publishedFixture();
  const client = createPublishedConfigurationClient({projectId: 'project-1', revisionId: 'published-1'}, async (url, options) => {
    calls.push({url, options});return new Response(JSON.stringify(snapshot));
  });
  const result = await client.read();
  assert.equal(result.channels[0].settings.remoteAddress, '192.0.2.10');assert.equal(result.points[0].inputs[0].ioa, 10);
  assert.equal(result.revisionRowVersion, '9007199254740993');assert.equal(result.nodeActualStatus, 'not_verified');
  assert.match(calls[0].url, /^\/api\/v1\/engineering\/published\?/);assert.equal(calls.length, 1);
  assert.equal(calls[0].options.method || 'GET', 'GET');assert.equal(calls[0].options.body, undefined);
});
test('mismatched revision, forged node status and broken configuration references are rejected', () => {
  const changes = [body => {body.revisionId = 'draft-1';}, body => {body.projectId = 'other';}, body => {body.nodeActualStatus = 'applied';},
    body => {body.channels[0].iec104Client.remoteAddress = '';}, body => {body.points[0].iec104Inputs[0].channelId = 'missing';},
    body => {body.directory.equipment[0].pointBindings[0].pointId = 'missing';}, body => {body.points.push(body.points[0]);},
    body => {body.channels = Array(257).fill(body.channels[0]);}, body => {body.revisionRowVersion = 1;}];
  for (const change of changes) {const body = publishedFixture();change(body);assert.throws(() => validatePublishedConfiguration(body, 'project-1', 'published-1'), error => error.status === 502);}
});
test('authorization and changed-baseline errors never retry a write or substitute a different revision', async () => {
  for (const status of [401, 403, 409]) {
    let calls = 0;const client = createPublishedConfigurationClient({projectId: 'project-1', revisionId: 'published-1'}, async () => {calls++;return new Response(JSON.stringify({message: '重新核验'}), {status});});
    await assert.rejects(client.read(), error => error.status === status);assert.equal(calls, 1);
  }
});
