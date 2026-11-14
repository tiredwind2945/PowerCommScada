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
  await page.goto(`${origin}/ops`);
  if (new URL(page.url()).pathname === '/workspaces') await page.locator('#workspace-list a[href="/ops"]').click();
  await page.waitForURL(url=>url.pathname==="/ops");
  await page.locator('.pc-data-point-name').filter({hasText:'模拟开关'}).click();
  const panel = page.getByRole('dialog', {name:'点位详情侧栏'});
  const response = page.waitForResponse(response=>response.url().includes('/api/v1/diagnostics/point')&&response.request().method()==='GET');
  await panel.getByRole('tab', {name:'诊断',exact:true}).click();
  const report = await (await response).json();
  await panel.getByText('技术详情与完整标识', {exact:true}).click();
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
  const denied = await context.request.get(origin + endpoint.replace('pointId=loop-point', 'pointId=missing-point'));
  assert.equal(denied.status(), 403);
  const unknownPoint = await denied.json();
  assert.equal(unknownPoint.code, "DIAGNOSTICS_ACCESS_DENIED");
  for (const key of ["pointId", "published", "runtime", "issues", "availability"])
    assert.equal(key in unknownPoint, false, "unknown trusted scope exposes no diagnostic business payload");
  await panel.getByRole('button', {name:'关闭点位详情',exact:true}).click();
  assert.equal(await page.locator('.pc-diag-result').count(),0);
  assert.equal(new URL(page.url()).pathname,'/ops');
  evidence.unknownPoint = {status:403,code:unknownPoint.code,businessPayloadAbsent:true,previousReportRemoved:true};
  console.log("PASS: point details → diagnosis of the same point → source/version/quality/time → no value → close returns to point table");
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
