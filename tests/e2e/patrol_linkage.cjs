"use strict";

const assert = require("node:assert/strict");
const {spawn} = require("node:child_process");
const {randomBytes, randomUUID} = require("node:crypto");
const {once} = require("node:events");
const fs = require("node:fs/promises");
const net = require("node:net");
const os = require("node:os");
const path = require("node:path");
const {createInterface} = require("node:readline");
const tls = require("node:tls");
const {setTimeout: delay} = require("node:timers/promises");
const {testHelpers:{mutateIdentityOnce}} = require("./batch2_scenario.cjs");

const projectId = "default-project", revisionId = "loop-revision", nodeId = "loop-node";
const equipmentId = "patrol-1", channelId = "patrol-channel", pointId = "patrol-trigger";
const bindingId = "patrol-trigger-input", ruleId = "patrol-alarm", alarmIoa = 1001;
const station = 7, monitor = 42, pointMonitor = 43;
const draft = {projectId, revisionId}, scope = new URLSearchParams(draft);
const route = "/api/v1/auxiliary/patrol";
const listUrl = route + "?" + new URLSearchParams({...draft, equipmentId});

async function until(read, accepts, description, timeout = 20000) {
  const deadline = Date.now() + timeout;
  let last;
  do {
    last = await read();
    if (accepts(last)) return last;
    await delay(100);
  } while (Date.now() < deadline);
  throw Error(`Timeout: ${description}; last=${JSON.stringify(last)}`);
}

async function configure(api, devicePort, receiverPort) {
  const {emptyConfiguration, createDestination, createMapping} = await import("../../web/features/forwarding/model.mjs");
  await api("POST", "/api/v1/draft-revisions", {schemaVersion:"1", ...draft, expectedActiveRevisionId:null,
    expectedProjectRowVersion:"1", changeNote:"隔离模拟智能巡视"}, [201]);
  let revisionRowVersion = "1";
  if (process.env.POWERCOMMSCADA_PATROL_BROWSER === "1") {
    const setupPath = "/api/v1/engineering/setup", current = await api("GET", setupPath + "?" + scope);
    const saved = await api("POST", setupPath + "?projectId=" + projectId, {schemaVersion:"1", ...draft, operationId:randomUUID(),
      expectedSetupRowVersion:current.setupRowVersion, expectedRevisionRowVersion:current.revisionRowVersion,
      setup:{schemaVersion:1, projectId, scheme:"auxiliary", sources:[], drawings:[], resolutions:{},
        stationInfo:{name:"隔离模拟站", voltageLevel:"110", city:"上海"}}});
    revisionRowVersion = saved.revisionRowVersion;
  }
  await api("POST", "/api/v1/draft-channels", {schemaVersion:"1", ...draft, nodeId, channelId, expectedRevisionRowVersion:revisionRowVersion, enabled:true,
    iec104Client:{schemaVersion:1, configType:"iec104Client", remoteAddress:"127.0.0.1", port:devicePort, localAddress:"",
      commonAddress:1, stationTimeZone:"UTC", autoReconnect:true, reconnectIntervalMs:200, automaticGeneralInterrogation:true}}, [201]);
  for (const [id, ioa, name] of [[pointId, alarmIoa, "模拟巡视联动信号"], ["patrol-online", 1002, "模拟巡视设备在线"]]) {
    const current = await api("GET", "/api/v1/draft-points/list?" + scope);
    await api("POST", "/api/v1/draft-points", {schemaVersion:"1", ...draft, pointId:id, name, type:"single_point", unit:"",
      expectedRevisionRowVersion:current.revisionRowVersion, iec104Inputs:[{bindingId:`${id}-input`, channelId, ioa, typeId:1, enabled:true}],
      historyPolicy:null}, [201]);
  }
  const catalog = await api("GET", "/api/v1/equipment/draft?" + scope);
  const stationId = "sim-station", directory = catalog.directory;
  directory.stations = [{stationId, name:"隔离模拟站", code:"SIM", description:""}];
  directory.auxiliaryPresentation = {schemaVersion:1, enabledModules:["monitoring"]};
  directory.equipment = [{equipmentId, stationId, areaId:"", name:"模拟巡视主机", category:"patrol", code:"M1", description:"",
    configurationStatus:"ready", attributeDefinitions:[], attributeValues:[],
    slots:[{slotId:"online", name:"巡视设备在线", allowedPointTypes:["single_point"], unit:"", required:true}],
    pointBindings:[{bindingId:"patrol-online-slot", slotId:"online", pointId:"patrol-online"}],
    auxiliaryMonitoring:{schemaVersion:1, profileId:"patrol", controllerEquipmentId:"", circuit:"", zoneAreaId:"",
      externalSystemId:"", externalObjectId:"", relatedEquipmentIds:[], signals:[{role:"online", slotId:"online", activeValue:true}]}}];
  await api("PUT", "/api/v1/equipment/draft", {schemaVersion:1, ...draft, directory, operationId:randomUUID(),
    expectedRevisionRowVersion:catalog.revisionRowVersion, expectedDirectoryRowVersion:catalog.rowVersion});

  const alarms = await api("GET", "/api/v1/alarms/draft?" + scope);
  const rule = {schemaVersion:1, projectId, nodeId, ruleId, ruleVersion:"v1", configRevision:revisionId,
    pointId, bindingId, channelId, kind:"booleanEquals", booleanValue:true, doublePointValue:"on",
    threshold:0, hysteresis:0, activationDelayMillis:0, recoveryDelayMillis:0};
  await api("PUT", "/api/v1/alarms/draft", {schemaVersion:1, ...draft, expectedRevisionRowVersion:alarms.revisionRowVersion,
    expectedRuleRowVersion:"0", enabled:true, rule});

  const forwarding = await api("GET", "/api/v1/forwarding/draft?" + scope);
  const destination = createDestination("udpSender", nodeId);
  Object.assign(destination, {name:"模拟巡视点值", enabled:true, qualityLossPolicy:"allowWithDiagnostic"});
  Object.assign(destination.udpSender, {remotePort:receiverPort, payloadProfileId:"ev8000.point.v1", stationId:station,
    timestampZone:"Asia/Shanghai", missingSourceTime:"sendTime"});
  const mapping = createMapping(destination, {id:pointId, type:"single_point"});
  mapping.udpAddress.monitorIndex = pointMonitor;
  const configuration = {...emptyConfiguration(projectId), destinations:[destination], mappings:[mapping]};
  await api("PUT", "/api/v1/forwarding/draft", {schemaVersion:1, ...draft, operationId:randomUUID(), configuration,
    expectedRevisionRowVersion:forwarding.revisionRowVersion, expectedConfigurationRowVersion:forwarding.configurationRowVersion});

  const nodeDraft = {...draft, nodeId}, query = new URLSearchParams(nodeDraft);
  const artifact = await api("GET", "/api/v1/draft-artifacts?" + query);
  await api("POST", "/api/v1/draft-artifacts", {schemaVersion:"1", ...nodeDraft, expectedRevisionRowVersion:artifact.revisionRowVersion,
    expectedArtifactRowVersion:artifact.artifactRowVersion}, [200, 201]);
  const source = await api("GET", "/api/v1/publication-sources?" + query), publicationId = "patrol-publication";
  await api("POST", source.activationRequired ? "/api/v1/activation-tasks" : "/api/v1/publication-tasks",
    {schemaVersion:"1", ...nodeDraft, publicationId, sourceRowVersion:source.sourceRowVersion,
      artifactRowVersion:source.artifactRowVersion, expectedActualRevision:source.expectedActualRevision}, [201]);
  await until(() => api("POST", "/api/v1/publication-tasks/dispatch", {schemaVersion:"1", projectId, nodeId, publicationId}, [202, 409]),
    body => !body.code, "connected isolated node accepts publication", 30000);
  const task = await until(() => api("GET", "/api/v1/publication-tasks?" + new URLSearchParams({projectId, publicationId})),
    body => ["completed", "failed", "rejected", "actual_unknown"].includes(body.status), "published patrol fixture", 45000);
  assert.equal(task.status, "completed");
}

async function exercisePatrolLinkage({api, control, received, respond}) {
  const list = (allowed = [200]) => api("GET", listUrl, undefined, allowed);
  const countActions = () => received.filter(event => event.status === "received" && ["manual", "alarm"].includes(event.operation)).length;
  const getAction = operation => until(() => received.find(row => row.operation === operation), Boolean, `${operation} UDP action`);
  const waitRun = (accept, description) => until(async () => (await list()).runs.find(accept), Boolean, description);
  const getAlarm = async () => (await api("GET", `/api/v1/alarms/states?projectId=${projectId}`, undefined, [200, 409, 503])).states?.find(item => item.rule.ruleId === ruleId);
  const request = {schemaVersion:1, ...draft, equipmentId, operationId:randomUUID()};

  await control("update", {ioa:alarmIoa, value:false});
  await until(getAlarm, row => row?.state.synchronized && !row.state.indeterminate && !row.state.active, "confirmed inactive alarm baseline");
  const initial = await until(() => list([200, 409, 503]), response => response.canRequest === true, "manual patrol is authorized");
  assert.deepEqual(initial.runs, [], "denied requests and initial point state must not create a patrol run");
  assert.equal(countActions(), 0, "initial point state must not start a patrol");

  await api("POST", route, request, [200, 201, 202]);
  const manual = await getAction("manual");
  assert.deepEqual([manual.station, manual.monitor, manual.attribute, manual.value], [station, monitor, "动作", "巡视"]);
  const manualRun = run => run.operationId === request.operationId && run.source === "manual";
  await waitRun(run => manualRun(run) && run.status === "pending", "manual request waits for a reverse file");
  await respond(manual, {station:station + 1});
  await respond(manual, {wireTime:"2020-01-01T00:00:00", observationOnly:true});
  await respond(manual, {resultOnly:true});
  await delay(1200);
  assert.equal((await list()).runs.find(manualRun)?.status, "pending", "wrong station, old observation and an unstamped result must not settle a pending request");
  await respond(manual);
  const manualDone = await waitRun(run => manualRun(run) && run.status === "succeeded", "manual reverse receipt completes original operation");
  assert.equal(manualDone.value, 1.25);
  assert.ok(Number.isFinite(Date.parse(manualDone.observedAt)));
  await api("POST", route, request, [200, 201, 202]);
  assert.equal((await list()).runs.filter(manualRun).length, 1, "same operation ID reuses the manual receipt");
  assert.equal(countActions(), 1, "same operation ID must not send again");

  await control("update", {ioa:alarmIoa, value:true});
  await until(getAlarm, row => row?.state.active && row.state.occurrenceId, "live alarm activation");
  const alarm = await getAction("alarm");
  assert.deepEqual([alarm.station, alarm.monitor, alarm.attribute, alarm.value], [station, monitor, "变位", "合"]);
  const point = await until(() => received.find(row => row.operation === "point_value" && row.value === "合"), Boolean, "existing point forwarding remains active");
  assert.deepEqual([point.station, point.monitor, point.attribute, point.file], [station, pointMonitor, "告知", null]);
  await respond(alarm);
  const alarmDone = await waitRun(run => run.source === "alarm" && run.status === "succeeded", "alarm reverse receipt completes alarm run");
  assert.equal(alarmDone.value, 1.25);
  await control("update", {ioa:alarmIoa, value:true});
  await delay(1000);
  assert.equal(countActions(), 2, "a repeated active alarm value must not dispatch a second patrol");
  assert.equal((await list()).runs.length, 2);
  assert.deepEqual(received.filter(row => row.status === "rejected"), []);
  return {manual:manualDone, alarm:alarmDone, events:received,
    checked:["wrong station", "older observation", "unstamped result", "same-operation retry", "duplicate alarm value", "point forwarding"]};
}

async function verifyPatrolAuthorization({request, origin, newContext}) {
  const userId = "patrol-reviewer", roleId = "patrol-read-only";
  const password = randomBytes(24).toString("base64url");
  const mutate = payload => mutateIdentityOnce({context:{request}, origin, until}, payload);
  await mutate({operation:"createUser", user:{userId, username:userId, displayName:"隔离巡视只读人员", enabled:true}, password});
  await mutate({operation:"createRole", role:{roleId, name:"隔离巡视只读", permissions:["workspace.ops.enter", "equipment.read"],
    delegablePermissions:[], enabled:true}});
  await mutate({operation:"createBinding", binding:{bindingId:"patrol-reviewer-binding", subjectType:"human_user", subjectId:userId,
    roleId, scopeType:"project", scopeId:projectId, validFrom:"", validUntil:"", enabled:true}});

  const reviewer = await newContext();
  const deny = async (response, status, code) => {
    assert.equal(response.status(), status);
    const body = await response.json();
    assert.equal(body.code, code);
    assert.equal(Object.hasOwn(body, "run"), false);
    assert.equal(Object.hasOwn(body, "runs"), false);
    return {status, code};
  };
  const post = (client, csrfToken) => client.post(route, {headers:{Origin:origin, "X-CSRF-Token":csrfToken},
    data:{schemaVersion:1, ...draft, equipmentId, operationId:randomUUID()}});
  try {
    const withoutSession = await deny(await post(reviewer, ""), 401, "AUTH_SESSION_INVALID");
    const badCsrf = await deny(await post(request, randomBytes(32).toString("base64url")), 403, "AUTH_CSRF_REJECTED");
    const login = await reviewer.post("/api/v1/auth/login", {headers:{Origin:origin}, data:{schemaVersion:"1", username:userId, password}});
    assert.equal(login.status(), 200);
    const session = await login.json();
    assert.equal(session.user.userId, userId);
    assert.ok(session.csrfToken);
    const readOnly = await until(async () => {
      const response = await reviewer.get(listUrl);
      return response.status() === 200 ? response.json() : null;
    }, Boolean, "project-scoped read-only user can list patrol records");
    assert.equal(readOnly.canRequest, false);
    const noPermission = await deny(await post(reviewer, session.csrfToken), 403, "PATROL_ACCESS_DENIED");
    return {withoutSession, badCsrf, noPermission, readOnlyCanRequest:readOnly.canRequest};
  } finally {
    await reviewer.dispose();
  }
}

async function verifyPatrolBrowser({request, origin, received, respond}) {
  const {chromium} = require("playwright");
  const browser = await chromium.launch({headless:true,
    executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER || "/usr/bin/google-chrome"});
  let page;
  const errors = [];
  try {
    const context = await browser.newContext({baseURL:origin, ignoreHTTPSErrors:true,
      storageState:await request.storageState(), viewport:{width:1440, height:1000}});
    page = await context.newPage();
    page.on("pageerror", error => errors.push(error.message));
    page.setDefaultTimeout(20000);
    await page.goto("/ops");
    const nav = page.getByRole("navigation", {name:"辅控模块导航"});
    await until(async () => {
      if (await nav.isVisible()) return true;
      const monitorEntry = page.locator("#ops-tab-screen");
      if (await monitorEntry.isVisible() && await monitorEntry.isEnabled()) {await monitorEntry.click();return true;}
      const entry = page.locator('a[href="/ops"]:visible').first();
      if (new URL(page.url()).pathname !== "/ops" && await entry.isVisible()) await entry.click();
      return false;
    }, Boolean, "authorized auxiliary monitor workspace");
    await nav.getByRole("button", {name:"在线监测", exact:true}).click();
    await page.getByRole("button", {name:"设备列表", exact:true}).click();
    const card = page.locator(`button[data-device="${equipmentId}"]:visible`).first();
    await card.click();
    const drawer = page.getByRole("dialog", {name:"模拟巡视主机", exact:true});
    const patrol = drawer.getByRole("region", {name:"点位巡视", exact:true});
    const start = patrol.getByRole("button", {name:"发起点位巡视", exact:true});
    await patrol.getByText("巡视结果已回传", {exact:true}).waitFor();
    await patrol.getByText("1.25", {exact:true}).waitFor();

    const after = received.length;
    const [response] = await Promise.all([
      page.waitForResponse(reply => new URL(reply.url()).pathname === route && reply.request().method() === "POST"),
      start.click(),
    ]);
    assert.ok(response.ok(), `browser patrol request: ${response.status()}`);
    const {run} = await response.json();
    assert.equal(run.source, "manual");
    assert.equal(run.status, "pending");
    await patrol.getByText("等待巡视回传", {exact:true}).waitFor();
    assert.ok(await start.isDisabled());
    const action = await until(() => received.slice(after).find(row => row.status === "received" && row.operation === "manual"),
      Boolean, "manual patrol from browser sends UDP to the mock");
    assert.deepEqual([action.station, action.monitor, action.attribute, action.value], [station, monitor, "动作", "巡视"]);
    await respond(action);
    await patrol.getByText(run.operationId, {exact:true}).waitFor();
    await patrol.getByText("巡视结果已回传", {exact:true}).waitFor();
    await patrol.getByText("1.25", {exact:true}).waitFor();
    assert.deepEqual(errors, []);
    return {operationId:run.operationId, displayedValue:1.25, actionId:action.actionId};
  } catch (error) {
    if (page) console.error("Patrol browser diagnostic:", new URL(page.url()).pathname, (await page.locator("body").innerText()).slice(0, 2500), errors);
    throw error;
  } finally {
    await browser.close();
  }
}

function messages(child, name) {
  const rows = [], failures = [];
  const lines = createInterface({input:child.stdout});
  lines.on("line", line => {
    try { rows.push(JSON.parse(line)); }
    catch { failures.push(`${name} sent an invalid status line`); }
  });
  child.on("error", error => failures.push(`${name}: ${error.message}`));
  return {rows, read() {
    assert.deepEqual(failures, []);
    assert.equal(child.exitCode, null, `${name} exited`);
    assert.equal(child.signalCode, null, `${name} stopped`);
    return rows;
  }};
}

async function stop(child, signal = "SIGTERM", timeout = 5000) {
  if (!child?.pid || child.exitCode !== null || child.signalCode !== null) return;
  if (signal) child.kill(signal);
  await Promise.race([once(child, "exit"), delay(timeout, undefined, {ref:false})]);
  if (child.exitCode !== null || child.signalCode !== null) return;
  child.kill("SIGKILL");
  await once(child, "exit");
}

async function main() {
  const installed = Boolean(process.env.POWERCOMM_TEST_MIGRATE_EXECUTABLE);
  const database = process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;
  assert.ok(installed ? database === "powercommscada" : database?.startsWith("powercommscada_loop_"));
  assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION, "1");
  assert.ok(path.isAbsolute(process.env.POWERCOMMSCADA_LOOP_PATROL_LINKAGE_EVIDENCE || ""));
  const root = await fs.mkdtemp(path.join(os.tmpdir(), "powercommscada-patrol-"));
  const reverseDir = path.join(root, "reverse");
  const sockets = new Set();
  let info, fixture, receiver, request;
  const proxy = tls.createServer(socket => {
    if (!info) return socket.destroy();
    const upstream = net.connect(info.httpPort, "127.0.0.1");
    for (const stream of [socket, upstream]) {
      sockets.add(stream);
      stream.on("error", () => {socket.destroy(); upstream.destroy();});
      stream.on("close", () => sockets.delete(stream));
    }
    socket.pipe(upstream).pipe(socket);
  });
  proxy.on("tlsClientError", () => {});
  const control = async (action, fields = {}) => {
    const response = await fetch(`http://127.0.0.1:${info.controlPort}/control`, {method:"POST", signal:AbortSignal.timeout(20000),
      headers:{"X-Test-Token":info.controlToken, "Content-Type":"application/json"}, body:JSON.stringify({action, ...fields})});
    assert.equal(response.status, 200, `isolated fixture control ${action}`);
    return response.json();
  };
  let cleanupPromise;
  const cleanup = () => cleanupPromise ??= (async () => {
    if (request) await request.dispose().catch(() => {});
    if (info && fixture?.exitCode === null && fixture?.signalCode === null) await control("quit").catch(() => {});
    await stop(fixture, info ? null : "SIGTERM", 15000);
    await stop(receiver);
    for (const socket of sockets) socket.destroy();
    if (proxy.listening) await new Promise(resolve => proxy.close(resolve));
    await fs.rm(root, {recursive:true, force:true});
  })();
  const interrupted = () => cleanup().then(() => process.exit(143), () => process.exit(1));
  process.once("SIGTERM", interrupted);
  try {
    await fs.mkdir(reverseDir);
    await new Promise((resolve, reject) => {proxy.once("error", reject); proxy.listen(0, "127.0.0.1", resolve);});
    const origin = `https://127.0.0.1:${proxy.address().port}`;
    const bootstrap = randomBytes(24).toString("base64url");
    receiver = spawn("python3", [path.join(__dirname, "../acceptance/patrol_linkage_receiver.py"), "--reverse-dir", reverseDir,
      "--result", "controlled"], {stdio:["pipe", "pipe", "inherit"]});
    const mock = messages(receiver, "patrol receiver");
    const ready = await until(() => mock.read().find(row => row.status === "listening"), Boolean, "patrol receiver startup");
    const respond = async (action, changes = {}) => {
      const after = mock.read().length;
      const value = JSON.stringify({actionId:action.actionId, ...changes}) + "\n";
      await new Promise((resolve, reject) => receiver.stdin.write(value, error => error ? reject(error) : resolve()));
      return until(() => mock.read().slice(after).find(row => row.status === "replied" && row.actionId === action.actionId), Boolean, "committed reverse E file");
    };
    fixture = spawn(process.argv[2], [], {env:{...process.env, POWERCOMMSCADA_LOOP_ORIGIN:origin,
      POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD:bootstrap, POWERCOMMSCADA_LOOP_PATROL_LINKAGE_PORT:String(ready.port),
      POWERCOMMSCADA_LOOP_PATROL_LINKAGE_REVERSE_DIR:reverseDir}, stdio:["ignore", "pipe", "inherit"]});
    const native = messages(fixture, "SCADA and Forward fixture");
    info = await until(() => native.read()[0], Boolean, "disposable MySQL migration and fixture startup", 150000);
    await until(async () => {
      try {return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`, {signal:AbortSignal.timeout(1000)})).status;}
      catch {return 0;}
    }, status => status === 200, "SCADA HTTP startup");
    await control("forward-start");
    await control("update", {ioa:alarmIoa, value:false});
    await control("update", {ioa:1002, value:true});
    proxy.setSecureContext({key:await fs.readFile(info.key), cert:await fs.readFile(info.certificate)});

    const newContext = () => require("playwright").request.newContext({baseURL:origin, ignoreHTTPSErrors:true});
    request = await newContext();
    let csrf = "";
    const api = async (method, url, data, allowed = [200]) => {
      const result = await request.fetch(url, {method, data, headers:{Origin:origin, "X-CSRF-Token":csrf}, timeout:25000});
      const body = await result.json();
      assert.ok(allowed.includes(result.status()), `${method} ${url}: ${result.status()} ${body.code || ""} ${body.message || ""}`);
      return body;
    };
    const login = password => api("POST", "/api/v1/auth/login", {schemaVersion:"1", username:"admin", password});
    const session = await login(bootstrap);
    csrf = session.csrfToken;
    if (session.user.passwordChangeRequired) {
      const password = randomBytes(24).toString("base64url");
      await api("POST", "/api/v1/auth/password", {schemaVersion:"1", currentPassword:bootstrap, newPassword:password});
      csrf = (await login(password)).csrfToken;
    }
    await configure(api, info.devicePort, ready.port);
    const authorization = await verifyPatrolAuthorization({request, origin, newContext});
    const evidence = await exercisePatrolLinkage({api, control, received:mock.rows, respond});
    if (process.env.POWERCOMMSCADA_PATROL_BROWSER === "1") {
      evidence.browser = await verifyPatrolBrowser({request, origin, received:mock.rows, respond});
      console.log("PASS: browser patrol dispatch and displayed reverse result");
    }
    await fs.writeFile(process.env.POWERCOMMSCADA_LOOP_PATROL_LINKAGE_EVIDENCE, JSON.stringify({...evidence, authorization}, null, 2) + "\n", {flag:"wx", mode:0o600});
    console.log("PASS: isolated manual patrol, alarm-triggered patrol, encrypted session and reverse E files");
  } finally {
    await cleanup();
    process.off("SIGTERM", interrupted);
  }
}

if (require.main === module) main().catch(error => {console.error(error.stack); process.exitCode = 1;});
module.exports = {exercisePatrolLinkage};
