import test from 'node:test';
import assert from 'node:assert/strict';
import { createScreenClient, createAuxiliaryLocationClient } from '../features/screens/client.mjs';

const context = { projectId: 'project', revisionId: 'draft', csrfToken: 'token' };
const point = (n = 1) => ({ pointId: `point-${String(n).padStart(3, '0')}`, name: `主变温度 ${n}`, type: 'analog', unit: '℃', nodes: ['node-1'] });
const page = () => ({ schemaVersion: 1, projectId: 'project', revisionId: 'draft', revisionRowVersion: '9007199254740993', points: [point()], nextAfterPointId: null });
const clientFor = (body, inspect = () => {}) => createScreenClient(context, async (url, options) => {
  inspect(url, options);
  return { ok: true, status: 200, json: async () => body };
});

test('auxiliary location client has no batch API and uses the separate bounded point route', async()=>{
  const calls=[];
  const client=createAuxiliaryLocationClient(context,async(url,options)=>{
    calls.push(new URL(url,'http://localhost').pathname);
    return {ok:true,status:200,json:async()=>page()};
  });
  assert.equal(client.saveBatch,undefined);assert.equal(client.batchOperation,undefined);
  await client.points();assert.deepEqual(calls,['/api/v1/auxiliary/locations/points']);
});

test('screen point search trims and encodes literal name/ID search with an independent cursor', async () => {
  let captured;
  const body = page(); body.points = [point(2)];
  const client = clientFor(body, (url, options) => { captured = { url: new URL(url, 'http://localhost'), options }; });
  const returned = await client.points({ search: '  温度 %_!\\ + A&B  ', afterPointId: 'point-001' });
  assert.equal(captured.url.pathname, '/api/v1/screens/points');
  assert.equal(captured.url.searchParams.get('search'), '温度 %_!\\ + A&B');
  assert.equal(captured.url.searchParams.get('afterPointId'), 'point-001');
  assert.equal(captured.url.searchParams.get('limit'), '50');
  assert.equal(captured.options.credentials, 'same-origin');
  assert.equal(captured.options.cache, 'no-store');
  assert.equal(returned.revisionRowVersion, '9007199254740993');
});

test('empty point search keeps the original bounded directory request', async () => {
  const client = clientFor(page(), url => {
    const query = new URL(url, 'http://localhost').searchParams;
    assert.equal(query.has('search'), false);
    assert.equal(query.has('afterPointId'), false);
  });
  await client.points({ search: ' \t ' });
  await client.points();
});

test('point search validates input length and point ID before making a request', async () => {
  let requests = 0;
  const client = clientFor(page(), () => ++requests);
  for (const fields of [{ search: '温'.repeat(129) }, { search: null }, { afterPointId: '../hidden' }, { afterPointId: 'x'.repeat(65) }])
    await assert.rejects(client.points(fields), /搜索或游标/);
  assert.equal(requests, 0);
  await client.points({ search: '温'.repeat(128) });
  assert.equal(requests, 1);
});

test('point pages reject scope, version, malformed values, duplicates and ordering', async () => {
  const mutations = [
    body => { body.projectId = 'other'; },
    body => { body.revisionId = 'other'; },
    body => { body.revisionRowVersion = '0'; },
    body => { body.revisionRowVersion = 3; },
    body => { body.revisionRowVersion = '18446744073709551616'; },
    body => { body.points = Array.from({ length: 51 }, (_, n) => point(n)); },
    body => { body.points[0].pointId = '../other'; },
    body => { body.points[0].name = ''; },
    body => { body.points[0].unit = 'x'.repeat(33); },
    body => { delete body.points[0].type; },
    body => { body.points[0].type = 'unknown'; },
    body => { body.points[0].nodes = ['node-1', 'node-1']; },
    body => { body.points[0].nodes = ['../other']; },
    body => { body.points[0].nodes = Array.from({ length: 17 }, (_, n) => `node-${n}`); },
    body => { body.points = [point(2), point(1)]; },
    body => { body.points = [point(1), point(1)]; },
    body => { body.nextAfterPointId = 'point-999'; },
    body => { delete body.nextAfterPointId; }
  ];
  for (const mutate of mutations) {
    const body = page(); mutate(body);
    await assert.rejects(clientFor(body).points(), reason => reason.status === 502);
  }
  await assert.rejects(clientFor(page()).points({ afterPointId: 'point-001' }), reason => reason.status === 502);
});

test('next point cursor must be the last visible point in a full page', async () => {
  const body = page(); body.points = Array.from({ length: 50 }, (_, n) => point(n + 1)); body.nextAfterPointId = 'point-050';
  assert.equal((await clientFor(body).points()).nextAfterPointId, 'point-050');
  body.nextAfterPointId = 'point-049';
  await assert.rejects(clientFor(body).points(), reason => reason.status === 502);
});

test('point picker aborts its own request and preserves HTTP authorization failures', async () => {
  const controller = new AbortController();
  let fetchSignal;
  const client = createScreenClient(context, async (_url, options) => {
    fetchSignal = options.signal;
    controller.abort();
    assert.equal(fetchSignal.aborted, true);
    return { ok: false, status: 403, json: async () => ({ code: 'SCREEN_ACCESS_DENIED', message: '授权撤销' }) };
  });
  await assert.rejects(client.points({ signal: controller.signal }), reason => reason.status === 403 && reason.code === 'SCREEN_ACCESS_DENIED');
});
