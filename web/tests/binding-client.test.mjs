import test from 'node:test';
import assert from 'node:assert/strict';
import {bindingView, bindingsOf, createScadaBindingClient} from '../features/bindings/scada-client.mjs';

const context = {projectId: 'project-a', csrfToken: 'csrf'};
const revisionVersion = '9007199254740995';
const historyPolicy = {schemaVersion: 1, onValueChange: true, onQualityChange: false,
  periodicMillis: 5000, maximumGapMillis: 12000, floatDeadband: 0, inputSource: 'events'};
const backup = {bindingId: 'backup', channelId: 'channel-b', ioa: 10, typeId: 30, enabled: false};
const primary = {bindingId: 'primary', channelId: 'channel-a', ioa: 11, typeId: 1, enabled: true};
const owner = {id: 'point-a', name: '断路器位置', type: 'single_point', unit: '',
  rowVersion: '9007199254740993', inputs: [backup, primary], historyPolicy};
const json = (value, status = 200) => new Response(JSON.stringify(value), {status});
const stored = (point, overrides = {}) => ({schemaVersion: '1', projectId: context.projectId,
  revisionId: 'draft-a', pointId: point.id, name: point.name, type: point.type, unit: point.unit,
  iec104Inputs: point.inputs, historyPolicy: point.historyPolicy,
  rowVersion: '9007199254740994', ...overrides});

test('binding list keeps complete owners and filters only the visible binding rows', async () => {
  let request;
  const page = {schemaVersion: '1', projectId: context.projectId, revisionId: 'draft-a',
    revisionRowVersion: revisionVersion, points: [stored(owner)], nextAfterPointId: null};
  const client = createScadaBindingClient(context, async (url, options) => {
    request = {url, options}; return json(page);
  });
  const result = await client.list('draft-a', {channelId: 'channel-a'});
  assert.equal(new URL(request.url, 'http://localhost').searchParams.get('channelId'), 'channel-a');
  assert.equal(result.revisionRowVersion, revisionVersion);
  assert.equal(result.nextAfterPointId, null);
  assert.deepEqual(result.points[0].inputs, owner.inputs);
  assert.deepEqual(result.points[0].historyPolicy, historyPolicy);
  assert.deepEqual(result.bindings, [bindingView(owner, primary)]);
  assert.deepEqual(bindingsOf([owner]), [bindingView(owner, backup), bindingView(owner, primary)]);
});

test('editing one binding preserves complete history, other disabled bindings and large CAS versions', async () => {
  const original = structuredClone(owner);
  const modified = {...bindingView(owner, primary), ioa: 12, enabled: false};
  let request;
  const client = createScadaBindingClient(context, async (url, options) => {
    request = {url, options};
    const body = JSON.parse(options.body);
    return json(stored(owner, {iec104Inputs: body.iec104Inputs}));
  });
  const result = await client.save('draft-a', revisionVersion, owner, modified, primary.bindingId);
  const body = JSON.parse(request.options.body);
  assert.equal(request.url, '/api/v1/draft-points');
  assert.equal(request.options.method, 'PUT');
  assert.equal(request.options.headers['X-CSRF-Token'], context.csrfToken);
  assert.equal(body.expectedPointRowVersion, owner.rowVersion);
  assert.equal(body.expectedRevisionRowVersion, revisionVersion);
  assert.equal(body.pointId, owner.id); assert.equal(body.name, owner.name);
  assert.equal(body.type, owner.type); assert.equal(body.unit, owner.unit);
  assert.deepEqual(body.historyPolicy, historyPolicy);
  assert.deepEqual(body.iec104Inputs, [backup, {...primary, ioa: 12, enabled: false}]);
  assert.deepEqual(result.inputs, body.iec104Inputs);
  assert.deepEqual(owner, original);
  assert.equal(Object.hasOwn(body, 'direction'), false);
  assert.equal(Object.hasOwn(body, 'approved'), false);
});

test('adding a binding updates its existing owner without replacing siblings', async () => {
  let request;
  const client = createScadaBindingClient(context, async (_url, options) => {
    request = JSON.parse(options.body); return json(stored(owner, {iec104Inputs: request.iec104Inputs}));
  });
  const binding = {...bindingView(owner, primary), id: 'extra', ioa: 15, enabled: false};
  await client.save('draft-a', revisionVersion, owner, binding, undefined);
  assert.deepEqual(request.iec104Inputs, [...owner.inputs,
    {bindingId: binding.id, channelId: binding.channelId, ioa: binding.ioa, typeId: binding.typeId, enabled: false}]);
  assert.deepEqual(request.historyPolicy, historyPolicy);
});

test('removing the last binding keeps the logical point and complete history policy', async () => {
  const single = {...owner, inputs: [primary]};
  let request;
  const client = createScadaBindingClient(context, async (url, options) => {
    request = {url, options}; return json(stored(single, {iec104Inputs: []}));
  });
  const result = await client.remove('draft-a', revisionVersion, single, primary.bindingId);
  const body = JSON.parse(request.options.body);
  assert.equal(request.url, '/api/v1/draft-points'); assert.equal(request.options.method, 'PUT');
  assert.equal(body.pointId, single.id); assert.equal(body.type, single.type);
  assert.deepEqual(body.iec104Inputs, []); assert.deepEqual(body.historyPolicy, historyPolicy);
  assert.equal(result.id, single.id); assert.deepEqual(result.inputs, []);
  assert.deepEqual(single.inputs, [primary]);
});

test('rejects owner moves, output direction, identity changes, duplicates, bounds and incompatible types before writing', async () => {
  let calls = 0;
  const client = createScadaBindingClient(context, async () => {calls++; return json({});});
  const binding = bindingView(owner, primary);
  for (const invalid of [
    {...binding, pointId: 'other-point'}, {...binding, direction: 'output'},
    {...binding, id: 'changed-id'}, {...binding, typeId: 13},
    {...binding, ioa: 16777216}, {...binding, enabled: 'false'},
    {...binding, channelId: backup.channelId, ioa: backup.ioa, typeId: backup.typeId}
  ]) await assert.rejects(client.save('draft-a', revisionVersion, owner, invalid, primary.bindingId), {status: 400});
  await assert.rejects(client.save('draft-a', revisionVersion, owner, binding, undefined), {status: 400});
  await assert.rejects(client.save('draft-a', revisionVersion, owner, binding, 'missing'), {status: 400});
  await assert.rejects(client.remove('draft-a', revisionVersion, owner, 'missing'), {status: 400});
  const duplicated = {...owner, inputs: [primary, primary]};
  await assert.rejects(client.remove('draft-a', revisionVersion, duplicated, primary.bindingId), {status: 400});
  await assert.rejects(client.save('draft-a', '18446744073709551615', owner, binding, primary.bindingId), {status: 400});
  await assert.rejects(client.save('draft-a', revisionVersion, {...owner, rowVersion: 3}, binding, primary.bindingId), {status: 400});
  const full = {...owner, inputs: Array.from({length: 16}, (_, index) => ({...primary,
    bindingId: `binding-${index}`, ioa: index, enabled: false}))};
  await assert.rejects(client.save('draft-a', revisionVersion, full,
    {...binding, id: 'too-many', ioa: 20}, undefined), {status: 400});
  assert.equal(calls, 0);
});

test('preserves authorization and stale write errors without retrying or mutating owners', async () => {
  for (const status of [401, 403, 409]) {
    let calls = 0;
    const before = structuredClone(owner);
    const client = createScadaBindingClient(context, async () => {
      calls++; return json({code: 'DRAFT_POINT_CONFLICT', message: '草稿已变化'}, status);
    });
    await assert.rejects(client.save('draft-a', revisionVersion, owner,
      {...bindingView(owner, primary), ioa: 12}, primary.bindingId), {status, code: 'DRAFT_POINT_CONFLICT'});
    assert.equal(calls, 1); assert.deepEqual(owner, before);
  }
});

test('lost or mismatched write responses stay uncertain and never trigger a second request', async () => {
  for (const response of [null, stored(owner, {projectId: 'other-project'}), stored(owner, {rowVersion: 3})]) {
    let calls = 0;
    const client = createScadaBindingClient(context, async () => {
      calls++;
      if (!response) throw new Error('response lost after server commit');
      return json(response);
    });
    await assert.rejects(client.remove('draft-a', revisionVersion, owner, primary.bindingId), {status: response ? 502 : 0});
    assert.equal(calls, 1);
  }
});

test('a successful binding write with invalid JSON is uncertain, preserves its owner and never retries', async () => {
  const before = structuredClone(owner);
  let calls = 0;
  const client = createScadaBindingClient(context, async (url, options) => {
    calls++;
    assert.equal(url, '/api/v1/draft-points');
    assert.equal(options.method, 'PUT');
    return new Response('{"pointId":', {status: 200, headers: {'Content-Type': 'application/json'}});
  });
  await assert.rejects(client.save('draft-a', revisionVersion, owner,
    {...bindingView(owner, primary), ioa: 12}, primary.bindingId), {status: 502});
  assert.equal(calls, 1);
  assert.deepEqual(owner, before);
});

test('invalid JSON authorization and conflict responses retain their HTTP status without retrying', async () => {
  for (const status of [403, 409]) {
    const before = structuredClone(owner);
    let calls = 0;
    const client = createScadaBindingClient(context, async () => {
      calls++;
      return new Response('{"message":', {status, headers: {'Content-Type': 'application/json'}});
    });
    await assert.rejects(client.remove('draft-a', revisionVersion, owner, primary.bindingId), {status});
    assert.equal(calls, 1);
    assert.deepEqual(owner, before);
  }
});
