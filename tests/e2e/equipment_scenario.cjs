"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const projectId = "default-project", revisionId = "loop-revision", pointId = "loop-point";
const equipmentName = "E1浏览器设备";
const evidence = {};
function saveEvidence() {
  const filename = process.env.POWERCOMMSCADA_EQUIPMENT_ARTIFACT;
  if (!filename) return;
  fs.mkdirSync(path.dirname(filename), {recursive:true});
  fs.writeFileSync(filename, JSON.stringify(evidence, null, 2) + "\n");
}
const artifactDir = () => process.env.POWERCOMMSCADA_EQUIPMENT_ARTIFACT_DIR || "/tmp/powercommscada-equipment-browser";

async function createDraft({page,context,origin,clickApi,until}) {
  await page.locator("#engineering-nav-equipment").click();
  const panel = page.locator("#equipment-management-root");
  await until(() => panel.getByRole("button", {name:"新建站点",exact:true}).isEnabled(), value => value, "equipment draft directory is authorized and loaded");
  const initial = await context.request.get(`${origin}/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(initial.status(), 200);
  evidence.draftBefore = await initial.json();
  await panel.getByRole("button", {name:"新建站点",exact:true}).click();
  await panel.getByRole("heading", {name:"站点详情",exact:true}).waitFor();
  let fields = panel.locator(".pc-equipment-details > .pc-equipment-fields");
  await fields.getByLabel("名称", {exact:true}).fill("E1示范站");
  await fields.getByLabel("编码", {exact:true}).fill("E1-STATION");
  await panel.getByRole("button", {name:"新建区域",exact:true}).click();
  await panel.getByRole("heading", {name:"区域详情",exact:true}).waitFor();
  await fields.getByLabel("名称", {exact:true}).fill("E1设备间隔");
  await fields.getByLabel("编码", {exact:true}).fill("E1-BAY");
  await fields.getByLabel("区域类型", {exact:true}).selectOption("bay");
  await panel.getByRole("button", {name:"新建设备",exact:true}).click();
  await panel.getByRole("heading", {name:"设备详情",exact:true}).waitFor();
  await fields.getByLabel("名称", {exact:true}).fill(equipmentName);
  await fields.getByLabel("编码", {exact:true}).fill("E1-QF");
  await fields.getByLabel("类别标识", {exact:true}).fill("breaker");
  const values = [
    {name:"额定电流",type:"decimal",value:"9007199254740993.50",unit:"A"},
    {name:"操作次数",type:"int64",value:"9223372036854775807",unit:"次"},
    {name:"静态标志",type:"bool",value:"false",unit:""}
  ];
  for (const item of values) {
    await panel.getByRole("button", {name:"添加属性",exact:true}).click();
    const card = panel.locator(".pc-equipment-card").last();
    await card.getByLabel("名称", {exact:true}).fill(item.name);
    await card.getByLabel("类型", {exact:true}).selectOption(item.type);
    await card.getByLabel("单位", {exact:true}).fill(item.unit);
    await card.getByLabel("必填", {exact:true}).check();
    const input = card.getByLabel(`${item.name}的值`, {exact:true});
    if (item.type === "bool") await input.selectOption(item.value);
    else await input.fill(item.value);
  }
  await panel.getByRole("button", {name:"添加点位槽",exact:true}).click();
  const slot = panel.locator(".pc-equipment-card").last();
  await slot.getByLabel("槽名称", {exact:true}).fill("位置");
  await slot.getByLabel("必填", {exact:true}).check();
  const pointPage = await clickApi('#equipment-management-root button:text-is("读取草稿点表")', "/api/v1/draft-points/list", "GET");
  assert.equal(pointPage.projectId, projectId);
  assert.equal(pointPage.revisionId, revisionId);
  assert.ok(pointPage.points.some(point => point.pointId === pointId && point.type === "single_point"));
  await slot.getByLabel("绑定逻辑点", {exact:true}).selectOption(pointId);
  await fields.getByLabel("组态状态", {exact:true}).selectOption("ready");
  const sending = page.waitForRequest(request => new URL(request.url()).pathname === "/api/v1/equipment/draft" && request.method() === "PUT");
  void sending.catch(() => {});
  const receipt = await clickApi('#equipment-management-root button:text-is("保存设备草稿")', "/api/v1/equipment/draft", "PUT");
  evidence.saveRequest = (await sending).postDataJSON();
  evidence.saveReceipt = receipt;
  assert.equal(receipt.projectId, projectId);
  assert.equal(receipt.revisionId, revisionId);
  assert.match(receipt.operationId, /^operation-/);
  assert.match(receipt.contentSha256, /^[0-9a-f]{64}$/);
  await until(() => panel.getByRole("status").first().textContent(), value => value.includes("已保存"), "equipment save receipt confirmed and directory reloaded");
  const stored = await context.request.get(`${origin}/api/v1/equipment/draft?projectId=${projectId}&revisionId=${revisionId}`);
  assert.equal(stored.status(), 200);
  const body = await stored.json(), equipment = body.directory.equipment.find(item => item.code === "E1-QF");
  evidence.draftAfter = body;
  assert.ok(equipment);
  assert.equal(equipment.name, equipmentName);
  assert.equal(equipment.configurationStatus, "ready");
  assert.equal(equipment.pointBindings.length, 1);
  assert.equal(equipment.pointBindings[0].pointId, pointId);
  assert.equal(equipment.attributeValues[0].value, values[0].value);
  assert.equal(equipment.attributeValues[1].value, values[1].value);
  assert.equal(equipment.attributeValues[2].value, false);
  assert.equal(equipment.areaId, body.directory.areas.find(item => item.code === "E1-BAY").areaId);
  assert.equal(equipment.stationId, body.directory.stations.find(item => item.code === "E1-STATION").stationId);
  const operation = await context.request.get(`${origin}/api/v1/equipment/operations?projectId=${projectId}&operationId=${receipt.operationId}`);
  assert.equal(operation.status(), 200);
  evidence.operationReceipt = await operation.json();
  assert.equal(evidence.operationReceipt.contentSha256, receipt.contentSha256);
  const unpublished = await context.request.get(`${origin}/api/v1/equipment/published?projectId=${projectId}`);
  assert.equal(unpublished.status(), 403, "saving draft leaves the trusted runtime equipment scope closed");
  evidence.publishedBefore = {status:unpublished.status(),body:await unpublished.json()};
  assert.equal("directory" in evidence.publishedBefore.body, false);
  saveEvidence();
  fs.mkdirSync(artifactDir(), {recursive:true});
  // The engineering host scrolls .eg-config-main. Element screenshots of a
  // tall descendant include unpainted clipped space; capture visible frames.
  await panel.getByRole("heading", {name:"站点与设备",exact:true}).scrollIntoViewIfNeeded();
  await page.screenshot({path:path.join(artifactDir(), "editor.png"),fullPage:false});
  await panel.locator(".pc-equipment-card").first().scrollIntoViewIfNeeded();
  await page.screenshot({path:path.join(artifactDir(), "editor-attributes.png"),fullPage:false});
  await slot.scrollIntoViewIfNeeded();
  await page.screenshot({path:path.join(artifactDir(), "editor-slots.png"),fullPage:false});
  return {equipmentId:equipment.equipmentId,operationId:receipt.operationId};
}

async function verifyPublished({page,context,origin,until}) {
  const response = await context.request.get(`${origin}/api/v1/equipment/published?projectId=${projectId}`);
  assert.equal(response.status(), 200);
  const body = await response.json(), equipment = body.directory.equipment.find(item => item.code === "E1-QF");
  evidence.publishedAfter = body;
  saveEvidence();
  assert.equal(body.revisionId, revisionId, "runtime equipment follows the published engineering revision");
  assert.ok(equipment);
  assert.equal(equipment.pointBindings[0].pointId, pointId);
  await page.locator("#ops-tab-equipment").click();
  const panel = page.locator("#equipment-runtime-root"), picker = panel.getByLabel("选择设备工程", {exact:true});
  await until(() => picker.locator(`option[value="${projectId}"]`).count(), value => value === 1, "equipment runtime has an authorized project picker");
  if (await picker.inputValue() !== projectId) await picker.selectOption(projectId);
  await until(() => panel.getByRole("button").filter({hasText:equipmentName}).count(), value => value === 1, "published manual equipment appears");
  await panel.getByRole("button").filter({hasText:equipmentName}).click();
  assert.ok((await panel.locator(".pc-equipment-details").textContent()).includes("9007199254740993.50"));
  assert.ok((await panel.locator(".pc-equipment-details").textContent()).includes("9223372036854775807"));
  assert.ok((await panel.locator(".pc-equipment-details").textContent()).includes("假"));
  assert.ok((await panel.locator(".pc-equipment-details").textContent()).includes(pointId));
  fs.mkdirSync(artifactDir(), {recursive:true});
  await panel.screenshot({path:path.join(artifactDir(), "runtime.png")});
  await panel.getByRole("button", {name:"查看实时值与质量",exact:true}).click();
  const browser = page.locator("#data-browser-root");
  await until(() => browser.textContent(), value => value.includes(pointId) && value.includes("当前有效"), "equipment slot opens real authorized realtime point browser", 20000);
  await browser.screenshot({path:path.join(artifactDir(), "point.png")});
}

async function captureFailure(name,scenario,args) {
  try { return await scenario(args); }
  catch (error) {
    fs.mkdirSync(artifactDir(), {recursive:true});
    try { await args.page.screenshot({path:path.join(artifactDir(), `${name}-failure.png`),fullPage:true}); } catch {}
    saveEvidence();
    throw error;
  }
}
module.exports = {
  createDraft:args=>captureFailure("editor",createDraft,args),
  verifyPublished:args=>captureFailure("runtime",verifyPublished,args)
};
