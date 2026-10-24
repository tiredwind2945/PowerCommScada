"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const projectId = "default-project", revisionId = "loop-revision", pointId = "loop-point";
const destinationName = "中心转发浏览器UDP目标";
const evidence = {};
const artifactDir = () => process.env.POWERCOMMSCADA_FORWARDING_ARTIFACT_DIR || "/tmp/powercommscada-forwarding-browser";
function saveEvidence() {
  const filename = process.env.POWERCOMMSCADA_FORWARDING_ARTIFACT;
  if (!filename) return;
  fs.mkdirSync(path.dirname(filename), {recursive: true});
  fs.writeFileSync(filename, JSON.stringify(evidence, null, 2) + "\n");
}

async function createDraft({page, context, origin, clickApi, until, forwardingUdpPort}) {
  const udpPort = Number(forwardingUdpPort || process.env.POWERCOMMSCADA_LOOP_FORWARDING_UDP_PORT);
  assert.ok(Number.isInteger(udpPort) && udpPort > 0 && udpPort <= 65535, "isolated UDP receiver port is explicitly supplied by the fixture");
  await page.locator("#engineering-nav-forwarding").click();
  const panel = page.locator("#forwarding-management-root");
  await until(() => panel.getByRole("button", {name: "新建转发目标", exact: true}).isEnabled(), value => value, "center forwarding draft is authorized and loaded");
  const before = await context.request.get(`${origin}/api/v1/forwarding/draft?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(before.status(), 200); evidence.draftBefore = await before.json();
  await panel.getByRole("button", {name: "读取实际采集点表", exact: true}).click();
  await until(() => panel.getByRole("status").textContent(), value => value.includes("已读取冻结草稿来源"), "actual same-revision source points and channels are loaded");
  await panel.getByLabel("新目标协议", {exact: true}).selectOption("udpSender");
  await panel.getByRole("button", {name: "新建转发目标", exact: true}).click();
  await panel.getByLabel("目标名称", {exact: true}).fill(destinationName);
  await panel.getByLabel("执行节点", {exact: true}).selectOption("loop-node");
  await panel.getByLabel("远端 IP", {exact: true}).fill("127.0.0.1");
  await panel.getByLabel("远端端口", {exact: true}).fill(String(udpPort));
  await panel.getByLabel("启用草稿目标", {exact: true}).check();
  await panel.getByRole("button", {name: "2. 源点与输出地址", exact: true}).click();
  await panel.getByLabel("按点名或逻辑点 ID 查询", {exact: true}).fill(pointId);
  await clickApi('#forwarding-management-root button:text-is("查询源点")', "/api/v1/forwarding/sources", "GET");
  const source = panel.locator(".pc-forwarding-point").filter({hasText: pointId});
  assert.equal(await source.count(), 1);
  assert.ok((await source.textContent()).includes("单点状态"));
  await source.getByRole("button").click();
  await panel.getByLabel("UDP 输出键", {exact: true}).fill("center.forwarded.position");
  await panel.getByRole("button", {name: "3. 发送策略", exact: true}).click();
  await panel.getByLabel("发送方式", {exact: true}).selectOption("everyUpdate");
  await panel.getByRole("button", {name: "4. 检查与保存", exact: true}).click();
  const sending = page.waitForRequest(request => new URL(request.url()).pathname === "/api/v1/forwarding/draft" && request.method() === "PUT");
  void sending.catch(() => {});
  const response = page.waitForResponse(result => new URL(result.url()).pathname === "/api/v1/forwarding/draft" && result.request().method() === "PUT");
  void response.catch(() => {});
  await panel.getByRole("button", {name: "保存转发草稿", exact: true}).first().click();
  const save = await response;
  assert.equal(save.status(), 200, await save.text());
  const receipt = await save.json();
  evidence.saveRequest = (await sending).postDataJSON(); evidence.saveReceipt = receipt;
  assert.equal(receipt.projectId, projectId); assert.equal(receipt.revisionId, revisionId);
  assert.match(receipt.operationId, /^operation-/); assert.match(receipt.contentSha256, /^[0-9a-f]{64}$/);
  await until(() => panel.getByRole("status").textContent(), value => value.includes("已保存"), "forwarding save receipt is confirmed and current draft reloaded");
  const stored = await context.request.get(`${origin}/api/v1/forwarding/draft?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(stored.status(), 200); evidence.draftAfter = await stored.json();
  const destination = evidence.draftAfter.configuration.destinations.find(item => item.name === destinationName);
  assert.ok(destination); assert.equal(destination.nodeId, "loop-node"); assert.equal(destination.protocol, "udpSender"); assert.equal(destination.enabled, true);
  assert.equal(destination.udpSender.remoteAddress, "127.0.0.1"); assert.equal(destination.udpSender.remotePort, udpPort);
  assert.equal(destination.sendPolicy.durable, false);
  const mapping = evidence.draftAfter.configuration.mappings.find(item => item.destinationId === destination.destinationId);
  assert.ok(mapping); assert.equal(mapping.sourcePointId, pointId); assert.equal(mapping.expectedPointType, "single_point"); assert.equal(mapping.udpAddress.key, "center.forwarded.position");
  const sources = await context.request.get(`${origin}/api/v1/forwarding/sources?projectId=${projectId}&revisionId=${revisionId}&limit=128&nodeId=loop-node`);
  assert.equal(sources.status(), 200); evidence.sourcesAfter = await sources.json();
  assert.equal(evidence.sourcesAfter.revisionRowVersion, evidence.draftAfter.revisionRowVersion);
  assert.ok(evidence.sourcesAfter.nodes.some(node => node.nodeId === "loop-node"));
  assert.ok(evidence.sourcesAfter.points.some(point => point.pointId === pointId && point.sourceStatus === "active" && point.sources.filter(source => source.enabled).length === 1));
  const operation = await context.request.get(`${origin}/api/v1/forwarding/operations?projectId=${projectId}&operationId=${receipt.operationId}`);
  assert.equal(operation.status(), 200); evidence.operationReceipt = await operation.json();
  assert.equal(evidence.operationReceipt.contentSha256, receipt.contentSha256);
  const unpublished = await context.request.get(`${origin}/api/v1/forwarding/published?projectId=${projectId}`);
  assert.equal(unpublished.status(), 404, "saving output draft does not activate an engineering revision or send data");
  evidence.publishedBefore = {status: unpublished.status(), body: await unpublished.json()};
  saveEvidence(); fs.mkdirSync(artifactDir(), {recursive: true});
  await panel.getByRole("heading", {name: "中心转发配置", exact: true}).scrollIntoViewIfNeeded();
  await page.screenshot({path: path.join(artifactDir(), "editor-check.png"), fullPage: false});
  return {destinationId: destination.destinationId, mappingId: mapping.mappingId, operationId: receipt.operationId, udpPort};
}

async function verifyPublished({page, context, origin}) {
  const response = await context.request.get(`${origin}/api/v1/forwarding/published?projectId=${projectId}`);
  assert.equal(response.status(), 200); evidence.publishedAfter = await response.json();
  assert.equal(evidence.publishedAfter.revisionId, revisionId);
  const destination = evidence.publishedAfter.configuration.destinations.find(item => item.name === destinationName);
  assert.ok(destination); assert.equal(destination.enabled, true); assert.equal(destination.nodeId, "loop-node");
  const mapping = evidence.publishedAfter.configuration.mappings.find(item => item.destinationId === destination.destinationId);
  assert.ok(mapping); assert.equal(mapping.sourcePointId, pointId); assert.equal(mapping.enabled, true);
  saveEvidence();
}

async function captureFailure(name, scenario, args) {
  try { return await scenario(args); }
  catch (error) {
    fs.mkdirSync(artifactDir(), {recursive: true});
    try { await args.page.screenshot({path: path.join(artifactDir(), `${name}-failure.png`), fullPage: true}); } catch {}
    saveEvidence(); throw error;
  }
}
module.exports = {createDraft: args => captureFailure("editor", createDraft, args), verifyPublished: args => captureFailure("published", verifyPublished, args)};
