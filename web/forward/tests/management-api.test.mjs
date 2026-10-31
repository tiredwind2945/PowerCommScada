import assert from "node:assert/strict";
import test from "node:test";
import { createManagementClient, createConfigurationReader, classifyManagementReadErrors, ManagementError } from "../src/api/management.js";

const json = (payload, status = 200) => new Response(JSON.stringify(payload), { status, headers: { "Content-Type": "application/json" } });

test("reads only authenticated versioned API envelopes", async () => {
  const calls = [];
  const client = createManagementClient("test-session-token", async (path, options) => {
    calls.push({ path, options });
    return json({ data: { version: "0.1.0", apiVersion: "1", activeRevision: null } });
  });
  assert.deepEqual(await client.system(), { version: "0.1.0", apiVersion: "1", activeRevision: null });
  assert.equal(calls[0].path, "/api/v1/system");
  assert.equal(calls[0].options.headers.Authorization, "Bearer test-session-token");
  assert.equal(calls[0].options.cache, "no-store");
  assert.ok(calls[0].options.signal instanceof AbortSignal);
});

test("retains server metrics precision, sample window and unavailable rates", async () => {
  const samples = [{ serviceInstanceId: "process-a", runtimeEpoch: "7", activeRevision: "2", status: "measured",
    sampledAt: "2026-10-02T10:00:00.000Z", elapsedWindowMs: 10312,
    counters: { receivedPoints: "9223372036854775806" }, rates: { receivedPointsPerSecond: 0.125 },
    queue: { queued: "1", inFlight: "2", capacity: "256", utilization: 3 / 256 } },
  { serviceInstanceId: "process-b", runtimeEpoch: "1", activeRevision: null, status: "no-runtime", rates: null }];
  const calls = [];
  const client = createManagementClient("metrics-token", async (path, options) => {
    calls.push({ path, authorization: options.headers.Authorization });
    return json({ data: samples[calls.length - 1] });
  });
  assert.deepEqual(await client.metrics(), samples[0]);
  assert.deepEqual(await client.metrics(), samples[1]);
  assert.deepEqual(calls, Array(2).fill({ path: "/api/v1/metrics", authorization: "Bearer metrics-token" }));
});

test("preserves revision preconditions for draft, apply and rollback", async () => {
  const calls = [];
  const client = createManagementClient("token", async (path, options) => {
    calls.push({ path, method: options.method, body: JSON.parse(options.body) });
    return json({ data: { state: "running" } }, 202);
  });
  const project = { schemaVersion: 6, id: "project-1" };
  await client.saveDraft("draft-2", project);
  await client.validate("draft-3");
  await client.apply("draft-3", null);
  await client.rollback("revision-4");
  assert.deepEqual(calls, [
    { path: "/api/v1/config/draft", method: "PUT", body: { expectedRevision: "draft-2", project } },
    { path: "/api/v1/config/validate", method: "POST", body: { revision: "draft-3" } },
    { path: "/api/v1/config/apply", method: "POST", body: { revision: "draft-3", expectedActiveRevision: null } },
    { path: "/api/v1/config/rollback", method: "POST", body: { expectedActiveRevision: "revision-4" } },
  ]);
});

test("keeps conflict code, resource and trace ID available to the UI", async () => {
  const client = createManagementClient("token", async () => json({ error: { code: "revision_conflict", message: "草稿已更新", resource: "config", traceId: "trace-123" } }, 409));
  await assert.rejects(client.saveDraft("old", {}), (error) => {
    assert.ok(error instanceof ManagementError);
    assert.equal(error.status, 409);
    assert.equal(error.code, "revision_conflict");
    assert.equal(error.resource, "config");
    assert.equal(error.traceId, "trace-123");
    return true;
  });
});

test("rejects static HTML and unwrapped JSON instead of treating them as service state", async () => {
  for (const response of [new Response("<html>prototype</html>"), json({ runtimeState: "running" })]) {
    const client = createManagementClient("token", async () => response);
    await assert.rejects(client.system(), { code: "invalid_response" });
  }
});

test("exposes authentication failures without a demo fallback", async () => {
  const client = createManagementClient("invalid", async () => json({ error: { code: "unauthorized", message: "令牌无效" } }, 401));
  await assert.rejects(client.system(), { status: 401, code: "unauthorized" });
});

test("uses bounded pagination, encoded IDs and an authenticated one-time event ticket", async () => {
  const calls = [];
  const client = createManagementClient("token", async (path, options) => {
    calls.push({ path, method: options.method, body: options.body });
    return json({ data: {} });
  });
  await client.channels(100, 100);
  await client.command("input/a b", "stop");
  await client.operation("operation/1");
  await client.eventsTicket();
  assert.deepEqual(calls, [
    { path: "/api/v1/channels?offset=100&limit=100", method: "GET", body: undefined },
    { path: "/api/v1/channels/input%2Fa%20b/commands", method: "POST", body: '{"command":"stop"}' },
    { path: "/api/v1/operations/operation%2F1", method: "GET", body: undefined },
    { path: "/api/v1/events-ticket", method: "POST", body: "{}" },
  ]);
});

test("turns a transport failure into a clear disconnected state", async () => {
  const client = createManagementClient("token", async () => { throw new TypeError("Failed to fetch"); });
  await assert.rejects(client.system(), { code: "connection_failed", status: 0 });
});

test("rejects an incompatible service API version before displaying runtime state", async () => {
  const client = createManagementClient("token", async () => json({ data: { apiVersion: "2", runtimeState: "running" } }));
  await assert.rejects(client.system(), { code: "incompatible_api_version" });
});

test("reads durable event diagnostics without acknowledging or deleting events", async () => {
  const calls = [];
  const snapshot = { ready: true, count: 12, bytes: 1024, maximumEvents: 10000, maximumBytes: 67108864, pendingWrites: 0, transportEnabled: false, transport: "not-integrated", collector: { attached: true, supportedBindings: 3, unsupportedBindings: 1 } };
  const client = createManagementClient("token", async (path, options) => {
    calls.push({ path, method: options.method, body: options.body });
    return json({ data: snapshot });
  });
  assert.deepEqual(await client.eventQueueStatus(), snapshot);
  assert.deepEqual(calls, [{ path: "/api/v1/event-queue/status", method: "GET", body: undefined }]);
});

test("storage maintenance and policy writes retain both revision guards while forward queue reads stay read-only", async () => {
  const calls = [];
  const forward = {count: '9223372036854775806', bytes: '9007199254740993', activeCount: '1', quarantinedCount: '9223372036854775805', lastCompletion: {evidence: 'localModelUpdated'}};
  const client = createManagementClient('storage-token', async (path, options) => {
    calls.push({path, method: options.method, body: options.body ? JSON.parse(options.body) : undefined});
    return json({data: path.endsWith('/forward-queue') ? forward : {policyRevision: '9'}});
  });
  const revisions = {expectedDraftRevision: '9223372036854775806', expectedPolicyRevision: '9007199254740993'};
  const policy = {revisionCount: 20, operationsDays: 30, operationsCount: 2000, auditDays: 90, auditCount: 10000, importHistoryDays: 90, importHistoryCount: 2000, logsDays: 7, logsCount: 2000};
  await client.storage();
  await client.saveStoragePolicy({...revisions, policy});
  await client.maintainStorage({...revisions, confirm: true});
  assert.deepEqual(await client.forwardQueueStatus(), forward);
  assert.deepEqual(calls, [
    {path: '/api/v1/storage', method: 'GET', body: undefined},
    {path: '/api/v1/storage/policy', method: 'PUT', body: {...revisions, policy}},
    {path: '/api/v1/storage/maintenance', method: 'POST', body: {...revisions, confirm: true}},
    {path: '/api/v1/forward-queue', method: 'GET', body: undefined},
  ]);
});


test("shared IEC104 boundaries reject invalid input before HTTP and preserve valid payloads", async () => {
  const calls = [];
  const client = createManagementClient("token", async (path, options) => {
    calls.push({path, body: JSON.parse(options.body)});
    return json({data: {preview: true}});
  });
  const body = {remotePort: 2404, listenPort: 65535, remoteCommonAddress: 1, localCommonAddress: 65534, pointsCsv: "id,name,type,inputIoa,outputIoa"};
  for (const patch of [{remotePort: 0}, {listenPort: 65536}, {remoteCommonAddress: 65535},
    {localCommonAddress: 1.5}, {remotePort: "2404"}]) {
    await assert.rejects(client.iec104Preview({...body, ...patch}), {code: "invalid_iec104_parameters"});
  }
  assert.equal(calls.length, 0);
  assert.deepEqual(await client.iec104Preview(body), {preview: true});
  assert.deepEqual(calls, [{path: "/api/v1/config/iec104-preview", body}]);
  const acquisition = {remotePort: 2404, remoteCommonAddress: 1, acquisitionOnly: true, pointsCsv: 'id,name,type,inputIoa'};
  assert.deepEqual(await client.iec104Preview(acquisition), {preview: true});
  assert.deepEqual(calls[1], {path: "/api/v1/config/iec104-preview", body: acquisition});
});

test("polling pages and unchanged revisions never download the complete project", async () => {
  const calls = [];
  let revision = "1";
  const client = createManagementClient("token", async (path) => {
    calls.push(path);
    return json({ data: { draftRevision: revision, activeRevision: "1", validatedRevision: revision,
      ...(path === "/api/v1/config" ? { project: { points: Array(2000).fill({ id: "point" }) } } : {}) } });
  });
  const reader = createConfigurationReader(client);
  for (const active of ["home", "points", "logs", "status", "acquisition", "forwarding"]) {
    const status = await client.configStatus();
    assert.equal(await reader.readDraft({ active, status }), null);
  }
  assert.equal(calls.includes("/api/v1/config"), false);
  const first = await reader.readDraft({ active: "settings", status: await client.configStatus() });
  assert.equal(first.project.points.length, 2000);
  for (let index = 0; index < 4; index += 1) {
    assert.equal(await reader.readDraft({ active: "settings", status: await client.configStatus(), editorRevision: "1" }), null);
  }
  revision = "2";
  const updatedStatus = await client.configStatus();
  // Both unsaved JSON and a separately open channel editor use the modified guard.
  assert.equal(await reader.readDraft({ active: "settings", status: updatedStatus, editorRevision: "1", modified: true }), null);
  assert.equal(calls.filter((path) => path === "/api/v1/config").length, 1);
  const reloaded = await reader.readDraft({ active: "settings", status: updatedStatus, modified: true, force: true });
  assert.equal(reloaded.draftRevision, "2");
  assert.equal(calls.filter((path) => path === "/api/v1/config").length, 2);
});

test("cached project bodies preserve newer configuration state and share pending reads", async () => {
  let count = 0, resolve;
  const reader = createConfigurationReader({ config: () => { count += 1; return new Promise((done) => { resolve = done; }); } });
  const project = { schemaVersion: 6, points: [] };
  reader.remember({ draftRevision: "2", activeRevision: "1", validatedRevision: "1", state: "applying", project });
  const status = { draftRevision: "2", activeRevision: "2", validatedRevision: "2", state: "idle" };
  assert.deepEqual(await reader.readDraft({ active: "settings", status, editorRevision: "1" }), { ...status, project });
  assert.equal(count, 0);
  const newer = { ...status, draftRevision: "3" };
  const first = reader.readDraft({ active: "settings", status: newer, editorRevision: "2" });
  const second = reader.readDraft({ active: "settings", status: newer, editorRevision: "2" });
  assert.equal(count, 1);
  resolve({ ...newer, project });
  assert.deepEqual(await first, await second);
});

test("point and log queries encode literals and omit empty filters", async () => {
  const calls = [];
  const client = createManagementClient("token", async (path) => { calls.push(path); return json({ data: {} }); });
  await client.points(50, 50, { q: "温度 + A&B", channelId: "input/a b", quality: "unobserved", sort: "name", order: "desc", unused: "" });
  await client.logs(0, 50, { q: "disconnect + retry", level: "error", resource: "output/a b", from: "2026-10-02T00:00:00.000Z", to: "2026-10-03T00:00:00.000Z", sort: "time", order: "asc", empty: undefined });
  const points = new URL(calls[0], "https://forwarder.example");
  assert.equal(points.pathname, "/api/v1/points");
  assert.deepEqual(Object.fromEntries(points.searchParams), { offset: "50", limit: "50", q: "温度 + A&B", channelId: "input/a b", quality: "unobserved", sort: "name", order: "desc" });
  const logs = new URL(calls[1], "https://forwarder.example");
  assert.equal(logs.pathname, "/api/v1/logs");
  assert.deepEqual(Object.fromEntries(logs.searchParams), { offset: "0", limit: "50", q: "disconnect + retry", level: "error", resource: "output/a b", from: "2026-10-02T00:00:00.000Z", to: "2026-10-03T00:00:00.000Z", sort: "time", order: "asc" });
});

test("rejected list queries remain correctable while authentication and transport failures disconnect", async () => {
  for (const resource of ["points", "logs"]) {
    for (const code of ["INVALID_QUERY", "INVALID_PAGINATION"]) {
      const client = createManagementClient("token", async () => json({ error: { code, message: "查询参数无效", resource, traceId: "query-trace" } }, 400));
      const [result] = await Promise.allSettled([client[resource](0, 50)]);
      assert.equal(result.status, "rejected");
      const errors = classifyManagementReadErrors([{ resource, error: result.reason }]);
      assert.equal(errors.connectionError, null);
      assert.equal(errors.queryError.code, code);
      assert.equal(errors.queryError.traceId, "query-trace");
    }
  }
  const unauthorized = new ManagementError("令牌无效", { code: "UNAUTHORIZED", status: 401 });
  const unavailable = new ManagementError("网络断开");
  const invalidQuery = new ManagementError("查询参数无效", { code: "INVALID_QUERY", status: 400 });
  for (const error of [unauthorized, unavailable]) {
    const errors = classifyManagementReadErrors([{ resource: "logs", error: invalidQuery }, { resource: "points", error }]);
    assert.equal(errors.connectionError, error);
    assert.equal(errors.queryError, invalidQuery);
  }
  assert.deepEqual(classifyManagementReadErrors([]), { connectionError: null, queryError: null });
});

test("explicit reload gets a new body and a late background response cannot replace it", async () => {
  const responses = [];
  const reader = createConfigurationReader({ config: () => new Promise((resolve) => { responses.push(resolve); }) });
  const earlier = { draftRevision: "1", activeRevision: null, project: { points: [{ id: "old" }] } };
  const latest = { draftRevision: "2", activeRevision: "2", project: { points: [{ id: "new" }] } };
  const background = reader.readDraft({ active: "settings", status: earlier });
  const reload = reader.readDraft({ active: "settings", status: latest, modified: true, force: true });
  assert.equal(responses.length, 2);
  responses[1](latest);
  assert.deepEqual(await reload, latest);
  responses[0](earlier);
  await background;
  assert.deepEqual(await reader.readDraft({ active: "settings", status: { draftRevision: "2", activeRevision: "3" } }),
    { draftRevision: "2", activeRevision: "3", project: latest.project });
  assert.equal(responses.length, 2);
});

test("event pages keep 64-bit cursors as exact decimal strings", async () => {
  const calls = [];
  const cursor = "9223372036854775806";
  const snapshot = { items: [], nextAfterId: cursor, hasMore: false };
  const client = createManagementClient("token", async (path, options) => { calls.push({ path, method: options.method, body: options.body }); return json({ data: snapshot }); });
  assert.deepEqual(await client.eventQueue(cursor, 50), snapshot);
  assert.deepEqual(calls, [{ path: `/api/v1/event-queue?after=${cursor}&limit=50`, method: "GET", body: undefined }]);
});

test("point imports use authenticated jobs, bounded pages and an explicit revision for commit", async () => {
  const calls = [];
  const client = createManagementClient("import-token", async (path, options) => {
    calls.push({ path, method: options.method, body: options.body && JSON.parse(options.body), token: options.headers.Authorization });
    return json({ data: { id: "job-a", state: "ready" } });
  });
  const file = { fileName: "测试.csv", format: "csv", contentBase64: "YWJj" };
  await client.inspectPointImport(file);
  await client.createPointImport({ ...file, expectedRevision: "6", mapping: { id: 0 } });
  await client.pointImportJob("job/a");
  await client.pointImportRows("job/a", 25, 25);
  await client.pointImportErrors("job/a", 0, 100);
  await client.cancelPointImport("job/a");
  await client.commitPointImport("job/a", "6");
  await client.importHistory(25, 25);
  assert.ok(calls.every(call => call.token === "Bearer import-token"));
  assert.deepEqual(calls.map(call => call.path), [
    "/api/v1/config/point-imports/inspect", "/api/v1/config/point-imports", "/api/v1/config/point-imports/job%2Fa",
    "/api/v1/config/point-imports/job%2Fa/rows?offset=25&limit=25", "/api/v1/config/point-imports/job%2Fa/errors?offset=0&limit=100",
    "/api/v1/config/point-imports/job%2Fa/cancel", "/api/v1/config/point-imports/job%2Fa/commit", "/api/v1/config/import-history?offset=25&limit=25",
  ]);
  assert.deepEqual(calls[0].body, file);
  assert.deepEqual(calls[6].body, { expectedRevision: "6" });
  assert.equal(calls[6].method, "POST");
});

test("SCL inspection sends unchanged raw bytes and MMS reading uses the existing command envelope", async () => {
  const calls = [];
  const client = createManagementClient("scl-token", async (path, options) => {
    calls.push({path, method: options.method, body: JSON.parse(options.body), authorization: options.headers.Authorization});
    return json({data: {accepted: true}});
  });
  const source = {fileName: "原件.scd", contentBase64: "77u/PIAA/z4="};
  await client.inspectIec61850Resource(source);
  await client.readBinding("mms/client", "输入绑定 with space");
  await client.command("mms/client", "restart");
  assert.deepEqual(calls, [
    {path: "/api/v1/config/iec61850-resources/inspect", method: "POST", body: source, authorization: "Bearer scl-token"},
    {path: "/api/v1/channels/mms%2Fclient/commands", method: "POST", body: {command: "read", bindingId: "输入绑定 with space"}, authorization: "Bearer scl-token"},
    {path: "/api/v1/channels/mms%2Fclient/commands", method: "POST", body: {command: "restart"}, authorization: "Bearer scl-token"},
  ]);
});


test("queue exports and recovery preserve exact cursors and authenticated CAS envelopes", async () => {
  const calls = [];
  const client = createManagementClient("queue-token", async (path, options) => {
    calls.push({path, method: options.method, body: options.body && JSON.parse(options.body), token: options.headers.Authorization});
    return json({data: {ok: true}});
  });
  const scope = "a".repeat(64), cursor = "9223372036854775806";
  const disposition = {action: "discardScope", scope, expectedWatermark: "b".repeat(64), reason: "已核对导出", confirm: true};
  const restore = {revision: cursor, expectedDraftRevision: "6", expectedScope: scope};
  await client.forwardQueueScopes(25, 25);
  await client.forwardQueueRecords(scope, cursor, 25);
  await client.forwardQueueDispositions(25, 25);
  await client.disposeForwardQueue(disposition);
  await client.configurationRevision(cursor);
  await client.restoreConfigurationDraft(restore);
  assert.ok(calls.every(call => call.token === "Bearer queue-token"));
  assert.equal(calls[1].path, `/api/v1/forward-queue/records?scope=${scope}&after=${cursor}&limit=25`);
  assert.deepEqual(calls[3].body, disposition);
  assert.equal(calls[4].path, `/api/v1/config/history/${cursor}`);
  assert.deepEqual(calls[5].body, restore);
});

test('patrol preview validates its own UDP port and station while preserving explicit point indexes', async () => {
  const calls=[];
  const client=createManagementClient('token',async(path,options)=>{calls.push({path,body:JSON.parse(options.body)});return json({data:{project:{schemaVersion:6}}});});
  const body={remoteAddress:'127.0.0.1',remotePort:2404,remoteCommonAddress:1,udpForward:true,udpRemoteAddress:'127.0.0.1',udpRemotePort:9300,stationId:0,pointsCsv:'id,name,type,inputIoa,monitorIndex\np1,point,1,10,55'};
  await assert.rejects(client.iec104Preview({...body,udpRemotePort:0}),{code:'invalid_iec104_parameters'});
  await assert.rejects(client.iec104Preview({...body,stationId:65536}),{code:'invalid_iec104_parameters'});
  await client.iec104Preview(body);
  assert.deepEqual(calls,[{path:'/api/v1/config/iec104-preview',body}]);
});
