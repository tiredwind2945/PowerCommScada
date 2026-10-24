"use strict";

// Disposable MySQL + formal SCADA/Forward processes + loopback IEC104 only.
// The command mapping updates IOA 1001; independent feedback is IOA 1002 and
// only changes when this test explicitly asks the simulator to emit a sample.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {randomUUID} = require("node:crypto");
const {setTimeout: delay} = require("node:timers/promises");
const presentation = import("../../web/features/control/presentation.mjs");

const projectId = "default-project", revisionId = "loop-revision";
const pointId = "loop-point", feedbackId = "loop-feedback";
const feedback = {pointId: feedbackId, bindingId: "feedback-binding",
  sourceGeneration: "1", expectedValue: true, timeoutMillis: 5000};
const evidence = {mode: "protocol-feedback", scope: "manual-single-command"};

const artifactDir = () => process.env.POWERCOMMSCADA_CONTROL_ARTIFACT_DIR
  || "/tmp/powercommscada-batch2-protocol-feedback-browser";
function saveEvidence() {
  const filename = process.env.POWERCOMMSCADA_CONTROL_ARTIFACT;
  if (!filename) return;
  fs.mkdirSync(path.dirname(filename), {recursive: true});
  fs.writeFileSync(filename, JSON.stringify(evidence, null, 2) + "\n");
}
function assertSafeView(command) {
  assert.equal(command.target.executionMode, "protocol");
  assert.equal(command.target.action, "start");
  assert.equal(command.target.protocolControl.close, true);
  assert.equal(command.target.equipmentId, evidence.equipmentId);
  assert.deepEqual(command.target.feedback, feedback);
  assert.equal(Object.hasOwn(command.actor, "sessionId"), false);
  assert.equal(Object.hasOwn(command.approver, "sessionId"), false);
  assert.ok(Array.isArray(command.availableActions));
  assert.notEqual(command.status, "feedback_verified", "point match is not proof of a physical action");
}
async function readCommand(context, origin, commandId) {
  const response = await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}&commandId=${commandId}`);
  assert.equal(response.status(), 200, await response.text());
  const body = await response.json();
  assert.equal(body.commands.length, 1);
  assertSafeView(body.commands[0]);
  return body.commands[0];
}
async function readPoint(context, origin, id) {
  const response = await context.request.get(`${origin}/api/v1/realtime/points/latest?projectId=${projectId}&nodeId=loop-node&pointId=${id}`);
  assert.equal(response.status(), 200, await response.text());
  return response.json();
}
function assertNotDispatched(command, payload) {
  assert.equal(command.commandId, payload.commandId);
  assert.equal(command.idempotencyKey, payload.idempotencyKey);
  assert.equal(command.deadline, payload.deadline);
  assert.equal(command.target.targetId, payload.targetId);
  assert.deepEqual(command.parameter, payload.parameter);
  assert.equal(command.executionGeneration, "0", "a busy target never commits a send intent");
  assert.equal(Object.hasOwn(command, "feedbackEvidence"), false, "busy dispatch rollback does not persist a feedback baseline");
}
function assertReadyNotDispatched(command, payload) {
  assertNotDispatched(command, payload);
  assert.equal(command.status, "ready");
  assert.equal(command.rowVersion, "1");
  assert.equal(command.reasonCode, "");
}
async function assertUnknownBlocksAnotherRequest(context, origin, original) {
  const me = await (await context.request.get(`${origin}/api/v1/auth/me`)).json();
  const commandId = original?.payload.commandId || randomUUID();
  const payload = original?.payload || {schemaVersion: 1, projectId, commandId, idempotencyKey: commandId,
    targetId: evidence.targetId, parameter: {type: "none", value: ""},
    configRevision: revisionId, sourceGeneration: "1", deadline: new Date(Date.now() + 120000).toISOString()};
  const beforeReplay = original ? await readCommand(context, origin, commandId) : null;
  const response = await context.request.post(`${origin}/api/v1/control/commands`, {
    headers: {Origin: origin, "X-CSRF-Token": me.csrfToken},
    data: payload
  });
  const body = await response.json();
  const command = await readCommand(context, origin, commandId);
  if (response.status() === 409) {
    assert.equal(body.code, "CONTROL_TARGET_BUSY", "unknown command retains the target lock");
    // HTTP request acceptance is durable before the dispatch transaction checks
    // the busy physical binding. Only that send-intent transaction rolls back.
    assertReadyNotDispatched(command, payload);
  } else {
    assert.ok(original && Date.now() >= Date.parse(payload.deadline), "only expiry may replace the replay's busy rejection");
    assert.equal(response.status(), 200, JSON.stringify(body));
    assertNotDispatched(command, payload);
    assert.equal(command.status, "expired");
    assert.equal(command.rowVersion, "2");
    const expectedReason = beforeReplay.status === "expired" ? "CONTROL_RESTART_EXPIRED" : "CONTROL_EXPIRED";
    assert.equal(command.reasonCode, expectedReason);
    assert.equal(body.command.commandId, commandId);
    assert.equal(body.command.status, "expired");
    assert.equal(body.command.reasonCode, expectedReason);
  }
  if (original) {
    assert.equal(command.requestSha256, original.command.requestSha256);
    assert.equal(command.createdAt, original.command.createdAt);
    assertNotDispatched(beforeReplay, payload);
    if (beforeReplay.status === "ready") assertReadyNotDispatched(beforeReplay, payload);
    else {
      assert.ok(Date.now() >= Date.parse(payload.deadline));
      assert.equal(beforeReplay.status, "expired");
      assert.equal(beforeReplay.reasonCode, "CONTROL_RESTART_EXPIRED");
      assert.equal(beforeReplay.rowVersion, "2");
    }
  }
  return {status: response.status(), payload, body, beforeReplay, command};
}
async function assertThreeCommands(context, origin, expected) {
  const response = await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}`);
  assert.equal(response.status(), 200);
  const commands = (await response.json()).commands;
  assert.equal(commands.length, 3, "two sent commands plus the single accepted but busy Ready request");
  assert.deepEqual(commands.map(command => command.commandId).sort(), expected.map(command => command.commandId).sort());
  for (const command of commands) {
    assertSafeView(command);
    const previous = expected.find(item => item.commandId === command.commandId);
    for (const key of ["status", "reasonCode", "executionGeneration", "rowVersion", "requestSha256"])
      assert.equal(command[key], previous[key]);
    assert.deepEqual(command.feedbackEvidence, previous.feedbackEvidence);
  }
  return commands;
}
function assertWire(frames) {
  assert.equal(frames.length, 4, "two commands each select then execute; feedback polling must send no commands");
  frames.forEach((item, index) => {
    assert.equal(item.type, 45);
    assert.equal(item.ioa, 500);
    const frame = Buffer.from(item.frame, "hex");
    assert.equal(frame.length, 16);
    assert.equal(frame[6], 45);
    assert.equal(frame[8] & 0x3f, 6, "command cause is activation");
    assert.equal(frame.readUInt16LE(10), 1, "configured IEC104 common address");
    assert.equal(frame.readUIntLE(12, 3), 500, "configured command IOA");
    assert.equal(frame[15] & 0x80, index % 2 === 0 ? 0x80 : 0, "select precedes each execute");
    assert.equal(frame[15] & 1, 1, "configured fan-start command level");
  });
}

async function createDraft({page, context, origin, clickApi, until}) {
  assert.equal(process.env.POWERCOMMSCADA_CONTROL_PROTOCOL, "1");
  assert.notEqual(process.env.POWERCOMMSCADA_AUTOMATIC_SCENES, "1");
  const equipment = await require("./equipment_scenario.cjs").createDraft({page, context, origin, clickApi, until});
  evidence.equipmentId = equipment.equipmentId;

  const me = await (await context.request.get(`${origin}/api/v1/auth/me`)).json();
  const headers = {Origin: origin, "X-CSRF-Token": me.csrfToken};
  const points = await (await context.request.get(`${origin}/api/v1/draft-points/list?projectId=${projectId}&revisionId=${revisionId}`)).json();
  const created = await context.request.post(`${origin}/api/v1/draft-points`, {
    headers, data: {schemaVersion: "1", projectId, revisionId, pointId: feedbackId,
      type: "single_point", name: "独立运行反馈", unit: "",
      expectedRevisionRowVersion: points.revisionRowVersion,
      iec104Inputs: [{bindingId: feedback.bindingId, channelId: "loop-channel", ioa: 1002, typeId: 1, enabled: true}],
      historyPolicy: null}
  });
  assert.equal(created.status(), 201, await created.text());
  evidence.feedbackPoint = await created.json();
  const directoryResponse = await context.request.get(`${origin}/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(directoryResponse.status(), 200);
  const directory = await directoryResponse.json();
  const targetEquipment = directory.directory.equipment.find(item => item.equipmentId === equipment.equipmentId);
  targetEquipment.name = "B2隔离通风机";
  targetEquipment.code = "B2-FAN";
  targetEquipment.category = "fan";
  targetEquipment.slots.push({slotId: "feedback-slot", name: "运行反馈", allowedPointTypes: ["single_point"], unit: "", required: true});
  targetEquipment.pointBindings.push({bindingId: "feedback-equipment-binding", slotId: "feedback-slot", pointId: feedbackId});
  const bound = await context.request.put(`${origin}/api/v1/equipment/draft`, {
    headers, data: {schemaVersion: 1, projectId, revisionId, operationId: randomUUID(),
      expectedRevisionRowVersion: directory.revisionRowVersion, expectedDirectoryRowVersion: directory.rowVersion,
      directory: directory.directory}
  });
  assert.equal(bound.status(), 200, await bound.text());
  evidence.equipmentBinding = await bound.json();

  await page.locator("#engineering-nav-control").click();
  const panel = page.locator("#control-management-root");
  await until(() => panel.getByRole("button", {name: "新增目标", exact: true}).isEnabled(), value => value,
    "manual protocol feedback target editor loads");
  const before = await context.request.get(`${origin}/api/v1/control/targets?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(before.status(), 200);
  evidence.draftBefore = await before.json();
  assert.equal(evidence.draftBefore.targetSet.targets.length, 0);
  await panel.getByRole("button", {name: "新增目标", exact: true}).click();
  await panel.getByRole("button", {name: "读取设备目录", exact: true}).click();
  const picker = panel.getByLabel(/^选择设备/);
  await until(() => picker.locator("option").count(), count => count > 1, "same-revision equipment is available");
  await picker.selectOption(equipment.equipmentId);
  await panel.getByLabel(/^设备关联点/).selectOption(pointId);
  await panel.getByLabel(/^执行方式/).selectOption("protocol");
  await panel.getByLabel("命令通道 ID", {exact: true}).fill("loop-channel");
  await panel.getByLabel("公共地址", {exact: true}).fill("1");
  await panel.getByLabel("命令 IOA", {exact: true}).fill("500");
  await panel.getByLabel(/^动作电平/).selectOption("true");
  await panel.getByLabel(/^允许动作/).selectOption("start");
  for (const [label, value] of Object.entries({"负责节点 ID": "loop-node", "逻辑点 ID": pointId,
    "目标绑定 ID": "loop-binding", "来源代次": "1"})) await panel.getByLabel(label, {exact: true}).fill(value);
  await panel.getByLabel("等待独立反馈", {exact: true}).check();
  for (const [label, value] of Object.entries({"反馈逻辑点 ID": feedbackId,
    "反馈来源绑定 ID": feedback.bindingId, "反馈来源代次": feedback.sourceGeneration,
    "核验时限（毫秒）": String(feedback.timeoutMillis)})) await panel.getByLabel(label, {exact: true}).fill(value);
  await panel.getByLabel(/^预期反馈/).selectOption("true");
  await panel.getByLabel("要求另一身份审批", {exact: true}).uncheck();
  await panel.getByLabel("工程发布后启用此目标", {exact: true}).check();
  const sending = page.waitForRequest(request => new URL(request.url()).pathname === "/api/v1/control/targets" && request.method() === "PUT");
  void sending.catch(() => {});
  const stored = await clickApi('#control-management-root button:text-is("保存目标草稿")', "/api/v1/control/targets", "PUT");
  evidence.saveRequest = (await sending).postDataJSON();
  evidence.draftAfter = stored;
  assert.equal(stored.targetSet.targets.length, 1);
  const target = stored.targetSet.targets[0];
  evidence.targetId = target.targetId;
  assert.equal(target.equipmentId, equipment.equipmentId);
  assert.equal(target.executionMode, "protocol");
  assert.equal(target.enabled, true);
  assert.equal(target.approvalRequired, false);
  assert.equal(target.action, "start");
  assert.equal(target.protocolControl.close, true);
  assert.deepEqual(target.feedback, feedback);
  const receipt = await context.request.get(`${origin}/api/v1/control/target-operations?projectId=${projectId}&operationId=${evidence.saveRequest.operationId}`);
  assert.equal(receipt.status(), 200);
  evidence.saveReceipt = await receipt.json();
  assert.deepEqual(evidence.saveReceipt.targetSet, stored.targetSet);
  assert.equal((await context.request.get(`${origin}/api/v1/control/published-targets?projectId=${projectId}`)).status(), 404,
    "saving feedback target draft does not activate it");
  const commands = await context.request.get(`${origin}/api/v1/control/commands?projectId=${projectId}`);
  assert.equal(commands.status(), 200);
  assert.equal((await commands.json()).commands.length, 0, "draft editing creates no command");
  await until(() => panel.getByRole("button", {name: "保存目标草稿", exact: true}).isEnabled(), enabled => !enabled,
    "manual protocol feedback draft save is complete");
  fs.mkdirSync(artifactDir(), {recursive: true});
  await panel.getByRole("heading", {name: "控制目标", exact: true}).scrollIntoViewIfNeeded();
  await page.screenshot({path: path.join(artifactDir(), "editor.png"), fullPage: false});
  saveEvidence();
}

async function verifyPublished({page, context, origin, clickApi, until, control}) {
  const {reasonLabels, commandStatusLabel} = await presentation;
  const {actionLabels} = await import("../../web/features/control/model.mjs");
  const published = await until(async () => {
    const response = await context.request.get(`${origin}/api/v1/control/published-targets?projectId=${projectId}`);
    assert.equal(response.status(), 200);
    return response.json();
  }, body => body.runtime.some(item => item.targetId === evidence.targetId && item.current),
  "published manual protocol target accepts independent feedback monitoring", 20000);
  evidence.published = published;
  assert.equal(published.schemaVersion, 3, "envelope v3 explicitly enables protocol feedback");
  assert.equal(published.enabled, true);
  assert.equal(published.simulationOnly, false);
  assert.equal(published.targetSet.revisionId, revisionId);
  assert.deepEqual(published.targetSet.targets[0].feedback, feedback);
  assert.ok(published.runtime[0].availableActions.includes("control.request"));

  await control("update", {value: false});
  evidence.initialSource = await until(() => readPoint(context, origin, pointId),
    state => state.availability === "current" && state.point?.value.value === false,
    "trusted source observation before the isolated fan-start request");
  await control("update", {ioa: 1002, value: true});
  evidence.oldFeedback = await until(() => readPoint(context, origin, feedbackId),
    state => state.availability === "current" && state.point?.value.value === true,
    "independent true is already present before the control request");
  await page.locator("#ops-tab-control").click();
  const panel = page.locator("#control-runtime-root");
  await panel.getByLabel("控制工程 ID", {exact: true}).fill(projectId);
  await panel.getByRole("button", {name: "读取工程", exact: true}).click();
  await until(() => panel.locator(".pc-control-target-list button").filter({hasText: evidence.targetId}).count(),
    count => count === 1, "published manual protocol feedback target appears");
  await panel.locator(".pc-control-target-list button").filter({hasText: evidence.targetId}).click();

  async function request() {
    const prepare = panel.getByRole("button", {name: `核对并申请协议${actionLabels.start}`, exact: true});
    await until(() => prepare.isEnabled(), enabled => enabled, "manual protocol feedback request is authorized");
    await prepare.click();
    const dialog = panel.getByRole("dialog", {name: "确认发送协议控制", exact: true});
    await dialog.waitFor();
    const text = await dialog.textContent();
    assert.ok(text.includes(feedbackId) && text.includes("将发送设备命令"));
    const sending = page.waitForRequest(item => new URL(item.url()).pathname === "/api/v1/control/commands" && item.method() === "POST");
    void sending.catch(() => {});
    const result = await clickApi('#control-runtime-root button:text-is("确认申请")', "/api/v1/control/commands", "POST");
    const payload = (await sending).postDataJSON();
    assertSafeView(result.command);
    assert.equal(result.command.target.targetId, evidence.targetId);
    return {payload, response: result, commandId: result.command.commandId};
  }
  async function query(commandId) {
    await panel.getByLabel("查询控制命令 ID", {exact: true}).fill(commandId);
    await clickApi('#control-runtime-root button:text-is("查询命令")', "/api/v1/control/commands", "GET");
  }

  evidence.first = await request();
  const firstId = evidence.first.commandId;
  evidence.pending = await until(() => readCommand(context, origin, firstId),
    command => command.reasonCode === "CONTROL_FEEDBACK_PENDING", "real protocol completion waits for independent feedback", 10000);
  assert.equal(evidence.pending.status, "sent");
  assert.ok(evidence.pending.feedbackEvidence.protocolCompletedAt);
  assert.deepEqual(evidence.pending.feedbackEvidence.sample, {});
  await delay(350);
  evidence.oldValueIgnored = await readCommand(context, origin, firstId);
  assert.equal(evidence.oldValueIgnored.status, "sent", "a pre-existing true cannot complete the command");
  assert.equal(evidence.oldValueIgnored.rowVersion, evidence.pending.rowVersion);
  assert.deepEqual(evidence.oldValueIgnored.feedbackEvidence.sample, {});
  await query(firstId);
  await until(() => panel.textContent(), text => text.includes(reasonLabels.CONTROL_FEEDBACK_PENDING)
    && text.includes(commandStatusLabel(evidence.pending)), "shipped UI shows pending feedback");
  await panel.locator(".pc-control-state").last().screenshot({path: path.join(artifactDir(), "pending.png")});

  await control("update", {ioa: 1002, value: false});
  await until(() => readPoint(context, origin, feedbackId), state => state.point?.value.value === false,
    "new independent false arrives before matching true");
  await control("update", {ioa: 1002, value: true});
  evidence.completed = await until(() => readCommand(context, origin, firstId),
    command => command.reasonCode === "CONTROL_PROTOCOL_FEEDBACK_MATCHED", "new authenticated live feedback is durably matched", 10000);
  assert.equal(evidence.completed.status, "protocol_completed");
  const sample = evidence.completed.feedbackEvidence.sample;
  assert.equal(sample.value, true);
  assert.ok(sample.sequence);
  assert.equal(sample.quality.validity, "good");
  assert.equal(sample.quality.freshness, "fresh");
  assert.equal(sample.quality.test, false);
  assert.equal(sample.quality.substituted, false);
  assert.ok(BigInt(sample.receivedSeconds) > BigInt(evidence.completed.feedbackEvidence.baselineSeconds)
    || sample.receivedSeconds === evidence.completed.feedbackEvidence.baselineSeconds
      && sample.receivedNanos > evidence.completed.feedbackEvidence.baselineNanos,
  "matched input advances beyond persisted feedback baseline");
  await query(firstId);
  await until(() => panel.textContent(), text => text.includes(reasonLabels.CONTROL_PROTOCOL_FEEDBACK_MATCHED) && text.includes(firstId),
    "shipped UI distinguishes protocol feedback from physical action proof");
  await panel.locator(".pc-control-state").last().screenshot({path: path.join(artifactDir(), "matched.png")});

  // Restore only the command source input. Feedback remains the same old true
  // throughout command two, so neither its prior sample nor polling may match.
  await control("update", {value: false});
  await until(() => readPoint(context, origin, pointId), state => state.availability === "current" && state.point?.value.value === false,
    "fresh command source before second isolated request");
  await panel.getByRole("button", {name: "刷新目标与命令", exact: true}).click();
  evidence.second = await request();
  const secondId = evidence.second.commandId;
  evidence.secondPending = await until(() => readCommand(context, origin, secondId),
    command => command.reasonCode === "CONTROL_FEEDBACK_PENDING", "second command awaits a new feedback sample", 10000);
  assert.equal(evidence.secondPending.status, "sent");
  evidence.timedOut = await until(() => readCommand(context, origin, secondId),
    command => command.reasonCode === "CONTROL_FEEDBACK_TIMEOUT", "feedback absence ends as unknown without retransmission", 12000);
  assert.equal(evidence.timedOut.status, "result_unknown");
  assert.deepEqual(evidence.timedOut.feedbackEvidence.sample, {});
  evidence.busyRejection = await assertUnknownBlocksAnotherRequest(context, origin);
  await query(secondId);
  await until(() => panel.textContent(), text => text.includes(reasonLabels.CONTROL_FEEDBACK_TIMEOUT), "shipped UI explains feedback timeout");
  await panel.locator(".pc-control-state").last().screenshot({path: path.join(artifactDir(), "timeout-unknown.png")});
  evidence.wire = (await control("status")).commandFrames;
  assertWire(evidence.wire);
  evidence.commandsBeforeRestart = await assertThreeCommands(context, origin,
    [evidence.completed, evidence.timedOut, evidence.busyRejection.command]);
  saveEvidence();
  console.log("PASS: manual IEC104 protocol feedback: published same-device binding, pending receipt, old true ignored, fresh false/true matched, absent feedback unknown, four exact select/execute frames");
}

async function verifyRetained({context, origin, control}) {
  evidence.afterRestart = [];
  for (const previous of [evidence.completed, evidence.timedOut]) {
    const command = await readCommand(context, origin, previous.commandId);
    assert.equal(command.status, previous.status);
    assert.equal(command.reasonCode, previous.reasonCode);
    assert.equal(command.requestSha256, previous.requestSha256);
    assert.equal(command.rowVersion, previous.rowVersion);
    assert.deepEqual(command.feedbackEvidence, previous.feedbackEvidence);
    evidence.afterRestart.push(command);
  }
  evidence.busyRejectionAfterRestart = await assertUnknownBlocksAnotherRequest(context, origin, evidence.busyRejection);
  evidence.commandsAfterRestart = await assertThreeCommands(context, origin,
    [evidence.completed, evidence.timedOut, evidence.busyRejectionAfterRestart.command]);
  assert.deepEqual((await control("status")).commandFrames, evidence.wire,
    "both process restarts and re-snapshot must not replay completed or unknown commands");
  saveEvidence();
  console.log("PASS: protocol feedback evidence and timeout unknown survive both service restarts without wire replay");
}

async function guarded(name, scenario, args) {
  try { return await scenario(args); }
  catch (error) {
    fs.mkdirSync(artifactDir(), {recursive: true});
    try { await args.page?.screenshot({path: path.join(artifactDir(), `${name}-failure.png`), fullPage: true}); } catch {}
    saveEvidence();
    throw error;
  }
}
module.exports = {
  createDraft: args => guarded("editor", createDraft, args),
  verifyPublished: args => guarded("runtime", verifyPublished, args),
  verifyRetained: args => guarded("restart", verifyRetained, args)
};
