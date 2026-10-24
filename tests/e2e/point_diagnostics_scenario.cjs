const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const endpoint = "/api/v1/diagnostics/point?projectId=default-project&pointId=loop-point";
const evidence = {};
function verifyReport(report, revision) {
  assert.equal(report.schemaVersion, 1);
  assert.equal(report.projectId, "default-project");
  assert.equal(report.pointId, "loop-point");
  assert.equal(report.published.revisionId, revision);
  assert.equal(report.published.sourceStatus, "enabled");
  assert.equal(report.published.sources.length, 1);
  assert.ok(report.runtime?.snapshot?.point);
  assert.equal(report.runtime.snapshot.point.pointId, "loop-point");
  assert.equal("value" in report.runtime.snapshot.point, false, "diagnostic permission does not expose point values");
  assert.ok(report.runtime.snapshot.point.receivedTime);
  assert.ok(report.runtime.snapshot.point.quality);
  assert.equal(report.runtime.snapshot.configRevision, revision);
}
async function read(context, origin) {
  const response = await context.request.get(origin + endpoint);
  assert.equal(response.status(), 200, await response.text());
  assert.match(response.headers()["cache-control"], /no-store/);
  return response.json();
}
exports.verifyPublished = async ({page, context, origin, clickApi, until}) => {
  await page.goto(`${origin}/diagnostics`);
  await page.waitForURL(url=>url.pathname==="/workspaces");
  await page.locator('#workspace-list a[href="/diagnostics"]').click();
  await page.waitForURL(url=>url.pathname==="/diagnostics");
  const panel = page.locator("#point-diagnostics-root");
  await panel.getByLabel("诊断工程 ID", {exact: true}).fill("default-project");
  await panel.getByLabel("诊断逻辑点 ID", {exact: true}).fill("loop-point");
  const report = await clickApi('#point-diagnostics-root button:text-is("查询 / 重新核对")',
    "/api/v1/diagnostics/point", "GET");
  verifyReport(report, "loop-revision");
  assert.equal(report.availability, "current");
  assert.equal(report.runtime.projectRegistered, true);
  assert.equal(report.runtime.expectedRevision, "loop-revision");
  assert.equal(report.runtime.reportedRevision, "loop-revision");
  await until(() => panel.textContent(), text => text.includes("本次连接声明版本") && text.includes("loop-revision"),
    "shipped diagnostics source and version view");
  evidence.current = report;
  const directory = process.env.POWERCOMMSCADA_DIAGNOSTICS_ARTIFACT_DIR || "/tmp/powercommscada-diagnostics-browser";
  fs.mkdirSync(directory, {recursive: true});
  await panel.screenshot({path: path.join(directory, "current.png")});
  await panel.getByLabel("诊断逻辑点 ID", {exact: true}).fill("missing-point");
  const unknownPoint = await clickApi('#point-diagnostics-root button:text-is("查询 / 重新核对")',
    "/api/v1/diagnostics/point", "GET", [403]);
  assert.equal(unknownPoint.code, "DIAGNOSTICS_ACCESS_DENIED");
  for (const key of ["pointId", "published", "runtime", "issues", "availability"])
    assert.equal(key in unknownPoint, false, "unknown trusted scope exposes no diagnostic business payload");
  await until(async () => ({text: await panel.textContent(), results: await panel.locator(".pc-diag-result").count(),
    error: await panel.locator('.pc-diag-message[data-error="true"]').textContent()}),
    value => value.results === 0 && !value.text.includes("本次连接声明版本")
      && value.error === "当前会话没有此工程或点位的诊断读取权限。",
    "unknown scope removes previous diagnostic report and shows the current permission error");
  evidence.unknownPoint = {status: 403, code: unknownPoint.code, businessPayloadAbsent: true, previousReportRemoved: true};
  await page.goto(`${origin}/ops`);
  await page.waitForURL(url=>url.pathname==="/workspaces");
  await page.locator('#workspace-list a[href="/ops"]').click();
  await page.waitForURL(url=>url.pathname==="/ops");
  console.log("PASS: shipped diagnostics page → same-origin published source/version/quality/time → no value → missing point clears old result");
};
exports.verifyOffline = async ({context, origin, until}) => {
  const report = await until(() => read(context, origin), report => report.availability === "offline", "diagnostics sees disconnected Forward");
  verifyReport(report, "loop-revision");
  assert.equal(report.runtime.nodeOnline, false);
  assert.equal(report.runtime.snapshot.availability, "stale");
  assert.ok(report.issues.includes("node_offline"));
  evidence.offline = report;
  console.log("PASS: Forward offline preserves independently labelled stale diagnostic snapshot");
};
exports.verifyReplacement = async ({context, origin, until}) => {
  const report = await until(() => read(context, origin), report => report.availability === "current"
    && report.published.revisionId === "loop-revision-2", "diagnostics follows committed replacement");
  verifyReport(report, "loop-revision-2");
  evidence.replacement = report;
};
exports.verifyRevoked = async ({context, origin}) => {
  const response = await context.request.get(origin + endpoint);
  assert.equal(response.status(), 401);
  const directory = process.env.POWERCOMMSCADA_DIAGNOSTICS_ARTIFACT_DIR || "/tmp/powercommscada-diagnostics-browser";
  fs.mkdirSync(directory, {recursive: true});
  evidence.revokedStatus = response.status();
  fs.writeFileSync(path.join(directory, "evidence.json"), JSON.stringify(evidence, null, 2));
  console.log("PASS: diagnostics uses new published baseline and rejects revoked session after service restarts");
};
