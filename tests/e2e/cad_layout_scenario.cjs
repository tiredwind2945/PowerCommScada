"use strict";

const assert = require("node:assert/strict");

// Exercise the shipped Qt page and its real module Worker. No route mocking,
// application-state injection or fixture-only asset server is involved.
exports.createDraft = async ({page, context, origin, clickApi, until}) => {
  await page.getByRole("button", {name: "生成 2.5D 子页面", exact: true}).click();
  const dialog = page.locator(".sc-layout25d-modal");
  await dialog.getByLabel("2.5D 新画面 ID").fill("loop-cad-screen");
  await dialog.getByLabel("2.5D 画面名称", {exact: true}).fill("CAD 区域监控验证");
  const dxf = [
    "0", "SECTION", "2", "HEADER", "9", "$INSUNITS", "70", "6", "0", "ENDSEC",
    "0", "SECTION", "2", "ENTITIES",
    "0", "LWPOLYLINE", "8", "WALL", "90", "4", "70", "1",
    "10", "0", "20", "0", "10", "20", "20", "0",
    "10", "20", "20", "10", "10", "0", "20", "10",
    "0", "TEXT", "8", "WALL", "10", "8", "20", "5", "1", "设备室",
    "0", "ENDSEC", "0", "EOF", ""
  ].join("\n");
  const workerResponse = page.waitForResponse(response =>
    new URL(response.url()).pathname === "/assets/cad-layout-worker.js");
  void workerResponse.catch(() => {});
  await dialog.getByLabel("导入 ASCII DXF、DWG 或布局 JSON").setInputFiles({
    name: "acceptance.dxf", mimeType: "application/dxf", buffer: Buffer.from(dxf)
  });
  assert.equal((await workerResponse).status(), 200, "compiled CAD Worker is served by Qt");
  await until(() => dialog.getByLabel("CAD 图层 WALL").count(), value => value === 1,
    "real Worker returns DXF layer metadata");
  await dialog.getByRole("button", {name: "应用图层与范围", exact: true}).click();
  await until(() => dialog.locator("svg[aria-label^='CAD 平面参考']").count(), value => value === 1,
    "real Worker parses the CAD reference geometry");
  await dialog.getByRole("button", {name: "添加房间", exact: true}).click();
  await dialog.getByRole("button", {name: "添加设备", exact: true}).click();
  assert.equal(await dialog.locator(".sc-error").count(), 0);
  await dialog.getByRole("button", {name: "生成可编辑画面", exact: true}).click();
  await until(() => page.getByLabel("选择画面", {exact: true}).inputValue(),
    value => value === "loop-cad-screen", "CAD scene stays in the unsaved editor");
  const saved = await clickApi("button.sc-primary:has-text('保存草稿')", "/api/v1/screens/draft", "PUT");
  assert.equal(saved.scene.screenId, "loop-cad-screen");
  assert.ok(saved.scene.elements.some(element => element.kind === "polygon"));
  assert.ok(saved.scene.elements.some(element => element.kind === "isoSwitchgear"));
  assert.equal(saved.scene.elements.filter(element => element.binding).length, 0,
    "CAD geometry does not fabricate a live device binding");
  const running = await context.request.get(`${origin}/api/v1/screens/published?projectId=default-project&screenId=loop-cad-screen`);
  assert.equal(running.status(), 404, "saving a CAD scene does not publish it");
  const stored = await context.request.get(`${origin}/api/v1/screens/draft?projectId=default-project&revisionId=loop-revision&screenId=loop-cad-screen`);
  assert.equal(stored.status(), 200);
  assert.deepEqual((await stored.json()).scene, saved.scene, "generated scene round-trips through MySQL");
  await page.getByLabel("选择画面", {exact: true}).selectOption("loop-screen");
  console.log("PASS: shipped Qt CAD Worker → DXF layers/geometry → generated scene → MySQL draft, with runtime unchanged");
};
