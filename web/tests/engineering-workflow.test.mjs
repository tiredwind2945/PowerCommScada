import test from 'node:test';
import assert from 'node:assert/strict';
import {createEngineeringWorkflow} from '../features/project/workflow.mjs';
import {subscribeAuthorityInvalidation} from '../shared/lifecycle/authority-events.mjs';
import {publicationDispatchRejected,pendingPublicationState,publicationEditingLocked} from '../features/project/publication-recovery.mjs';

const projectId = 'project-1';
const revisionId = 'draft-1';
const nodeId = 'node-1';
const publicationId = 'publish-known';
const activeRevisionId = 'published-1';
const revisionRowVersion = '9007199254740995';
const artifactRowVersion = '9007199254740997';
const projectRowVersion = '9007199254740993';
const timestamp = '2026-10-12T00:00:00Z';

test('publication scope changes request fresh shell authorization, while actual denial and stale responses do not',async()=>{
  const events=[];const unsubscribe=subscribeAuthorityInvalidation(options=>events.push(options));
  try{
    for(const code of ['SCOPE_CHANGED','SCOPE_RESULT_UNKNOWN','EQUIPMENT_SCOPE_CLOSED','EQUIPMENT_SCOPE_CURSOR_CHANGED','PUBLICATION_ACCESS_DENIED']){
      const h=harness([endpoint('GET','/api/v1/publication-tasks',json({code,message:'授权范围已变化，请重新读取'},403))]);
      await assert.rejects(h.workflow.query({publicationId,revisionId,nodeId}),{status:403,code});h.done();
    }
    assert.deepEqual(events,Array.from({length:4},()=>({publicationRecovery:true})));
    let current=true;
    const h=harness([endpoint('GET','/api/v1/publication-tasks',()=>{current=false;return json({code:'SCOPE_CHANGED'},403);})],{isCurrent:()=>current});
    await assert.rejects(h.workflow.query({publicationId,revisionId,nodeId}),{stale:true});h.done();assert.equal(events.length,4);
  }finally{unsubscribe();}
});
const envelope = fields => ({schemaVersion: '1', projectId, ...fields});
const json = (payload, status = 200) => new Response(JSON.stringify(payload), {status});
const draft = (fields = {}) => envelope({revisionId, basedOnRevisionId: activeRevisionId,
  revisionNumber: '9007199254740999', rowVersion: revisionRowVersion, status: 'draft', ...fields});
const draftItem = fields => ({...draft(fields), changeNote: '修改采集配置', updatedAtUtc: timestamp});
const channel = (index = 1, fields = {}) => ({channelId: `channel-${String(index).padStart(3, '0')}`,
  nodeId, role: 'acquisition', protocolId: 'iec104', enabled: false, rowVersion: '1',
  iec104Client: {schemaVersion: 1, configType: 'iec104Client', remoteAddress: '127.0.0.1', port: 2404,
    localAddress: '', commonAddress: 1, stationTimeZone: 'Asia/Shanghai', autoReconnect: true,
    reconnectIntervalMs: 5000, automaticGeneralInterrogation: true}, ...fields});
const channelPage = (channels, fields = {}) => envelope({revisionId, revisionRowVersion,
  channels, nextAfterChannelId: null, ...fields});
const artifact = (fields = {}) => envelope({revisionId, nodeId, revisionRowVersion,
  artifactRowVersion, artifactCurrent: true, ...fields});
const savedArtifact = fields => envelope({revisionId, nodeId, sourceRowVersion: revisionRowVersion,
  artifactRowVersion, ...fields});
const source = (fields = {}) => envelope({revisionId, nodeId, sourceRowVersion: revisionRowVersion,
  artifactRowVersion, expectedActualRevision: activeRevisionId, activationRequired: false, ...fields});
const task = (fields = {}) => envelope({publicationId, revisionId, nodeId,
  expectedActualRevision: activeRevisionId, status: 'pending_authorization', rowVersion: '1',
  createdAt: timestamp, updatedAt: timestamp, ...fields});
const accepted = () => envelope({publicationId, accepted: true});
const project = (fields = {}) => ({projectId, rowVersion: projectRowVersion,
  activeRevisionId, status: 'active', ...fields});
const prepareInput = (fields = {}) => ({revisionId, nodeId, channels: [channel()],
  revisionRowVersion, projectStatus: 'active', expectedActiveRevisionId: activeRevisionId, ...fields});
const draftPage = (drafts, fields = {}) => envelope({activeRevisionId, projectRowVersion,
  drafts, nextBeforeRevisionNumber: null, ...fields});
const endpoint = (method, path, reply, extra = {}) => ({method, path, reply, ...extra});

// HTTP fixtures use the existing transport fields; verification observes calls
// and effects rather than private state or the coordinator's implementation.
function harness(steps, options = {}) {
  const calls = [];
  const remaining = [...steps];
  const expected = [];
  const fetchImpl = async (url, request) => {
    const parsed = new URL(url, 'http://localhost');
    const call = {path: parsed.pathname, query: Object.fromEntries(parsed.searchParams),
      method: request.method, body: request.body ? JSON.parse(request.body) : undefined, request};
    calls.push(call);
    const step = remaining.shift();
    expected.push(step);
    if (!step) throw new Error('Unexpected extra request');
    if (step.error) throw step.error;
    return typeof step.reply === 'function' ? step.reply(call) : step.reply;
  };
  const workflow = createEngineeringWorkflow({readAttempts:1,projectId, csrfToken: 'csrf-current', fetchImpl,
    makeId: prefix => `${prefix}-known`, ...options});
  function done() {
    assert.equal(remaining.length, 0, 'all expected requests must occur');
    assert.equal(calls.length, steps.length, 'no extra request or automatic replay');
    for (let index = 0; index < calls.length; index++) {
      const call = calls[index], step = expected[index];
      assert.ok(step, `unexpected request ${call.method} ${call.path}`);
      assert.equal(call.method, step.method);
      assert.equal(call.path, step.path);
      if (step.query) assert.deepEqual(call.query, {projectId, ...step.query});
      if (step.body) assert.deepEqual(call.body, envelope(step.body));
      assert.equal(call.request.credentials, 'same-origin');
      assert.equal(call.request.cache, 'no-store');
      if (call.method === 'POST') {
        assert.equal(call.body.schemaVersion, '1');
        assert.equal(call.body.projectId, projectId);
        assert.equal(call.request.headers['X-CSRF-Token'], 'csrf-current');
        assert.equal(call.request.headers['Content-Type'], 'application/json');
        assert.equal(Object.hasOwn(call.body, 'approved'), false);
      }
    }
  }
  return {workflow, calls, done};
}
const readySteps = (fields = {}) => [
  endpoint('GET', '/api/v1/draft-artifacts', json(artifact(fields.artifact))),
  endpoint('GET', '/api/v1/publication-sources', json(source(fields.source))),
  endpoint('POST', fields.activation ? '/api/v1/activation-tasks' : '/api/v1/publication-tasks', json(task(fields.task)))
];
function deferred() {
  let resolve;
  const promise = new Promise(accept => {resolve = accept;});
  return {promise, resolve};
}

test('prepare generates with exact CAS strings and creates a review without dispatching', async () => {
  const h = harness([
    endpoint('GET', '/api/v1/draft-artifacts', json(artifact({artifactCurrent: false, artifactRowVersion: '9007199254740996'})),
      {query: {revisionId, nodeId}}),
    endpoint('POST', '/api/v1/draft-artifacts', json(savedArtifact()), {body: {revisionId, nodeId,
      expectedRevisionRowVersion: revisionRowVersion, expectedArtifactRowVersion: '9007199254740996'}}),
    endpoint('GET', '/api/v1/publication-sources', json(source()), {query: {revisionId, nodeId}}),
    endpoint('POST', '/api/v1/publication-tasks', json(task()), {body: {publicationId, revisionId, nodeId,
      sourceRowVersion: revisionRowVersion, artifactRowVersion, expectedActualRevision: activeRevisionId}})
  ]);
  const review = await h.workflow.prepare(prepareInput());
  assert.equal(review.task.status, 'pending_authorization');
  assert.equal(review.revisionRowVersion, revisionRowVersion);
  assert.equal(review.artifactRowVersion, artifactRowVersion);
  assert.equal(review.source.expectedActualRevision, activeRevisionId);
  assert.equal(h.calls.some(call => /dispatch|reconcile/.test(call.path)), false);
  h.done();
});

test('a current artifact skips generation; pending activation uses its separate task endpoint and null baseline', async () => {
  const h = harness(readySteps({activation: true,
    source: {activationRequired: true, expectedActualRevision: null}, task: {expectedActualRevision: null}}));
  const review = await h.workflow.prepare(prepareInput({projectStatus: 'pending_activation', expectedActiveRevisionId: null}));
  assert.equal(review.activationRequired, true);
  assert.equal(h.calls.filter(call => call.path === '/api/v1/draft-artifacts').length, 1);
  assert.deepEqual(h.calls[2].body, envelope({publicationId, revisionId, nodeId,
    sourceRowVersion: revisionRowVersion, artifactRowVersion, expectedActualRevision: null}));
  h.done();
});

test('an explicit advanced model replaces the current artifact with the same CAS boundary', async () => {
  const runtimeModelBase64 = Buffer.from('{"schemaVersion":6,"projectId":"project-1"}').toString('base64');
  const h = harness([
    endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
    endpoint('POST', '/api/v1/draft-artifacts', json(savedArtifact()), {body: {revisionId, nodeId,
      expectedRevisionRowVersion: revisionRowVersion, expectedArtifactRowVersion: artifactRowVersion, runtimeModelBase64}}),
    endpoint('GET', '/api/v1/publication-sources', json(source())),
    endpoint('POST', '/api/v1/publication-tasks', json(task()))
  ]);
  await h.workflow.prepare(prepareInput({channels: [channel(1, {protocolId: 'iec61850', iec104Client: null})], runtimeModelBase64}));
  h.done();
});

test('403 and 409 stop each prepare phase without creating later tasks or dispatching', async t => {
  const stages = [
    ['GET', '/api/v1/draft-artifacts'], ['POST', '/api/v1/draft-artifacts'],
    ['GET', '/api/v1/publication-sources'], ['POST', '/api/v1/publication-tasks']
  ];
  for (const status of [403, 409]) for (const phase of stages.keys()) await t.test(`${status} at ${stages[phase].join(' ')}`, async () => {
    const replies = [json(artifact({artifactCurrent: false})), json(savedArtifact()), json(source()), json(task())];
    const steps = stages.slice(0, phase + 1).map(([method, path], index) => endpoint(method, path,
      index === phase ? json({schemaVersion: '1', code: 'DENIED_OR_CHANGED', message: '请重新核验'}, status) : replies[index]));
    const h = harness(steps);
    await assert.rejects(h.workflow.prepare(prepareInput()), {status});
    assert.equal(h.calls.some(call => /dispatch|reconcile/.test(call.path)), false);
    h.done();
  });
});

test('non-JSON 403 and 409 responses retain their status and do not trigger unknown-write lookup', async t => {
  for (const status of [403, 409]) await t.test(String(status), async () => {
    const h = harness([endpoint('POST', '/api/v1/draft-revisions', new Response('denied', {status}))]);
    await assert.rejects(h.workflow.createDraft(project()), {status});
    h.done();
  });
});

test('changed artifact or source versions and mismatched activation stop before task creation', async t => {
  await t.test('artifact changed', async () => {
    const h = harness([endpoint('GET', '/api/v1/draft-artifacts', json(artifact({revisionRowVersion: '9007199254740996'})))]);
    await assert.rejects(h.workflow.prepare(prepareInput()), {status: 409}); h.done();
  });
  for (const altered of [{sourceRowVersion: '9007199254740996'}, {artifactRowVersion: '9007199254740998'},
    {activationRequired: true}, {expectedActualRevision: null}, {nodeId: 'node-other'}, {projectId: 'project-other'}]) await t.test(JSON.stringify(altered), async () => {
    const h = harness([
      endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
      endpoint('GET', '/api/v1/publication-sources', json(source(altered)))
    ]);
    await assert.rejects(h.workflow.prepare(prepareInput()), {status: 502}); h.done();
  });
});

test('a changed active project baseline stops preparation before a task can be created', async () => {
  const h = harness([
    endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
    endpoint('GET', '/api/v1/publication-sources', json(source({expectedActualRevision: 'published-newer'})))
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()), {status: 409});
  assert.equal(h.calls.some(call => call.method === 'POST'), false);
  h.done();
});

test('preparation requires a captured null or valid project baseline before sending any request', async () => {
  const h = harness([]);
  for (const expectedActiveRevisionId of [undefined, '', 1, false, 'invalid baseline'])
    await assert.rejects(h.workflow.prepare(prepareInput({expectedActiveRevisionId})), {status: 502});
  h.done();
});

test('a response arriving after the project or session scope changes cannot advance preparation', async t => {
  const stages = [
    ['GET', '/api/v1/draft-artifacts'], ['POST', '/api/v1/draft-artifacts'],
    ['GET', '/api/v1/publication-sources'], ['POST', '/api/v1/publication-tasks']
  ];
  for (const phase of stages.keys()) await t.test(stages[phase].join(' '), async () => {
    let isCurrent = true;
    const gate = deferred(), started = deferred();
    const replies = [artifact({artifactCurrent: false}), savedArtifact(), source(), task()];
    const steps = stages.slice(0, phase + 1).map(([method, path], index) => endpoint(method, path,
      index === phase ? () => {started.resolve(); return gate.promise;} : json(replies[index])));
    const h = harness(steps, {isCurrent: () => isCurrent});
    const operation = h.workflow.prepare(prepareInput());
    const rejected = assert.rejects(operation, {stale: true});
    await started.promise; isCurrent = false; gate.resolve(json(replies[phase]));
    await rejected;
    assert.equal(h.calls.some(call => /dispatch|reconcile/.test(call.path)), false);
    h.done();
  });
});

test('scope is checked after asynchronous response parsing as well as after fetch', async () => {
  let isCurrent = true;
  const gate = deferred(), started = deferred();
  const h = harness([endpoint('GET', '/api/v1/draft-artifacts', {
    ok: true, status: 200, json() {started.resolve(); return gate.promise;}
  })], {isCurrent: () => isCurrent});
  const rejected = assert.rejects(h.workflow.prepare(prepareInput()), {stale: true});
  await started.promise; isCurrent = false; gate.resolve(artifact());
  await rejected; h.done();
});

test('draft creation preserves project CAS and resolves an unknown write only by its known ID', async t => {
  for (const unavailable of ['network', 502, 503]) await t.test(String(unavailable), async () => {
    const h = harness([
      endpoint('POST', '/api/v1/draft-revisions', unavailable === 'network' ? undefined : json({message: '待核验'}, unavailable),
        {body: {revisionId: 'draft-known', expectedActiveRevisionId: activeRevisionId,
          expectedProjectRowVersion: projectRowVersion, changeNote: '工程配置修改'},
        ...(unavailable === 'network' ? {error: new TypeError('connection lost after write')} : {})}),
      endpoint('GET', '/api/v1/draft-revisions', json(draft({revisionId: 'draft-known'})),
        {query: {revisionId: 'draft-known'}})
    ]);
    assert.equal((await h.workflow.createDraft(project())).revisionId, 'draft-known');
    assert.equal(h.calls.filter(call => call.method === 'POST').length, 1);
    h.done();
  });
});

test('an unresolved draft creation reports the exact ID and never resubmits or lists for a substitute', async () => {
  const h = harness([
    endpoint('POST', '/api/v1/draft-revisions', undefined, {error: new TypeError('unknown commit')}),
    endpoint('GET', '/api/v1/draft-revisions', json({message: '尚未找到'}, 404), {query: {revisionId: 'draft-known'}})
  ]);
  await assert.rejects(h.workflow.createDraft(project()), {status: 404, revisionId: 'draft-known'});
  h.done();
});

test('a created or recovered draft must retain the selected active baseline', async t => {
  for (const recovered of [false, true]) await t.test(recovered ? 'lookup' : 'POST', async () => {
    const wrong = draft({revisionId: 'draft-known', basedOnRevisionId: 'old-published'});
    const h = harness(recovered ? [
      endpoint('POST', '/api/v1/draft-revisions', undefined, {error: new TypeError('unknown')}),
      endpoint('GET', '/api/v1/draft-revisions', json(wrong))
    ] : [endpoint('POST', '/api/v1/draft-revisions', json(wrong))]);
    await assert.rejects(h.workflow.createDraft(project()), {status: 502}); h.done();
  });
});

test('unknown task creation performs one exact task lookup without automatic dispatch or POST replay', async t => {
  for (const activation of [false, true]) for (const unavailable of ['network', 503]) await t.test(`${activation ? 'activation' : 'publication'} ${unavailable}`, async () => {
    const baseline = activation ? null : activeRevisionId;
    const h = harness([
      endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
      endpoint('GET', '/api/v1/publication-sources', json(source({activationRequired: activation, expectedActualRevision: baseline}))),
      endpoint('POST', activation ? '/api/v1/activation-tasks' : '/api/v1/publication-tasks',
        unavailable === 'network' ? undefined : json({message: '待核验'}, unavailable),
        unavailable === 'network' ? {error: new TypeError('lost commit reply')} : {}),
      endpoint('GET', '/api/v1/publication-tasks', json(task({expectedActualRevision: baseline})),
        {query: {publicationId}})
    ]);
    const review = await h.workflow.prepare(prepareInput({projectStatus: activation ? 'pending_activation' : 'active', expectedActiveRevisionId: baseline}));
    assert.equal(review.task.publicationId, publicationId);
    assert.equal(h.calls.filter(call => call.method === 'POST').length, 1);
    h.done();
  });
});

test('unresolved task creation returns the known task identity and never creates an alternative task', async () => {
  const h = harness([
    ...readySteps().slice(0, 2),
    endpoint('POST', '/api/v1/publication-tasks', undefined, {error: new TypeError('unknown task commit')}),
    endpoint('GET', '/api/v1/publication-tasks', json({message: '未找到任务'}, 404))
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()), error => {
    assert.equal(error.status, 404);
    assert.deepEqual(error.task, {projectId, publicationId, revisionId, nodeId});
    return true;
  });
  h.done();
});

test('an actual_unknown result during task lookup cannot become a dispatchable review', async () => {
  const h = harness([
    ...readySteps().slice(0, 2),
    endpoint('POST', '/api/v1/publication-tasks', undefined, {error: new TypeError('unknown result')}),
    endpoint('GET', '/api/v1/publication-tasks', json(task({status: 'actual_unknown'})))
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()), {status: 502}); h.done();
});

test('dispatch accepts only the exact review issued by this workflow and consumes it once', async () => {
  const h = harness([...readySteps(), endpoint('POST', '/api/v1/publication-tasks/dispatch', json(accepted()),
    {body: {publicationId, nodeId}})]);
  const review = await h.workflow.prepare(prepareInput());
  await assert.rejects(h.workflow.dispatch({...review}), {status: 409});
  await assert.rejects(h.workflow.dispatch(review.task), {status: 409});
  const foreign = harness([]);
  await assert.rejects(foreign.workflow.dispatch(review), {status: 409}); foreign.done();
  assert.equal((await h.workflow.dispatch(review)).publicationId, publicationId);
  await assert.rejects(h.workflow.dispatch(review), {status: 409});
  h.done();
});

test('concurrent confirmation and network uncertainty still allow only one dispatch request', async t => {
  await t.test('concurrent clicks', async () => {
    const h = harness([...readySteps(), endpoint('POST', '/api/v1/publication-tasks/dispatch', json(accepted()))]);
    const review = await h.workflow.prepare(prepareInput());
    const outcomes = await Promise.allSettled([h.workflow.dispatch(review), h.workflow.dispatch(review)]);
    assert.deepEqual(outcomes.map(value => value.status), ['fulfilled', 'rejected']);
    assert.equal(outcomes[1].reason.status, 409); h.done();
  });
  await t.test('unknown dispatch reply', async () => {
    const h = harness([...readySteps(), endpoint('POST', '/api/v1/publication-tasks/dispatch', undefined,
      {error: new TypeError('dispatch acknowledgement lost')})]);
    const review = await h.workflow.prepare(prepareInput());
    await assert.rejects(h.workflow.dispatch(review), {status: 0});
    await assert.rejects(h.workflow.dispatch(review), {status: 409}); h.done();
  });
});

test('a changed scope invalidates an already prepared review before any dispatch', async () => {
  let isCurrent = true;
  const h = harness(readySteps(), {isCurrent: () => isCurrent});
  const review = await h.workflow.prepare(prepareInput());
  isCurrent = false;
  await assert.rejects(h.workflow.dispatch(review), {stale: true}); h.done();
});

test('actual_unknown uses explicit reconcile only; other task states cannot reconcile', async () => {
  const h = harness([
    endpoint('GET', '/api/v1/publication-tasks', json(task({status: 'actual_unknown'})), {query: {publicationId}}),
    endpoint('POST', '/api/v1/publication-tasks/reconcile', json(accepted()), {body: {publicationId, nodeId}})
  ]);
  const unknown = await h.workflow.query(task());
  assert.equal(h.calls.length, 1, 'query does not automatically reconcile');
  await assert.rejects(h.workflow.dispatch(unknown), {status: 409});
  for (const status of ['pending_authorization', 'preparing', 'prepared', 'activating',
    'node_applied_pending_commit', 'completed', 'rejected', 'failed', 'expired']) {
    await assert.rejects(h.workflow.reconcile(task({status})), {status: 409});
  }
  await h.workflow.reconcile(unknown); h.done();
});

test('unsettled publication returns a structured original ID for authorized read-only lookup', async () => {
  const original = 'publish-original';
  const h = harness([
    endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
    endpoint('GET', '/api/v1/publication-sources', json(source())),
    endpoint('POST', '/api/v1/publication-tasks', json({code:'PUBLICATION_UNSETTLED_TASK', relatedPublicationId:original},409)),
    endpoint('GET', '/api/v1/publication-tasks', json(task({publicationId:original, revisionId:'older-draft', status:'actual_unknown'})), {query:{publicationId:original}})
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()), error => error.status===409 && error.code==='PUBLICATION_UNSETTLED_TASK' && error.relatedPublicationId===original);
  const previous = await h.workflow.queryById(original);
  assert.equal(previous.status,'actual_unknown');
  assert.equal(previous.revisionId,'older-draft');
  assert.equal(h.calls.some(call => /dispatch|reconcile/.test(call.path)),false);
  h.done();
});

test('unsettled node artifact returns its structured original task without creating a publication', async () => {
  const original='publish-artifact-original';
  const h=harness([
    endpoint('GET','/api/v1/draft-artifacts',json(artifact({artifactCurrent:false}))),
    endpoint('POST','/api/v1/draft-artifacts',json({code:'NODE_ARTIFACT_PUBLICATION_UNSETTLED',relatedPublicationId:original},409)),
    endpoint('GET','/api/v1/publication-tasks',json(task({publicationId:original,status:'actual_unknown'})),{query:{publicationId:original}})
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()),error=>error.status===409 && error.code==='NODE_ARTIFACT_PUBLICATION_UNSETTLED' && error.relatedPublicationId===original);
  assert.equal((await h.workflow.queryById(original)).status,'actual_unknown');
  assert.equal(h.calls.some(call=>/dispatch|reconcile/.test(call.path)),false);
  assert.equal(h.calls.filter(call=>call.path==='/api/v1/publication-tasks'&&call.method==='POST').length,0);h.done();
});

test('read-only original task lookup rejects mismatched scope and identities', async t => {
  for (const fields of [{projectId:'other'}, {publicationId:'wrong'}, {revisionId:'../bad'}, {nodeId:''}, {status:'not-a-status'}]) {
    await t.test(JSON.stringify(fields), async () => {
      const h=harness([endpoint('GET','/api/v1/publication-tasks',json(task(fields)))]);
      await assert.rejects(h.workflow.queryById(publicationId), {status:502}); h.done();
    });
  }
});

test('original-task reads distinguish temporary failures from denied or invalid evidence', async t => {
  for(const status of [408,429,500,502,503,504]) await t.test(String(status),async()=>{
    const h=harness([endpoint('GET','/api/v1/publication-tasks',json({code:'TEMPORARY'},status))]);
    await assert.rejects(h.workflow.query(task()),error=>error.status===status&&error.retryable===true);h.done();
  });
  for(const status of [400,401,403,404,409]) await t.test(String(status),async()=>{
    const h=harness([endpoint('GET','/api/v1/publication-tasks',json({code:'DENIED_OR_CHANGED'},status))]);
    await assert.rejects(h.workflow.query(task()),error=>error.status===status&&error.retryable===false);h.done();
  });
  for(const payload of [task({projectId:'other'}),task({revisionId:'different'}),task({nodeId:'other'})]) {
    const h=harness([endpoint('GET','/api/v1/publication-tasks',json(payload))]);
    await assert.rejects(h.workflow.query(task()),error=>error.status===502&&error.retryable!==true);h.done();
  }
  const aborted=harness([endpoint('GET','/api/v1/publication-tasks',undefined,{error:Object.assign(Error('timeout'),{name:'AbortError'})})]);
  await assert.rejects(aborted.workflow.query(task()),error=>error.status===0&&error.retryable===true);aborted.done();
  const interrupted=harness([endpoint('GET','/api/v1/publication-tasks',{ok:true,status:200,json:async()=>{throw Object.assign(Error('timeout'),{name:'AbortError'});}})]);
  await assert.rejects(interrupted.workflow.query(task()),error=>error.status===502&&error.retryable===true);interrupted.done();
});

test('targets follow exact cursors with one revision baseline and retain disabled channels', async () => {
  const first = [channel(1), channel(2, {nodeId: 'node-2'})];
  const second = [channel(3), channel(4, {nodeId: 'unassigned'})];
  const h = harness([
    endpoint('GET', '/api/v1/draft-channels/list', json(channelPage(first, {nextAfterChannelId: 'channel-002'})),
      {query: {revisionId, limit: '50'}}),
    endpoint('GET', '/api/v1/draft-channels/list', json(channelPage(second)),
      {query: {revisionId, limit: '50', afterChannelId: 'channel-002'}})
  ]);
  const result = await h.workflow.targets(revisionId);
  assert.deepEqual(result.nodes, ['node-1', 'node-2']);
  assert.equal(result.channels.length, 4);
  assert.equal(result.channels[0].enabled, false);
  assert.equal(result.revisionRowVersion, revisionRowVersion); h.done();
});

test('targets reject version changes and malformed or non-advancing pages', async t => {
  await t.test('version changes between pages', async () => {
    const h = harness([
      endpoint('GET', '/api/v1/draft-channels/list', json(channelPage([channel()], {nextAfterChannelId: 'channel-001'}))),
      endpoint('GET', '/api/v1/draft-channels/list', json(channelPage([channel(2)], {revisionRowVersion: '9007199254740996'})))
    ]);
    await assert.rejects(h.workflow.targets(revisionId), {status: 409}); h.done();
  });
  for (const bad of [channelPage([], {nextAfterChannelId: 'channel-001'}),
    channelPage([channel()], {nextAfterChannelId: 'channel-002'}),
    channelPage([channel(2), channel(1)]), channelPage([channel(), channel()]),
    channelPage([channel()], {revisionRowVersion: 1}), channelPage([channel()], {projectId: 'other'})]) await t.test(JSON.stringify(bad), async () => {
    const h = harness([endpoint('GET', '/api/v1/draft-channels/list', json(bad))]);
    await assert.rejects(h.workflow.targets(revisionId), {status: 502}); h.done();
  });
  await t.test('second page moves before its requested cursor', async () => {
    const h = harness([
      endpoint('GET', '/api/v1/draft-channels/list', json(channelPage([channel(2)], {nextAfterChannelId: 'channel-002'}))),
      endpoint('GET', '/api/v1/draft-channels/list', json(channelPage([channel(1)])))
    ]);
    await assert.rejects(h.workflow.targets(revisionId), {status: 502}); h.done();
  });
});

test('targets bound complete paging at 256 channels and reject a larger scope', async t => {
  for (const count of [256, 257]) await t.test(String(count), async () => {
    const values = Array.from({length: count}, (_, index) => channel(index + 1));
    const steps = [];
    for (let offset = 0; offset < values.length; offset += 50) {
      const part = values.slice(offset, offset + 50);
      steps.push(endpoint('GET', '/api/v1/draft-channels/list', json(channelPage(part,
        {nextAfterChannelId: offset + 50 < values.length ? part.at(-1).channelId : null}))));
    }
    const h = harness(steps);
    if (count === 256) assert.equal((await h.workflow.targets(revisionId)).channels.length, 256);
    else await assert.rejects(h.workflow.targets(revisionId), {status: 422});
    h.done();
  });
});

test('draft lists return multiple saved choices with exact descending bigint cursors and active baseline', async () => {
  const first = [draftItem({revisionId: 'draft-new', revisionNumber: '9007199254740999'}),
    draftItem({revisionId: 'draft-older', revisionNumber: '9007199254740998'})];
  const next = [draftItem({revisionId: 'draft-oldest', revisionNumber: '9007199254740997'})];
  const h = harness([
    endpoint('GET', '/api/v1/draft-revisions/list', json(draftPage(first, {nextBeforeRevisionNumber: '9007199254740998'})),
      {query: {limit: '50'}}),
    endpoint('GET', '/api/v1/draft-revisions/list', json(draftPage(next)),
      {query: {limit: '50', beforeRevisionNumber: '9007199254740998'}})
  ]);
  const result = await h.workflow.listDrafts();
  assert.deepEqual(result.drafts.map(value => value.revisionId), ['draft-new', 'draft-older']);
  assert.equal(result.activeRevisionId, activeRevisionId);
  assert.equal(result.projectRowVersion, projectRowVersion);
  assert.equal((await h.workflow.listDrafts(result.nextBeforeRevisionNumber)).drafts[0].revisionNumber, '9007199254740997');
  h.done();
});

test('draft list rejects false baselines, invalid status or identity, cursors and malformed versions', async t => {
  const valid = draftItem({revisionNumber: '9007199254740999'});
  const invalidPages = [
    draftPage([{...valid, basedOnRevisionId: 'older-baseline'}]),
    draftPage([{...valid, basedOnRevisionId: null}]),
    draftPage([{...valid, status: 'published'}]),
    draftPage([{...valid, projectId: 'other'}]),
    draftPage([{...valid, schemaVersion: '2'}]),
    draftPage([{...valid, rowVersion: 1}]),
    draftPage([{...valid, revisionNumber: '18446744073709551616'}]),
    draftPage([{...valid, updatedAtUtc: '2026-10-12T08:00:00+08:00'}]),
    draftPage([{...valid, updatedAtUtc: 'invalidZ'}]),
    draftPage([valid, {...valid, revisionId: 'different'}]),
    draftPage([valid, valid]),
    draftPage([valid], {nextBeforeRevisionNumber: '9007199254740998'}),
    draftPage([], {nextBeforeRevisionNumber: '9007199254740999'}),
    draftPage([valid], {activeRevisionId: 3}),
    draftPage([valid], {projectRowVersion: '0'}),
    draftPage([valid], {schemaVersion: '2'}),
    draftPage([valid], {projectId: 'other'})
  ];
  for (const bad of invalidPages) await t.test(JSON.stringify(bad), async () => {
    const h = harness([endpoint('GET', '/api/v1/draft-revisions/list', json(bad))]);
    await assert.rejects(h.workflow.listDrafts(), {status: 502}); h.done();
  });
  await t.test('server returns the requested or a newer revision number', async () => {
    const h = harness([endpoint('GET', '/api/v1/draft-revisions/list', json(draftPage([valid])))]);
    await assert.rejects(h.workflow.listDrafts('9007199254740999'), {status: 502}); h.done();
  });
  await t.test('invalid client cursor never sends a request', async () => {
    const h = harness([]);
    for (const cursor of [1, '0', '-1', '18446744073709551616'])
      await assert.rejects(h.workflow.listDrafts(cursor), {status: 502});
    h.done();
  });
});

test('an empty draft list is a truthful read and never creates a draft', async () => {
  const h = harness([endpoint('GET', '/api/v1/draft-revisions/list', json(draftPage([], {activeRevisionId: null})))]);
  const result = await h.workflow.listDrafts();
  assert.deepEqual(result.drafts, []); assert.equal(result.activeRevisionId, null); h.done();
});

test('fresh sessions discover the original task with a read-only project query', async () => {
  const {workflow,done}=harness([endpoint('GET','/api/v1/publication-tasks',json(task({status:'actual_unknown'})),{query:{}})]);
  assert.equal((await workflow.currentTask()).publicationId,publicationId);done();
});
test('only an explicit no-task response is an empty publication history', async () => {
  const missing=harness([endpoint('GET','/api/v1/publication-tasks',json({code:'PUBLICATION_TASK_NOT_FOUND'},404))]);
  assert.equal(await missing.workflow.currentTask(),null);missing.done();
  for(const status of [403,404,503]) {
    const h=harness([endpoint('GET','/api/v1/publication-tasks',json({code:'UNAVAILABLE'},status))]);
    await assert.rejects(h.workflow.currentTask());h.done();
  }
});
test('a replacement empty project retires an old browser publication hint using only authorized reads', async () => {
  const absent = () => endpoint('GET','/api/v1/publication-tasks',json({code:'PUBLICATION_TASK_NOT_FOUND'},404));
  const empty = () => endpoint('GET','/api/v1/draft-revisions/list',json(draftPage([], {activeRevisionId:null,projectRowVersion:'1'})));
  for (const dispatchAttempted of [false,true]) {
    const h=harness([absent(),empty(),absent()]);
    assert.equal(await h.workflow.restoreTask({publicationId:'retired-task',dispatchAttempted}),null);h.done();
  }
  const concurrent=harness([absent(),empty(),endpoint('GET','/api/v1/publication-tasks',json(task({status:'actual_unknown'})))]);
  assert.equal((await concurrent.workflow.restoreTask({publicationId:'retired-task'})).status,'actual_unknown');concurrent.done();
  const existing=harness([endpoint('GET','/api/v1/publication-tasks',json(task({status:'actual_unknown'})))]);
  assert.equal((await existing.workflow.restoreTask({publicationId})).publicationId,publicationId);existing.done();
});
test('missing task and incomplete evidence of a replaced project never retire a cached task', async () => {
  const absent = () => endpoint('GET','/api/v1/publication-tasks',json({code:'PUBLICATION_TASK_NOT_FOUND'},404));
  for(const payload of [draftPage([draftItem({basedOnRevisionId:null})],{activeRevisionId:null,projectRowVersion:'1'}),
    draftPage([],{projectRowVersion:'1'}), draftPage([],{activeRevisionId:null,projectRowVersion:'2'}),
    draftPage([],{activeRevisionId:null,projectRowVersion:'1',nextBeforeRevisionNumber:'1'})]) {
    const h=harness([absent(),endpoint('GET','/api/v1/draft-revisions/list',json(payload))]);
    await assert.rejects(h.workflow.restoreTask({publicationId,dispatchAttempted:true}));h.done();
  }
  for(const status of [401,403,404,503]) {
    const h=harness([absent(),endpoint('GET','/api/v1/draft-revisions/list',json({code:'UNAVAILABLE'},status))]);
    await assert.rejects(h.workflow.restoreTask({publicationId,dispatchAttempted:true}));h.done();
    const second=harness([absent(),endpoint('GET','/api/v1/draft-revisions/list',json(draftPage([],{activeRevisionId:null,projectRowVersion:'1'}))),
      endpoint('GET','/api/v1/publication-tasks',json({code:'UNAVAILABLE'},status))]);
    await assert.rejects(second.workflow.restoreTask({publicationId,dispatchAttempted:true}));second.done();
  }
});
test('after the first draft on a replacement project, retire an old hint only after both exact reads and a stable project read', async () => {
  const cached={publicationId,revisionId,nodeId,dispatchAttempted:true};
  const firstDraft=draftItem({revisionId:'new-first-draft',basedOnRevisionId:null,revisionNumber:'1'});
  const page=(fields={})=>endpoint('GET','/api/v1/draft-revisions/list',json(draftPage([firstDraft],{
    activeRevisionId:null,projectRowVersion:'2',...fields
  })));
  const taskAbsent=(query={})=>endpoint('GET','/api/v1/publication-tasks',json({code:'PUBLICATION_TASK_NOT_FOUND'},404),{query});
  const draftAbsent=()=>endpoint('GET','/api/v1/draft-revisions',json({code:'DRAFT_REVISION_NOT_FOUND'},404),{query:{revisionId}});
  const candidate=()=>[taskAbsent(),page(),taskAbsent({publicationId}),draftAbsent(),page()];
  const h=harness([...candidate(),taskAbsent()]);
  assert.equal(await h.workflow.restoreTask(cached),null);
  h.done();
  const concurrent=harness([...candidate(),endpoint('GET','/api/v1/publication-tasks',json(task({
    publicationId:'new-task',revisionId:'new-first-draft',status:'actual_unknown'
  })),{query:{}})]);
  assert.equal((await concurrent.workflow.restoreTask(cached)).publicationId,'new-task');
  concurrent.done();
  const exact=harness([taskAbsent(),page(),endpoint('GET','/api/v1/publication-tasks',json(task({
    status:'actual_unknown'
  })),{query:{publicationId}})]);
  assert.equal((await exact.workflow.restoreTask(cached)).publicationId,publicationId);
  exact.done();
  for(const evidence of [
    [endpoint('GET','/api/v1/draft-revisions',json(draft({basedOnRevisionId:null})),{query:{revisionId}})],
    [endpoint('GET','/api/v1/draft-revisions',json({code:'NOT_FOUND'},404),{query:{revisionId}})],
    [endpoint('GET','/api/v1/draft-revisions',json({code:'DRAFT_ACCESS_DENIED'},403),{query:{revisionId}})],
    [draftAbsent(),page({projectRowVersion:'3'})],
    [draftAbsent(),endpoint('GET','/api/v1/draft-revisions/list',json(draftPage([],{activeRevisionId:'active-new'})))],
  ]) {
    const locked=harness([taskAbsent(),page(),taskAbsent({publicationId}),...evidence]);
    await assert.rejects(locked.workflow.restoreTask(cached));
    locked.done();
  }
});
const originalTask=fields=>task({sourceRowVersion:revisionRowVersion,artifactRowVersion,...fields});
const originalSteps=()=>[
  endpoint('GET','/api/v1/publication-tasks',json(originalTask())),
  endpoint('GET','/api/v1/draft-channels/list',json(channelPage([channel()]))),
  endpoint('GET','/api/v1/draft-artifacts',json(artifact())),
  endpoint('GET','/api/v1/publication-sources',json(source())),
  endpoint('GET','/api/v1/publication-tasks',json(originalTask())),
];
test('original pending task is re-reviewed read-only and dispatched once only after explicit confirmation', async () => {
  const h=harness([...originalSteps(),endpoint('POST','/api/v1/publication-tasks/dispatch',json(accepted()),{body:{publicationId,nodeId}})]);
  const review=await h.workflow.reviewExisting(publicationId,{projectStatus:'active',expectedActiveRevisionId:activeRevisionId});
  assert.equal(review.task.publicationId,publicationId);assert.ok(h.calls.every(call=>call.method==='GET'));
  await h.workflow.dispatch(review);await assert.rejects(h.workflow.dispatch(review));h.done();
});
test('stale original artifact blocks re-review without generating or dispatching a replacement', async () => {
  const steps=originalSteps().slice(0,3);steps[2]=endpoint('GET','/api/v1/draft-artifacts',json(artifact({artifactCurrent:false})));
  const h=harness(steps);await assert.rejects(h.workflow.reviewExisting(publicationId,{projectStatus:'active',expectedActiveRevisionId:activeRevisionId}),error=>error.stalePending===true);h.done();
});
test('original task changed during re-review cannot be confirmed', async () => {
  const steps=originalSteps();steps[4]=endpoint('GET','/api/v1/publication-tasks',json(originalTask({status:'preparing',rowVersion:'2'})));
  const h=harness(steps);await assert.rejects(h.workflow.reviewExisting(publicationId,{projectStatus:'active',expectedActiveRevisionId:activeRevisionId}));h.done();
});

test('offline dispatch rejection plus fresh pending task restores editing without replaying dispatch', async()=>{
  const h=harness([...readySteps(),endpoint('POST','/api/v1/publication-tasks/dispatch',json({code:'PUBLICATION_NODE_OFFLINE',message:'目标节点当前不在线'},409)),endpoint('GET','/api/v1/publication-tasks',json(task()))]);
  const review=await h.workflow.prepare(prepareInput());let rejected;
  try{await h.workflow.dispatch(review);assert.fail('offline dispatch must reject');}catch(error){rejected=error;}
  assert.equal(publicationDispatchRejected(rejected),true);
  const fresh=await h.workflow.query(review.task);assert.equal(fresh.status,'pending_authorization');
  const cache=JSON.parse(JSON.stringify({dispatchAttempted:true,dispatchRejection:{status:rejected.status,code:rejected.code},dispatchFailure:rejected.message}));
  const recovered=pendingPublicationState(cache);
  assert.equal(recovered.phase,'pending');assert.equal(recovered.dispatchAttempted,false);
  assert.equal(publicationEditingLocked(recovered),false);assert.match(recovered.message,/执行节点离线.*未受理.*重新检查节点状态/);
  assert.match(pendingPublicationState({...cache,...recovered}).message,/执行节点离线.*重新检查节点状态/);
  await assert.rejects(h.workflow.dispatch(review),{status:409});h.done();
});

test('recovering node rejects dispatch without consuming the original pending task', async()=>{
  const h=harness([...readySteps(),endpoint('POST','/api/v1/publication-tasks/dispatch',json({code:'PUBLICATION_NODE_RECOVERING',message:'节点正在恢复'},409)),endpoint('GET','/api/v1/publication-tasks',json(task()))]);
  const review=await h.workflow.prepare(prepareInput());let rejected;
  try{await h.workflow.dispatch(review);assert.fail('recovering dispatch must reject');}catch(error){rejected=error;}
  assert.equal(publicationDispatchRejected(rejected),true);
  const fresh=await h.workflow.query(review.task);assert.equal(fresh.status,'pending_authorization');
  const cached=JSON.parse(JSON.stringify({dispatchAttempted:true,dispatchRejection:{status:rejected.status,code:rejected.code}}));
  const recovered=pendingPublicationState(cached);
  assert.equal(recovered.phase,'pending');assert.equal(recovered.dispatchAttempted,false);
  assert.match(recovered.message,/未下发.*采集通道连接及点位首值/);
  await assert.rejects(h.workflow.dispatch(review),{status:409});h.done();
});


test('offline target stops before confirmation and creating another publication', async () => {
  const h = harness([
    endpoint('GET', '/api/v1/draft-artifacts', json(artifact())),
    endpoint('GET', '/api/v1/publication-sources', json(source({nodeOnline:false}))),
    ...readySteps({source:{nodeOnline:true}}),
  ]);
  await assert.rejects(h.workflow.prepare(prepareInput()), {code:'PUBLICATION_NODE_OFFLINE'});
  assert.equal(h.calls.some(call=>call.method==='POST'), false);
  const review = await h.workflow.prepare(prepareInput());
  assert.equal(review.task.publicationId, publicationId);
  assert.equal(h.calls.some(call=>call.path.endsWith('/dispatch')), false);
  h.done();
});

test('offline original task recheck is read-only and resumes the same task once online', async () => {
  const steps = originalSteps().slice(0, -1);
  steps[3] = endpoint('GET', '/api/v1/publication-sources', json(source({nodeOnline:false})));
  const h = harness([...steps, ...originalSteps()]);
  const input = {projectStatus:'active', expectedActiveRevisionId:activeRevisionId};
  await assert.rejects(h.workflow.reviewExisting(publicationId, input), {code:'PUBLICATION_NODE_OFFLINE'});
  const review = await h.workflow.reviewExisting(publicationId, input);
  assert.equal(review.task.publicationId, publicationId);
  assert.ok(h.calls.every(call=>call.method==='GET'));
  h.done();
});

test('cancel pending task preserves configuration and posts once',async()=>{
 const h=harness([endpoint('POST','/api/v1/publication-tasks/cancel',json(task({status:'expired',rowVersion:'2'})))]);
 assert.equal((await h.workflow.cancel(task())).status,'expired');h.done();
 assert.equal(h.calls[0].body.publicationId,publicationId);
 assert.equal(h.calls[0].request.headers['X-CSRF-Token'],'csrf-current');
});
test('lost cancellation receipt queries original task without replaying cancellation',async()=>{
 const h=harness([endpoint('POST','/api/v1/publication-tasks/cancel',null,{error:Error('lost')}),endpoint('GET','/api/v1/publication-tasks',json(task({status:'expired'})))]);
 assert.equal((await h.workflow.cancel(task())).status,'expired');h.done();
});
test('active tasks cannot be cancelled and unknown cancellation stays unresolved',async()=>{
 const h=harness([]);await assert.rejects(h.workflow.cancel(task({status:'activating'})));h.done();
 const pending=harness([endpoint('POST','/api/v1/publication-tasks/cancel',null,{error:Error('lost')}),endpoint('GET','/api/v1/publication-tasks',json(task()))]);
 await assert.rejects(pending.workflow.cancel(task()),/取消结果待核验/);pending.done();
});
