"use strict";

// Real Chrome, authenticated HTTP and the disposable MySQL/Forward fixture.
// No route interception, injected application state or fabricated server reply.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const https = require("node:https");
const {randomBytes} = require("node:crypto");

const projectId = "default-project", pointId = "loop-point", revisionId = "loop-revision";
const evidence = {responseLoss: {databaseCommitUnknownInjected: false}};
const state = {readers: []};
const artifactDir = () => process.env.POWERCOMMSCADA_EQUIPMENT_SCOPE_ARTIFACT_DIR
  || "/tmp/powercommscada-equipment-scope-browser";
function save() {
  fs.mkdirSync(artifactDir(), {recursive: true});
  fs.writeFileSync(path.join(artifactDir(), "evidence.json"), JSON.stringify(evidence, null, 2) + "\n");
}
async function read(context, origin, route, expected = 200) {
  const response = await context.request.get(origin + route);
  const body = await response.json();
  assert.equal(response.status(), expected, `${route}: ${response.status()} ${JSON.stringify(body)}`);
  return body;
}
async function headers(context, origin) {
  const me = await read(context, origin, "/api/v1/auth/me");
  assert.ok(me.csrfToken);
  return {Origin: origin, "X-CSRF-Token": me.csrfToken};
}
async function mutate(context, origin, route, data, method = "post", expected = 200) {
  const response = await context.request[method](origin + route, {headers: await headers(context, origin), data});
  const body = await response.json();
  assert.equal(response.status(), expected, `${method} ${route}: ${response.status()} ${JSON.stringify(body)}`);
  return body;
}
async function ready({context, origin, until}) {
  return until(async () => {
    const response = await context.request.get(`${origin}/api/v2/equipment/scope-installation?projectId=${projectId}`);
    return response.status() === 200 ? response.json() : {};
  }, body => body.runtimeReady === true, "trusted equipment scope installed and reopened", 20000);
}
async function assignments(context, origin, revision) {
  return read(context, origin, `/api/v2/equipment/point-assignments?projectId=${projectId}&revisionId=${revision}&limit=100`);
}
async function directory(context, origin, revision) {
  return read(context, origin, `/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revision}`);
}
async function saveDirectory(context, origin, revision, snapshot, model, operationId) {
  return mutate(context, origin, "/api/v1/equipment/draft", {
    schemaVersion: 1, projectId, revisionId: revision, operationId,
    expectedRevisionRowVersion: snapshot.revisionRowVersion,
    expectedDirectoryRowVersion: snapshot.rowVersion, directory: model
  }, "put");
}

// Drop a real successful response before reading its body. This exercises lost
// receipt recovery; it does not pretend to inject an ambiguous SQL COMMIT.
async function discardReceipt(context, origin, route, data) {
  const body = Buffer.from(JSON.stringify(data));
  const cookie = (await context.cookies(origin + route)).filter(item => item.path.startsWith("/api"))
    .map(item => `${item.name}=${item.value}`).join("; ");
  const requestHeaders = {...await headers(context, origin), Cookie: cookie,
    "Content-Type": "application/json", "Content-Length": body.length};
  return new Promise((resolve, reject) => {
    let discarded = false;
    const request = https.request(new URL(route, origin), {method: "PUT", rejectUnauthorized: false,
      headers: requestHeaders}, response => {
      discarded = true;
      const status = response.statusCode;
      response.on("error", () => {});
      response.destroy(); request.destroy();
      resolve({status, bodyRead: false, responseDelivery: "discarded-before-body"});
    });
    request.on("error", error => { if (!discarded) reject(error); });
    request.setTimeout(20000, () => request.destroy(new Error("lost-receipt request timed out")));
    request.end(body);
  });
}

async function createDraft(args) {
  const {context, origin} = args;
  const snapshot = await directory(context, origin, revisionId);
  const model = structuredClone(snapshot.directory);
  const device = model.equipment.find(item => item.code === "E1-QF");
  const area = model.areas.find(item => item.areaId === device.areaId);
  assert.ok(device && area);
  state.deviceId = device.equipmentId; state.leftAreaId = area.areaId;
  state.rightAreaId = "scope-area-other"; state.referenceDeviceId = "scope-equipment-reference";
  state.secondaryDeviceId = "scope-equipment-visible-z";
  state.hiddenAreaId = "scope-area-hidden";
  state.hiddenDeviceIds = [];
  model.areas.push({...structuredClone(area), areaId: "scope-area-child", parentAreaId: area.areaId,
    name: "范围核验子区域", code: "SCOPE-CHILD"});
  model.areas.push({...structuredClone(area), areaId: state.rightAreaId, parentAreaId: "",
    name: "范围核验另一区域", code: "SCOPE-OTHER"});
  device.areaId = "scope-area-child";
  const reference = {...structuredClone(device), equipmentId: state.referenceDeviceId,
    name: "跨设备引用不扩大授权", code: "SCOPE-REF", areaId: state.rightAreaId};
  reference.pointBindings = reference.pointBindings.map((binding, index) => ({...binding, bindingId: `scope-reference-binding-${index}`}));
  model.equipment.push(reference);
  const secondary = {...structuredClone(device), equipmentId: state.secondaryDeviceId,
    name: "范围分页第二个可见设备", code: "SCOPE-VISIBLE-Z"};
  secondary.pointBindings = secondary.pointBindings.map((binding, index) => ({...binding,
    bindingId: `scope-visible-binding-${index}`}));
  model.equipment.push(secondary);
  model.areas.push({...structuredClone(area), areaId: state.hiddenAreaId, parentAreaId: "",
    name: "目录分页无权区域", code: "SCOPE-HIDDEN"});
  // These real, valid engineering records sort before both readable devices.
  // There are more than a full public page (100), so filtering an SQL/JSON page
  // after slicing cannot accidentally pass this fixture.
  for (let index = 0; index < 120; ++index) {
    const suffix = String(index).padStart(3, "0"), equipmentId = `0-scope-hidden-${suffix}`;
    const hidden = {...structuredClone(device), equipmentId, areaId: state.hiddenAreaId,
      name: `SCOPE_UNAUTHORIZED_DEVICE_${suffix}`, code: `SCOPE-HIDDEN-${suffix}`};
    hidden.pointBindings = hidden.pointBindings.map((binding, slot) => ({...binding,
      bindingId: `scope-hidden-${suffix}-binding-${slot}`}));
    model.equipment.push(hidden); state.hiddenDeviceIds.push(equipmentId);
  }
  assert.ok(state.hiddenDeviceIds.every(id => id < state.deviceId && id < state.secondaryDeviceId));
  await saveDirectory(context, origin, revisionId, snapshot, model, "scope-directory-first");
  const initial = await assignments(context, origin, revisionId);
  assert.equal(initial.assignments.find(item => item.pointId === pointId).ownerType, "unassigned");
  const intent = {schemaVersion: 2, projectId, revisionId, operationId: "scope-assignment-lost-receipt",
    expectedRevisionRowVersion: initial.revisionRowVersion,
    changes: [{pointId, ownerType: "equipment", ownerId: state.deviceId,
      expectedRowVersion: initial.assignments.find(item => item.pointId === pointId).rowVersion}]};
  evidence.responseLoss = {...evidence.responseLoss,
    ...await discardReceipt(context, origin, "/api/v2/equipment/point-assignments", intent)};
  assert.equal(evidence.responseLoss.status, 200);
  const receipt = await read(context, origin, `/api/v2/equipment/operations?projectId=${projectId}&operationId=${intent.operationId}`);
  const replay = await mutate(context, origin, "/api/v2/equipment/point-assignments", intent, "put");
  assert.equal(replay.replayed, true); assert.equal(replay.requestSha256, receipt.requestSha256);
  const changed = structuredClone(intent); changed.changes[0].ownerType = "unassigned"; changed.changes[0].ownerId = "";
  await mutate(context, origin, "/api/v2/equipment/point-assignments", changed, "put", 409);
  evidence.responseLoss.operationId = intent.operationId;
  evidence.responseLoss.receipt = receipt; evidence.responseLoss.replayed = replay.replayed;
  evidence.initialAssignments = await assignments(context, origin, revisionId);
  assert.equal(evidence.initialAssignments.assignments.find(item => item.pointId === pointId).ownerId, state.deviceId);
  evidence.directory = {deviceId: state.deviceId, leftAreaId: state.leftAreaId,
    rightAreaId: state.rightAreaId, referenceDeviceId: state.referenceDeviceId,
    secondaryDeviceId: state.secondaryDeviceId, hiddenAreaId: state.hiddenAreaId,
    unauthorizedEquipmentCount: state.hiddenDeviceIds.length};
  save();
}

async function preparePublication(args, revision, label) {
  const {context, origin} = args;
  const current = await assignments(context, origin, revision);
  const plan = await mutate(context, origin, "/api/v2/equipment/scope-change-plans", {
    schemaVersion: 2, projectId, revisionId: revision,
    expectedRevisionRowVersion: current.revisionRowVersion, operationId: `scope-plan-${label}`});
  if (revision !== revisionId) {
    assert.equal(plan.expansionRequired, true, "moving equipment into the second reader's area expands its trusted descendants");
    assert.ok(plan.expansions.some(item => item.subjectId === "scope-reader-right" && item.resourceId === pointId));
  }
  const confirmed = await mutate(context, origin, "/api/v2/equipment/scope-change-confirmations", {
    schemaVersion: 2, projectId, planId: plan.planId, expectedPlanRowVersion: plan.rowVersion,
    contentSha256: plan.contentSha256, operationId: `scope-confirm-${label}`});
  assert.equal(confirmed.state, "confirmed");
  evidence[`plan-${label}`] = confirmed; save();
  if (label === "replacement") {
    // The deliberately failed attempt already invalidated the first socket.
    // Establish fresh actual authority so the next successful switch, rather
    // than the earlier rollback, is responsible for the observed revocation.
    const installed = await ready(args);
    assert.equal(installed.revisionId, revisionId);
    const left = state.readers.find(reader => reader.side === "left");
    await read(left.context, origin, pointQuery);
    // Fault setup may restart SCADA before the second dispatch. A cursor from
    // the current process distinguishes graph invalidation from key rotation.
    const cursorPage = await read(left.context, origin, `/api/v2/equipment/catalog?projectId=${projectId}&limit=1`);
    assert.equal(cursorPage.items.length, 1); assert.ok(cursorPage.nextCursor);
    assert.equal(cursorPage.revisionId, revisionId);
    assert.equal(cursorPage.scopeGraphVersion, installed.scopeGraphVersion);
    state.catalogCursor = cursorPage.nextCursor;
    evidence.catalogPagination.replacementCursorBaseline = {revisionId: cursorPage.revisionId,
      scopeGraphVersion: cursorPage.scopeGraphVersion, cursorIssuedByCurrentProcess: true};
    await showAuthorizedDevicePoint(left, args);
    await openPointSetProbe(left, args);
    evidence.replacementSubscriptionBaseline = {open: true,
      messages: await left.page.evaluate(() => window.__equipmentScopeProbe.messages.length),
      scopeGraphVersion: installed.scopeGraphVersion};
    save();
  }
}

async function administration(args, payload, section, idName, id) {
  const {context, origin, until} = args;
  const response = await context.request.post(`${origin}/api/v1/iam/administration`, {
    headers: await headers(context, origin), data: {schemaVersion: 1, projectId, ...payload}});
  const body = await response.json();
  if (response.status() === 200) return body;
  assert.equal(response.status(), 503, JSON.stringify(body));
  assert.equal(body.code, "SCOPE_RESULT_UNKNOWN", "only an obsolete result stamp may require original-identity lookup");
  const recovered = await until(async () => {
    const result = await context.request.get(`${origin}/api/v1/iam/administration?schemaVersion=1&projectId=${projectId}&section=${section}&limit=100`);
    return result.status() === 200 ? result.json() : {};
  }, result => result[section]?.some(item => item[idName] === id), "query the original IAM entity after result fence");
  return recovered;
}
async function loginReader(args, side, areaId) {
  const {context, origin} = args;
  const temporary = randomBytes(24).toString("base64url"), password = randomBytes(24).toString("base64url");
  const userId = `scope-reader-${side}`;
  await administration(args, {operation: "createUser", user: {userId, username: userId,
    displayName: `范围只读${side}`, enabled: true}, password: temporary}, "users", "userId", userId);
  await administration(args, {operation: "createBinding", binding: {bindingId: `scope-binding-${side}`,
    subjectType: "human_user", subjectId: userId, roleId: "scope-read-role", scopeType: "area",
    scopeId: areaId, scopeMatchPolicy: "descendant_read_v1", validFrom: "", validUntil: "", enabled: true}},
  "bindings", "bindingId", `scope-binding-${side}`);
  await ready(args);
  const readerContext = await context.browser().newContext({ignoreHTTPSErrors: true,
    viewport: {width: 1440, height: 1000}}), page = await readerContext.newPage();
  const click = async (selector, route) => {
    const waiting = page.waitForResponse(response => new URL(response.url()).pathname === route && response.request().method() === "POST");
    void waiting.catch(() => {}); await page.locator(selector).click();
    const response = await waiting; assert.equal(response.status(), 200, await response.text()); return response.json();
  };
  await page.goto(origin + "/login"); await page.locator("#username").fill(userId); await page.locator("#password").fill(temporary);
  const restricted = await click("#login-button", "/api/v1/auth/login"); assert.equal(restricted.user.passwordChangeRequired, true);
  await page.locator("#current-password").fill(temporary); await page.locator("#new-password").fill(password); await page.locator("#confirm-password").fill(password);
  await click("#save-password-button", "/api/v1/auth/password");
  await page.locator("#username").fill(userId); await page.locator("#password").fill(password);
  const loggedIn = await click("#login-button", "/api/v1/auth/login");
  assert.equal(loggedIn.availableWorkspaces.length, 1); assert.equal(loggedIn.availableWorkspaces[0].id, "ops");
  await page.waitForURL(url => url.pathname === "/ops");
  const result = {context: readerContext, page, side, userId}; state.readers.push(result); return result;
}
const pointQuery = `/api/v1/realtime/points/latest?projectId=${projectId}&nodeId=loop-node&pointId=${pointId}`;
const historyQuery = `/api/v1/history/events?${new URLSearchParams({projectId, pointId,
  fromSeconds: "0", fromNanos: "0", throughSeconds: "2100000000", throughNanos: "0", limit: "100"})}`;
async function showAuthorizedDevicePoint(reader, {origin, until}) {
  const {page} = reader;
  await page.bringToFront();
  const revalidate = page.getByRole("button", {name: "重新核验并读取", exact: true});
  if (await revalidate.isVisible()) await revalidate.click();
  await page.locator("#ops-tab-equipment").click();
  const panel = page.locator("#equipment-runtime-root"), picker = panel.getByLabel("选择设备工程", {exact: true});
  await until(() => picker.locator(`option[value="${projectId}"]`).count(), count => count === 1, "narrow reader's runtime project directory");
  if (await picker.inputValue() !== projectId) await picker.selectOption(projectId);
  await until(() => panel.getByRole("button").filter({hasText: "E1浏览器设备"}).count(), count => count === 1, "shipped runtime shows authorized device");
  await panel.getByRole("button").filter({hasText: "E1浏览器设备"}).click();
  await panel.getByRole("button", {name: "查看实时值与质量", exact: true}).click();
  await until(() => page.locator('#data-browser-root td.pc-data-value[data-current="true"]').count(), count => count === 1, "narrow ancestor reader displays actual live point", 20000);
}
async function openPointSetProbe(reader, {origin, until}) {
  await reader.page.evaluate(url => {
    if (window.__equipmentScopeProbe?.socket) window.__equipmentScopeProbe.socket.close();
    const probe = {messages: [], closed: false}; window.__equipmentScopeProbe = probe;
    const socket = new WebSocket(url); probe.socket = socket;
    socket.onmessage = event => probe.messages.push(JSON.parse(event.data));
    socket.onclose = () => {probe.closed = true;};
  }, origin.replace(/^https:/, "wss:") + `/api/v1/realtime/points/set/subscribe?projectId=${projectId}&points=`
    + encodeURIComponent(JSON.stringify([{nodeId: "loop-node", pointId}])));
  await until(() => reader.page.evaluate(() => ({messages: window.__equipmentScopeProbe.messages.length,
    closed: window.__equipmentScopeProbe.closed})), result => result.messages > 0 && !result.closed,
  "fresh native browser WebSocket is authorized and receives a real frame");
}
async function verifyCatalogPages({origin}, left, right) {
  const route = `/api/v2/equipment/catalog?projectId=${projectId}`;
  const expected = [state.deviceId, state.secondaryDeviceId].sort();
  const first = await read(left.context, origin, route + "&limit=1");
  assert.deepEqual(first.items.map(item => item.equipmentId), expected.slice(0, 1));
  assert.deepEqual(first.directory.equipment.map(item => item.equipmentId), expected.slice(0, 1),
    "the nested projection cannot bypass the public page bound");
  assert.ok(first.nextCursor, "two authorized records produce a cursor despite 120 earlier unauthorized records");
  const encoded = encodeURIComponent(first.nextCursor);
  const second = await read(left.context, origin, route + "&limit=1&cursor=" + encoded);
  assert.deepEqual(second.items.map(item => item.equipmentId), expected.slice(1));
  assert.equal(second.nextCursor, "");
  const complete = await read(left.context, origin, route + "&limit=100");
  assert.deepEqual(complete.items.map(item => item.equipmentId), expected);
  assert.equal(complete.nextCursor, "", "unauthorized rows cannot affect the public continuation/count");
  for (const body of [first, second, complete]) {
    const serialized = JSON.stringify(body);
    assert.ok(!serialized.includes("SCOPE_UNAUTHORIZED_DEVICE_"));
    assert.ok(!serialized.includes(state.hiddenAreaId));
    for (const hiddenId of state.hiddenDeviceIds) assert.ok(!serialized.includes(hiddenId));
  }
  const denied = [];
  for (const [name, reader, condition] of [
    ["subject", right, ""], ["query", left, "&q=E1"],
    ["parent", left, `&parentId=${state.leftAreaId}`], ["kind", left, "&kind=areas"]
  ]) {
    const body = await read(reader.context, origin, route + "&limit=1&cursor=" + encoded + condition, 409);
    assert.equal(body.code, "EQUIPMENT_SCOPE_CURSOR_CHANGED");
    for (const key of ["items", "directory", "nextCursor"]) assert.equal(key in body, false);
    denied.push(name);
  }
  const last = first.nextCursor.at(-1), tampered = first.nextCursor.slice(0, -1) + (last === "a" ? "b" : "a");
  const malformed = await read(left.context, origin, route + "&cursor=" + encodeURIComponent(tampered), 400);
  assert.equal(malformed.code, "EQUIPMENT_SCOPE_INVALID");
  state.catalogCursor = first.nextCursor;
  evidence.catalogPagination = {unauthorizedEquipment: state.hiddenDeviceIds.length,
    authorizedEquipment: expected, first, second, complete,
    rejectedCursorBindings: denied, tamperedCursorRejected: true};
  save();
  console.log("PASS: 120 earlier unauthorized directory records → two visible records paginate completely → subject/query/parent/kind cursors reject reuse");
}
async function verifyPublished(args) {
  const {context, origin, until} = args;
  const installed = await ready(args); evidence.firstInstallation = installed;
  await administration(args, {operation: "createRole", role: {roleId: "scope-read-role", name: "明确区域祖先只读",
    permissions: ["workspace.ops.enter", "equipment.read", "point.read", "history.read"], delegablePermissions: [], enabled: true}},
  "roles", "roleId", "scope-read-role");
  const left = await loginReader(args, "left", state.leftAreaId);
  const right = await loginReader(args, "right", state.rightAreaId);
  await ready(args); // all IAM/password changes precede the stored subscription
  await verifyCatalogPages(args, left, right);
  const catalog = await read(left.context, origin, `/api/v2/equipment/catalog?projectId=${projectId}&parentId=${state.leftAreaId}&limit=1`);
  assert.deepEqual(catalog.items.map(item => item.equipmentId), [state.deviceId, state.secondaryDeviceId].sort().slice(0, 1),
    "parent area matches nested child devices before authorized pagination");
  const reference = await read(right.context, origin, `/api/v2/equipment/detail?projectId=${projectId}&equipmentId=${state.referenceDeviceId}`);
  assert.equal(reference.directory.equipment[0].pointBindings.length, 0);
  const referenceJson = JSON.stringify(reference);
  const actualPointName = evidence.initialAssignments.assignments.find(item => item.pointId === pointId).name;
  assert.ok(actualPointName);
  for (const hidden of [pointId, actualPointName, "loop-node", "loop-channel", "loop-binding"])
    assert.ok(!referenceJson.includes(hidden), `a hidden slot cannot disclose the actual point identity/name/source: ${hidden}`);
  evidence.hiddenSlotProjection = {pointIdAbsent: true, actualPointNameAbsent: true, sourceIdentityAbsent: true};
  await read(right.context, origin, pointQuery, 403);
  const equipmentProjects = await read(right.context, origin, "/api/v1/runtime/catalog/projects?purpose=equipment&limit=1");
  assert.equal(equipmentProjects.projects[0].projectId, projectId, "a visible device is discoverable without an authorized point");
  await right.page.bringToFront(); await right.page.locator("#ops-tab-equipment").click();
  const rightPanel = right.page.locator("#equipment-runtime-root"), rightPicker = rightPanel.getByLabel("选择设备工程", {exact: true});
  await until(() => rightPicker.locator(`option[value="${projectId}"]`).count(), count => count === 1, "equipment-purpose picker works even when point discovery is empty");
  if (await rightPicker.inputValue() !== projectId) await rightPicker.selectOption(projectId);
  await until(() => rightPanel.getByRole("button").filter({hasText: "跨设备引用不扩大授权"}).count(), count => count === 1, "reference-only device appears in shipped runtime");
  await rightPanel.getByRole("button").filter({hasText: "跨设备引用不扩大授权"}).click();
  assert.ok(!(await rightPanel.locator(".pc-equipment-details").textContent()).includes(pointId));
  fs.mkdirSync(artifactDir(), {recursive: true}); await right.page.screenshot({path: path.join(artifactDir(), "reference-clipped.png")});
  evidence.equipmentOnlyProjects = equipmentProjects;
  await read(left.context, origin, `/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`, 403);
  await mutate(left.context, origin, "/api/v2/equipment/point-assignments", {
    schemaVersion: 2, projectId, revisionId, operationId: "scope-narrow-write-denied",
    expectedRevisionRowVersion: evidence.initialAssignments.revisionRowVersion,
    changes: [{pointId, ownerType: "equipment", ownerId: state.deviceId,
      expectedRowVersion: evidence.initialAssignments.assignments.find(item => item.pointId === pointId).rowVersion}]
  }, "put", 403);
  await read(left.context, origin, pointQuery);
  const historical = await until(async () => {
    const response = await left.context.request.get(origin + historyQuery);
    return response.status() === 200 ? response.json() : {};
  }, result => result.samples?.some(item => item.configRevision === revisionId || item.event?.effectiveConfigRevision === revisionId
    || item.event?.provenance?.effectiveConfigRevision === revisionId), "ancestor reader receives retained first-revision SOE history", 20000);
  evidence.authorizedHistory = historical;
  await showAuthorizedDevicePoint(left, args);
  fs.mkdirSync(artifactDir(), {recursive: true}); await left.page.screenshot({path: path.join(artifactDir(), "ancestor-read.png")});
  await openPointSetProbe(left, args);
  evidence.referenceProjection = reference; evidence.ancestorCatalog = catalog; save();
  const primaryRevalidation = args.page.getByRole("button", {name: "重新核验并读取", exact: true});
  if (await primaryRevalidation.isVisible()) {
    await args.page.bringToFront(); await primaryRevalidation.click();
    await args.page.locator("#ops-tab-realtime").waitFor();
  }
  console.log("PASS: real ancestor-only Chrome login → filtered nested-area device/point/history → cross-device slot grants no point access");
}

async function prepareReplacement(args) {
  const {context, origin} = args, revision = "loop-revision-2";
  const snapshot = await directory(context, origin, revision), model = structuredClone(snapshot.directory);
  const device = model.equipment.find(item => item.equipmentId === state.deviceId);
  assert.equal(device.areaId, "scope-area-child"); device.areaId = state.rightAreaId;
  await saveDirectory(context, origin, revision, snapshot, model, "scope-directory-move");
  const current = await assignments(context, origin, revision);
  assert.equal(current.assignments.find(item => item.pointId === pointId).ownerId, state.deviceId,
    "draft inheritance preserves the primary owner despite reference slots");
  const added = current.assignments.find(item => item.pointId === "loop-point-2"); assert.ok(added);
  await mutate(context, origin, "/api/v2/equipment/point-assignments", {schemaVersion: 2, projectId,
    revisionId: revision, operationId: "scope-assignment-second-point", expectedRevisionRowVersion: current.revisionRowVersion,
    changes: [{pointId: added.pointId, ownerType: "equipment", ownerId: state.referenceDeviceId,
      expectedRowVersion: added.rowVersion}]}, "put");
  await preparePublication(args, revision, "replacement-failed");
}
async function verifyChangedCursor({origin}, {afterRestart = false} = {}) {
  assert.ok(state.catalogCursor, "second publication has a current-process cursor baseline");
  const left = state.readers.find(reader => reader.side === "left");
  const expectedStatus = afterRestart ? 400 : 409;
  const expectedCode = afterRestart ? "EQUIPMENT_SCOPE_INVALID" : "EQUIPMENT_SCOPE_CURSOR_CHANGED";
  const body = await read(left.context, origin,
    `/api/v2/equipment/catalog?projectId=${projectId}&limit=1&cursor=${encodeURIComponent(state.catalogCursor)}`,
    expectedStatus);
  assert.equal(body.code, expectedCode);
  for (const key of ["items", "directory", "nextCursor"]) assert.equal(key in body, false);
  evidence.catalogPagination.cursorInvalidations ||= [];
  evidence.catalogPagination.cursorInvalidations.push({afterRestart, status: expectedStatus,
    code: expectedCode, payloadAbsent: true});
  if (afterRestart) evidence.catalogPagination.processRestartCursorRejected = true;
  else evidence.catalogPagination.graphChangedCursorRejected = true;
  save();
}
async function verifyReplacement(args) {
  const {origin, until} = args;
  const installed = await ready(args); assert.equal(installed.revisionId, "loop-revision-2");
  assert.ok(BigInt(installed.scopeGraphVersion) > BigInt(evidence.firstInstallation.scopeGraphVersion));
  const left = state.readers.find(reader => reader.side === "left"), right = state.readers.find(reader => reader.side === "right");
  await until(() => left.page.evaluate(() => window.__equipmentScopeProbe.closed), value => value, "scope switch aborts existing real browser subscription");
  const before = await left.page.evaluate(() => window.__equipmentScopeProbe.messages.length);
  await read(left.context, origin, pointQuery, 403);
  const denied = await read(left.context, origin, historyQuery, 403);
  for (const key of ["samples", "series", "nextAfter", "scannedCount"]) assert.equal(key in denied, false);
  const remaining = await read(left.context, origin, `/api/v2/equipment/catalog?projectId=${projectId}&limit=1`);
  assert.deepEqual(remaining.items.map(item => item.equipmentId), [state.secondaryDeviceId]);
  assert.equal(remaining.nextCursor, "");
  const afterRestart = process.env.POWERCOMMSCADA_LOOP_RECONCILE === "1"
    || Boolean(process.env.POWERCOMMSCADA_SCOPE_COMMIT_FAULT);
  await verifyChangedCursor(args, {afterRestart});
  evidence.catalogPagination.remainingEquipment = remaining.items.map(item => item.equipmentId);
  await read(right.context, origin, pointQuery);
  const history = await read(right.context, origin, historyQuery); assert.ok(history.samples.some(sample => sample.event?.effectiveConfigRevision === revisionId),
    "new current owner authorizes retained history whose original revision was different");
  const retained = new Set(evidence.authorizedHistory.samples.map(sample => sample.event.eventId));
  assert.ok(history.samples.some(sample => retained.has(sample.event.eventId)), "the newly authorized reader receives an actual retained event, not only new-revision samples");
  await left.page.bringToFront();
  await until(() => left.page.locator('#data-browser-root [data-current="true"]').count(), count => count === 0, "old displayed authority is cleared after scope loss", 20000);
  assert.equal(await left.page.evaluate(() => window.__equipmentScopeProbe.messages.length), before);
  await left.page.screenshot({path: path.join(artifactDir(), "scope-loss.png")});
  evidence.secondInstallation = installed; evidence.movedHistoryDenied = denied;
  evidence.newAncestorHistory = history; evidence.oldSubscription = {closed: true, messagesAfterClosure: 0}; save();
  console.log("PASS: confirmed cross-area publication → old ancestor HTTP/history and old signed cursor denied → native browser WS aborted → new ancestor reads old history");
}
async function run(name, action, args) {
  try { return await action(args); }
  catch (error) {
    evidence.failedStage = name; evidence.error = error.message; save();
    if (args.page) await args.page.screenshot({path: path.join(artifactDir(), `${name}-primary-failure.png`)}).catch(() => {});
    for (const reader of state.readers) await reader.page.screenshot({path: path.join(artifactDir(), `${name}-${reader.side}-failure.png`)}).catch(() => {});
    throw error;
  }
}
module.exports = {
  createDraft: args => run("draft", createDraft, args),
  preparePublication: (args, revision, label) => run(`plan-${label}`, () => preparePublication(args, revision, label), args),
  verifyPublished: args => run("published", verifyPublished, args),
  prepareReplacement: args => run("replacement-draft", prepareReplacement, args),
  verifyChangedCursor: (args, options) => run(options?.afterRestart ? "cursor-after-restart" : "cursor-graph-change",
    () => verifyChangedCursor(args, options), args),
  verifyReplacement: args => run("replacement", verifyReplacement, args)
};
