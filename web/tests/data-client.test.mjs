import test from 'node:test';
import assert from 'node:assert/strict';
import {createDataClient, validatePointSet} from '../features/data/client.mjs';
const point = {pointId: 'point', bindingId: 'binding', channelId: 'channel', sourceGeneration: '1', value: {kind: 'uint64', value: '18446744073709551615'}, quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null}, sourceTime: null, receivedTime: {seconds: '1', nanos: 2}};
const state = {schemaVersion: 1, projectId: 'project', nodeId: 'node', instanceId: 'instance', configRevision: 'revision', streamId: 'stream', sessionEpoch: '1', nextSequence: '2', availability: 'current', point};
const set = {schemaVersion: 1, projectId: 'project', points: [{nodeId: 'node', pointId: 'point', availability: 'current', state}]};
const metadata = {pointId: 'point', name: '累计量', unit: '', valueKind: 'counter', metadataRevisionId: 'revision', metadataUnavailable: false, sourceStatus: 'active', sources: [{nodeId: 'node', channelId: 'channel', bindingId: 'binding', enabled: true}], canReadRealtime: false, canReadHistory: true, historySources: ['realtime']};
const response = body => ({ok: true, status: 200, json: async () => body});
test('catalog URI queries preserve Chinese text, spaces and literal plus separately', async () => {
  const calls = [], search = '测量点 01+备用';
  const client = createDataClient({projectId: 'project'}, async url => {
    calls.push(url);
    if (url.includes('/projects?')) return response({schemaVersion: 1, purpose: 'realtime', projects: [], nextAfterProjectId: null});
    if (url.includes('/channels?')) return response({schemaVersion: 1, projectId: 'project', purpose: 'realtime', activeRevisionId: 'revision', channels: [], nextAfterChannelKey: null});
    return response({schemaVersion: 1, projectId: 'project', purpose: 'realtime', activeRevisionId: 'revision', points: [], nextAfterPointId: null});
  });
  await client.projects({q: search});
  await client.channels({projectId: 'project', q: search});
  await client.points({projectId: 'project', q: search});
  assert.equal(calls.length, 3);
  for (const url of calls) {
    const encoded = url.split('?')[1].split('&').find(field => field.startsWith('q=')).slice(2);
    assert.equal(encoded, '%E6%B5%8B%E9%87%8F%E7%82%B9%2001%2B%E5%A4%87%E7%94%A8');
    assert.equal(decodeURIComponent(encoded), search, 'URI decoding matches Qt QUrlQuery without form-style plus replacement');
    assert.equal(encoded.includes('+'), false);
  }
});
test('history directory asks for history purpose without edit or realtime grants', async () => {
  const calls = [];
  const client = createDataClient({projectId: 'project', purpose: 'history'}, async (url, options) => {calls.push({url, options});return response({schemaVersion: 1, projectId: 'project', purpose: 'history', activeRevisionId: null, points: [{...metadata, sourceStatus: 'archived', sources: [], metadataRevisionId: null}], nextAfterPointId: null});});
  const body = await client.points({projectId: 'project', limit: 8});
  assert.equal(body.points[0].sourceStatus, 'archived');assert.match(calls[0].url, /purpose=history/);assert.equal(calls[0].options.credentials, 'same-origin');assert.equal(calls[0].options.cache, 'no-store');
});
test('equipment project discovery uses its own purpose and rejects a point-directory response', async () => {
  let requested;
  const body = {schemaVersion: 1, purpose: 'equipment', projects: [{projectId: 'project', name: '设备只读工程', status: 'active', activeRevisionId: 'revision'}], nextAfterProjectId: null};
  const client = createDataClient({purpose: 'equipment'}, async url => {requested = url; return response(body);});
  assert.equal((await client.projects()).projects[0].projectId, 'project');
  assert.match(requested, /purpose=equipment/);
  body.purpose = 'realtime';
  await assert.rejects(client.projects(), /范围/);
});
test('catalog client rejects wrong project, active version and repeated point identities', async () => {
  const base = {schemaVersion: 1, projectId: 'project', purpose: 'realtime', activeRevisionId: 'revision', points: [metadata], nextAfterPointId: null};
  for (const mutation of [body => {body.projectId = 'other';}, body => {body.activeRevisionId = 'old';}, body => {body.points.push(metadata);}]) {
    const body = structuredClone(base);mutation(body);
    const client = createDataClient({projectId: 'project'}, async () => response(body));
    await assert.rejects(client.points({projectId: 'project', expectedActiveRevisionId: 'revision'}), /范围|版本|目录/);
  }
});
test('set validation rejects binding swaps, missing and duplicate entries', () => {
  const references = [{nodeId: 'node', pointId: 'point'}];
  assert.equal(validatePointSet(set, 'project', references, 'revision', [metadata]), set);
  for (const mutation of [body => {body.points[0].state.configRevision = '';}, body => {body.points[0].state.point.bindingId = 'other';}, body => {body.points = [];}, body => {body.points[0].pointId = 'other';}]) {
    const body = structuredClone(set);mutation(body);assert.throws(() => validatePointSet(body, 'project', references, 'revision', [metadata]));
  }
});
test('a retained older revision is stale without rewriting source quality or losing the original revision', () => {
  const old = structuredClone(set);
  old.points[0].state.configRevision = 'old';
  old.points[0].state.point.bindingId = 'old-binding';
  const result = validatePointSet(old, 'project', [{nodeId:'node',pointId:'point'}], 'revision', [metadata]);
  assert.equal(result.points[0].availability, 'stale');
  assert.equal(result.points[0].state.availability, 'stale');
  assert.equal(result.points[0].state.configRevision, 'old');
  assert.equal(result.points[0].state.point.quality.freshness, 'fresh');
  assert.equal(old.points[0].availability, 'current');
});
test('history preserves original revision and full nanosecond pagination cursor', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const cursor = {seconds: '1', nanos: 2, nodeId: 'node', instanceId: 'instance', streamId: 'stream', sessionEpoch: '9007199254740993', sequence: '18446744073709551614'};
  let url;
  const client = createDataClient({projectId: 'project'}, async path => {url = path;return response({schemaVersion: 1, projectId: 'project', pointId: 'point', from: range.from, through: range.through, truncated: true, nextAfter: cursor, samples: [{nodeId: 'node', instanceId: 'instance', configRevision: 'old-revision', streamId: 'stream', sessionEpoch: cursor.sessionEpoch, sequence: cursor.sequence, point}]});});
  const result = await client.history('point', 'realtime', range, {...cursor, sequence: '18446744073709551613'});
  assert.equal(result.samples[0].point.value.value, '18446744073709551615');assert.equal(result.samples[0].configRevision, 'old-revision');
  assert.match(url, /afterSessionEpoch=9007199254740993/);assert.match(url, /afterSequence=18446744073709551613/);assert.equal(result.nextAfter.nanos, 2);
});
test('trends rejects partial or unexpected point result rather than displaying a partial group', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const client = createDataClient({projectId: 'project'}, async () => response({schemaVersion: 1, projectId: 'project', from: range.from, through: range.through, series: [{pointId: 'point', truncated: false, samples: []}]}));
  await assert.rejects(client.trends(['point', 'second'], range), /范围/);
});
test('authorization failure stays observable as a status to clear UI state', async () => {
  const client = createDataClient({projectId: 'project'}, async () => ({ok: false, status: 403, json: async () => ({message: 'denied'})}));
  await assert.rejects(client.points({projectId: 'project'}), reason => reason.status === 403);
});
test('precise graphic point lookup does not accept a fuzzy result or cursor', async () => {
  let requested;
  const client = createDataClient({projectId: 'project', purpose: 'history'}, async url => {requested = url;return response({schemaVersion: 1, projectId: 'project', purpose: 'history', activeRevisionId: null, points: [metadata], nextAfterPointId: null});});
  await client.points({projectId: 'project', exactPointId: 'point', limit: 32});
  assert.match(requested, /exactPointId=point/);assert.doesNotMatch(requested, /[?&]q=|afterPointId=|channelKey=/);
  await assert.rejects(client.points({projectId: 'project', exactPointId: 'other'}), /精确/);
});
test('source ordered point pages accept provenance order and reject repeated cursor', async () => {
  const body={schemaVersion:1,projectId:'project',purpose:'realtime',activeRevisionId:'revision',points:[{...metadata,pointId:'z'},{...metadata,pointId:'a'}],nextAfterPointId:'a'};
  const client=createDataClient({projectId:'project',purpose:'realtime'},async()=>response(body));
  const result=await client.points({projectId:'project',order:'source',limit:2});
  assert.deepEqual(result.points.map(p=>p.pointId),['z','a']);
  await assert.rejects(client.points({projectId:'project',limit:2}),/范围/);
  await assert.rejects(client.points({projectId:'project',order:'source',afterPointId:'z',expectedActiveRevisionId:'revision',limit:2}),/范围/);
});
test('history rejects a cursor that does not advance and samples outside the fixed window', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const after = {seconds: '1', nanos: 2, nodeId: 'node', instanceId: 'instance', streamId: 'stream', sessionEpoch: '1', sequence: '2'};
  const sample = {nodeId: 'node', instanceId: 'instance', configRevision: 'revision', streamId: 'stream', sessionEpoch: '1', sequence: '2', point};
  const body = {schemaVersion: 1, projectId: 'project', pointId: 'point', from: range.from, through: range.through, samples: [sample], truncated: true, nextAfter: after};
  const client = createDataClient({projectId: 'project'}, async () => response(body));
  await assert.rejects(client.history('point', 'realtime', range, after), /游标/);
  body.truncated = false;body.nextAfter = null;body.samples[0] = {...sample, point: {...point, receivedTime: {seconds: '2', nanos: 0}}};
  await assert.rejects(client.history('point', 'realtime', range, null), /时间范围/);
});
test('old history channel filter does not replace the latest metadata source provenance', async () => {
  const body = {schemaVersion: 1, projectId: 'project', purpose: 'history', activeRevisionId: 'revision', points: [{...metadata, sources: [{nodeId: 'new-node', channelId: 'new-channel', bindingId: 'binding', enabled: true}]}], nextAfterPointId: null};
  const client = createDataClient({projectId: 'project', purpose: 'history'}, async () => response(body));
  const result = await client.points({projectId: 'project', channelKey: 'old-channel-key'});
  assert.equal(result.points[0].sources[0].nodeId, 'new-node');
  body.points[0].historySources = ['realtime', 'realtime'];
  await assert.rejects(client.points({projectId: 'project'}), /目录/);
});
test('snapshot export requests one original window and preserves exact samples', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const sample = {nodeId: 'node', instanceId: 'instance', configRevision: 'revision', streamId: 'stream', sessionEpoch: '1', sequence: '7', point};
  const body = {schemaVersion: 1, kind: 'history', projectId: 'project', pointId: 'point', ...range, timeZone: 'UTC', timeBasis: 'received', generatedAt: '2026-10-24T00:00:00.000Z', producerVersion: 'development', complete: true, snapshotConsistency: 'repeatableRead', pageCount: 1, sampleCount: 1, samples: [sample]};
  let requested;
  const client = createDataClient({projectId: 'project'}, async url => {requested = url;return response(body);});
  const result = await client.snapshotExport('point', 'realtime', range);
  assert.equal(result.samples[0].point.value.value, '18446744073709551615');
  assert.match(requested, /points-export\?/);assert.match(requested, /limit=500/);assert.doesNotMatch(requested, /after/);
  for (const mutate of [b => {b.complete = false;}, b => {b.sampleCount = 2;}, b => {b.samples.push(sample);b.sampleCount = 2;}, b => {b.timeZone = 'local';}, b => {b.kind = 'soe';}]) {
    const bad = structuredClone(body);mutate(bad);
    const broken = createDataClient({projectId: 'project'}, async () => response(bad));
    await assert.rejects(broken.snapshotExport('point', 'realtime', range), /快照|样本/);
  }
});
test('aggregate validates complete contiguous buckets, segment counts and raw typed witnesses', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const sample = {nodeId: 'node', instanceId: 'instance', configRevision: 'revision', streamId: 'stream', sessionEpoch: '1', sequence: '7', point};
  const body = {schemaVersion: 1, projectId: 'project', pointId: 'point', ...range, timeBasis: 'received', snapshotConsistency: 'repeatableRead', complete: true, bucketSeconds: 1, maximumGapSeconds: 10, scannedCount: '9', buckets: [{from: range.from, through: {seconds: '1', nanos: 0}, count: '0', missing: true, segments: []}, {from: {seconds: '1', nanos: 0}, through: range.through, count: '9', missing: false, segments: [{count: '9', numeric: true, minimum: sample, maximum: sample, representatives: [sample]}]}]};
  const client = createDataClient({projectId: 'project'}, async () => response(body));
  const result = await client.aggregate('point', range, 1, 10);
  assert.equal(result.samples[0].point.value.value, '18446744073709551615');assert.equal(result.aggregationBuckets[0].missing, true);
  for (const mutate of [b => {b.buckets[1].count = '8';}, b => {b.scannedCount = '10';}, b => {b.buckets[0].through.seconds = '2';}, b => {b.buckets[1].segments[0].representatives[0].point.pointId = 'other';}]) {
    const bad = structuredClone(body);mutate(bad);
    const broken = createDataClient({projectId: 'project'}, async () => response(bad));
    await assert.rejects(broken.aggregate('point', range, 1, 10), /聚合/);
  }
});
test('retention shows actual watermarks and keeps management separate from one explicit execute request', async () => {
  const inspection = {enabled: false, rowVersion: '0', retentionDays: 1095, retainedFrom: null, retainedRows: '18446744073709551615', retainedPayloadBytes: '9007199254740993', baselinePresent: false, consumerWatermarks: [{nodeId: 'node', streamId: 'stream', sourceNext: '8', historyNext: '7', alarmNext: '8'}], blockers: ['retentionDisabled', 'unfinishedEventConsumer'], cleanupEligible: false};
  const calls = [];
  const client = createDataClient({projectId: 'project', csrfToken: 'csrf'}, async (url, options) => {
    calls.push({url, options});
    return response({schemaVersion: 1, projectId: 'project', pointId: 'point', kind: 'history', result: inspection});
  });
  assert.equal((await client.retention('point', 'history')).retainedRows, '18446744073709551615');
  inspection.cleanupEligible = true;
  await assert.rejects(client.retention('point', 'history'), /水位/);
  let requests = 0;
  const uncertain = createDataClient({projectId: 'project', csrfToken: 'csrf'}, async (url, options) => {
    ++requests;assert.equal(url, '/api/v1/history/retention');
    assert.deepEqual(JSON.parse(options.body), {schemaVersion: 1, projectId: 'project', pointId: 'point', kind: 'history', action: 'execute', operationId: 'original-operation'});
    assert.equal(options.headers['X-CSRF-Token'], 'csrf');
    return {ok: false, status: 503, json: async () => ({message: '请查原操作'})};
  });
  await assert.rejects(uncertain.retentionAction('point', 'history', 'execute', {operationId: 'original-operation'}), reason => reason.status === 503);
  assert.equal(requests, 1);
});
test('calculated history uses its own cursor and keeps null outcomes without acquisition identifiers', async () => {
  const range = {from: {seconds: '0', nanos: 0}, through: {seconds: '2', nanos: 0}};
  const calculated = {schemaVersion: 1, sourceKind: 'calculated', projectId: 'project', configRevision: 'revision', pointId: 'point', definitionSha256: 'a'.repeat(64), executionId: 'execution', sequence: '9007199254740993', availability: 'unavailable', value: null, quality: {...point.quality, validity: 'bad', freshness: 'unknown'}, sourceTime: null, calculatedAt: {seconds: '1', nanos: 2}, dependencies: ['input'], evidence: [], errorCode: 'CALCULATION_INPUT_MISSING'};
  const next = {seconds: '1', nanos: 2, sourceKind: 'calculated', executionId: 'execution', sequence: calculated.sequence};
  let url;
  const body = {schemaVersion: 1, projectId: 'project', pointId: 'point', ...range, samples: [calculated], truncated: true, nextAfter: next};
  const client = createDataClient({projectId: 'project'}, async path => {url = path;return response(body);});
  const result = await client.history('point', 'realtime', range, {...next, sequence: '9007199254740992'});
  assert.equal(result.samples[0].point.value, null);assert.equal(result.samples[0].inputSource, 'calculated');assert.equal('bindingId' in result.samples[0].point, false);
  assert.match(url, /afterSourceKind=calculated/);assert.match(url, /afterExecutionId=execution/);assert.doesNotMatch(url, /afterNodeId|afterStreamId/);
  calculated.nodeId = 'fake-center';
  await assert.rejects(client.history('point', 'realtime', range, null), /来源/);
});
test('calculated points appear in the history directory without an acquisition source', async () => {
  const calculated = {...metadata, sourceStatus: 'calculated', sources: [], canReadRealtime: true, canReadHistory: true, historySources: ['realtime']};
  const client = createDataClient({projectId: 'project', purpose: 'history'}, async () => response({schemaVersion: 1, projectId: 'project', purpose: 'history', activeRevisionId: 'revision', points: [calculated], nextAfterPointId: null}));
  assert.equal((await client.points({projectId: 'project'})).points[0].sourceStatus, 'calculated');
});

test('history recording state is independent of stored history sources and rejects unknown enum values', async () => {
  let point = {...metadata, historyRecording:'disabled', historySources:['realtime']};
  const client = createDataClient({projectId:'project'}, async () => response({schemaVersion:1,projectId:'project',purpose:'realtime',activeRevisionId:'revision',points:[point],nextAfterPointId:null}));
  assert.equal((await client.points({})).points[0].historyRecording,'disabled');
  point = {...point, historyRecording:'realtime', historySources:[]};
  assert.equal((await client.points({})).points[0].historySources.length,0);
  point = {...point, historyRecording:'unsupported'};
  assert.equal((await client.points({})).points[0].historyRecording,'unsupported');
  point = {...point, historyRecording:'writing-successfully'};
  await assert.rejects(() => client.points({}), /目录|游标/);
});

test('运行点表只接受单点完整状态映射，空或旧服务无字段保持兼容',async()=>{
 const mapping={schemaVersion:1,falseText:'正常',trueText:'告警'};
 const get=async item=>createDataClient({projectId:'project'},async()=>response({schemaVersion:1,projectId:'project',purpose:'realtime',activeRevisionId:'revision',points:[item],nextAfterPointId:null})).points({projectId:'project'});
 const single={...metadata,valueKind:'single_point',stateSemantics:mapping};
 assert.deepEqual((await get(single)).points[0].stateSemantics,mapping);
 assert.equal((await get({...single,stateSemantics:null})).points[0].stateSemantics,null);
 await assert.rejects(get({...single,stateSemantics:{...mapping,trueText:''}}),{status:502});
 await assert.rejects(get({...single,valueKind:'analog'}),{status:502});
});
test('分页索引只接受当前修订的授权点 ID 和正确游标', async () => {
  const body={schemaVersion:1,purpose:'realtime',projectId:'project',activeRevisionId:'revision',indexFingerprint:'a'.repeat(64),points:[{pointId:'p-1'},{pointId:'p-2'}],nextAfterPointId:'p-2'};
  let requested;
  const client=createDataClient({projectId:'project',purpose:'realtime'},async url=>{requested=url;return response(body);});
  const fields={projectId:'project',order:'source',limit:400,expectedActiveRevisionId:'revision'};
  await client.pointIndex(fields);assert.match(requested,/indexOnly=1/);assert.match(requested,/limit=400/);
  body.points[0].name='unexpected';await assert.rejects(client.pointIndex(fields),/索引/);
  delete body.points[0].name;body.points[1].pointId='p-1';await assert.rejects(client.pointIndex(fields),/索引/);
});

test('coverage distinguishes missing values, retained stale originals and real bad quality', () => {
  const coverage={schemaVersion:1,catalogSha256:'a'.repeat(64),pointAvailability:'current',streamTrusted:true,baselineSequence:'1',bindingId:'binding',channelId:'channel'};
  const full={schemaVersion:2,projectId:'project',points:[{nodeId:'node',pointId:'point',availability:'current',configRevision:'revision',coverage,state:{...state,schemaVersion:2,coverage,point:{...point,quality:{...point.quality,validity:'bad'}}}}]};
  const refs=[{nodeId:'node',pointId:'point'}];assert.equal(validatePointSet(full,'project',refs,'revision',[metadata]),full);
  const missing=structuredClone(full);missing.points[0].state=null;missing.points[0].availability='unavailable';missing.points[0].coverage.pointAvailability='missingFirstValue';
  assert.equal(validatePointSet(missing,'project',refs,'revision',[metadata]),missing);
  const stale=structuredClone(full);stale.points[0].availability=stale.points[0].state.availability='stale';stale.points[0].coverage.pointAvailability=stale.points[0].state.coverage.pointAvailability='channelDisconnected';
  assert.equal(validatePointSet(stale,'project',refs,'revision',[metadata]),stale);
  for(const mutate of [v=>v.points[0].availability='current',v=>v.points[0].coverage.bindingId='forged',v=>v.schemaVersion=1]){const invalid=structuredClone(missing);mutate(invalid);assert.throws(()=>validatePointSet(invalid,'project',refs,'revision',[metadata]));}
});
