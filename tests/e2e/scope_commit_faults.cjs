"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

module.exports = async function verifyScopeCommitFault({context, origin, until, control, verifyChangedCursor}) {
  const mode = process.env.POWERCOMMSCADA_SCOPE_COMMIT_FAULT;
  assert.ok(["before_commit", "after_commit"].includes(mode));
  const file = process.env.POWERCOMMSCADA_SCOPE_COMMIT_EVIDENCE;
  const fault = await until(() => {
    try { return JSON.parse(fs.readFileSync(file, "utf8")); } catch { return {}; }
  }, value => value.faultFired === true, "selected real SQL COMMIT fault", 20000);
  assert.equal(fault.commitForwarded, mode === "after_commit");
  assert.equal(fault.serverCommitAcknowledged, mode === "after_commit");
  assert.equal(fault.acknowledgementDelivered, false);
  const project = "default-project", publication = "loop-publication-2";
  async function read(route) {
    const response = await context.request.get(origin + route);
    const body = await response.json();
    assert.equal(response.status(), 200, JSON.stringify(body));
    return body;
  }
  const installation = await read(`/api/v2/equipment/scope-installation?projectId=${project}`);
  assert.equal(installation.runtimeReady, false, "ambiguous COMMIT cannot open the old graph");
  const old = await context.request.get(`${origin}/api/v1/realtime/points/latest?projectId=${project}&nodeId=loop-node&pointId=loop-point`);
  const oldBody = await old.json();
  assert.equal(old.status(), 403);
  assert.equal(oldBody.point, undefined);
  assert.equal(oldBody.value, undefined);
  const taskRoute = `/api/v1/publication-tasks?projectId=${project}&publicationId=${publication}`;
  const taskResponse = await context.request.get(origin + taskRoute);
  const task = await taskResponse.json();
  assert.ok(taskResponse.status() === 200 || (taskResponse.status() === 503 && task.code === "AUTH_UNAVAILABLE"), JSON.stringify(task));
  const report = {schemaVersion:1, mode, fault, installation, taskStatus:task.status || "query_unavailable",
    initialTaskQueryStatus:taskResponse.status(),
    originalPointBlocked:true, publicationId:publication, activationRedispatched:false};
  if (mode === "before_commit") {
    if (taskResponse.status() === 200) assert.ok(["node_applied_pending_commit", "actual_unknown"].includes(task.status));
    await control("scada-kill");
    await control("scada-start");
    await until(async () => {
      try { return (await context.request.get(origin + "/api/v1/health")).status(); } catch { return 0; }
    }, value => value === 200, "restart with unresolved SQL COMMIT", 20000);
    const pending = await read(`/api/v2/equipment/scope-installation?projectId=${project}`);
    assert.equal(pending.runtimeReady, false);
    assert.equal(pending.pendingPublicationId, publication);
    report.afterProcessRestart = pending;
    const recoveredTask = await read(taskRoute);
    assert.equal(recoveredTask.status, "actual_unknown");
    report.taskStatusAfterProcessRestart = recoveredTask.status;
    // The caller continues through the existing authenticated read-only
    // node-state reconciliation, using the original task and original plan.
  } else {
    if (taskResponse.status() === 200) assert.equal(task.status, "completed", "server OK proves the durable completed transaction");
    const me = await read("/api/v1/auth/me");
    const response = await context.request.post(origin + "/api/v2/equipment/scope-installation", {
      headers:{Origin:origin,"X-CSRF-Token":me.csrfToken},
      data:{schemaVersion:2,projectId:project,publicationId:publication}
    });
    const accepted = await response.json();
    assert.ok(response.status() === 202 || (response.status() === 503 && accepted.code === "SCOPE_RESULT_UNKNOWN"), JSON.stringify(accepted));
    report.recoveryResponse = {status:response.status(),code:accepted.code||"accepted"};
    report.centerRecovered = await until(() => read(`/api/v2/equipment/scope-installation?projectId=${project}`),
      value => value.runtimeReady === true, "original completed task rebuilds center without Activate", 20000);
    if (verifyChangedCursor) await verifyChangedCursor();
    // Force an actual process crash after durable SQL and the first cache
    // recovery. Startup must reconstruct current authority without old state.
    await control("scada-kill");
    await control("scada-start");
    await until(async () => {
      try { return (await context.request.get(origin + "/api/v1/health")).status(); } catch { return 0; }
    }, value => value === 200, "restart after durably committed scope graph", 20000);
    report.afterProcessRestart = await until(() => read(`/api/v2/equipment/scope-installation?projectId=${project}`),
      value => value.runtimeReady === true, "committed graph reconstructs after process kill", 20000);
    assert.equal(report.afterProcessRestart.revisionId, "loop-revision-2");
    const recoveredTask = await read(taskRoute);
    assert.equal(recoveredTask.status, "completed");
    report.taskStatusAfterProcessRestart = recoveredTask.status;
  }
  fs.writeFileSync(path.join(path.dirname(file), path.basename(file, ".json") + "-browser.json"), JSON.stringify(report,null,2)+"\n");
  console.log(`PASS: real scope COMMIT ${mode}; no acknowledgement, original point closed, original task recovery and process restart`);
};
