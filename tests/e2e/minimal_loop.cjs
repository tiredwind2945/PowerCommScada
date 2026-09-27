"use strict";

// No intercepted routes or injected application state. Configuration is entered
// through the shipped page; all samples come from the IEC104 simulator.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const net = require("node:net");
const tls = require("node:tls");
const {spawn} = require("node:child_process");
const {once} = require("node:events");
const {setTimeout: delay} = require("node:timers/promises");

if (!process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith("powercommscada_loop_")
    || process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION !== "1") {
  console.log("SKIP: isolated minimal-loop MySQL database not configured");
  process.exit(process.env.POWERCOMMSCADA_REQUIRE_MINIMAL_LOOP === "1" ? 1 : 77);
}

async function until(read, accepts, description, timeout = 15000) {
  const deadline = Date.now() + timeout;
  let last;
  do {
    last = await read();
    if (accepts(last)) return last;
    await delay(150);
  } while (Date.now() < deadline);
  throw new Error(`Timeout: ${description}; last=${JSON.stringify(last)}`);
}

async function main() {
  const {chromium} = require("playwright");
  let fixture, browser, info, fixtureLogs = "";
  const sockets = new Set();
  const proxy = tls.createServer(socket => {
    if (!info) return socket.destroy();
    const upstream = net.connect(info.httpPort, "127.0.0.1");
    for (const stream of [socket, upstream]) {
      sockets.add(stream);
      stream.on("error", () => { socket.destroy(); upstream.destroy(); });
      stream.on("close", () => sockets.delete(stream));
    }
    socket.pipe(upstream).pipe(socket);
  });
  proxy.on("tlsClientError", () => {});
  await new Promise(resolve => proxy.listen(0, "127.0.0.1", resolve));
  const origin = `https://127.0.0.1:${proxy.address().port}`;
  const control = async (action, fields = {}) => {
    const response = await fetch(`http://127.0.0.1:${info.controlPort}/control`, {
      method: "POST", headers: {"X-Test-Token": info.controlToken,
        "Content-Type": "application/json"}, body: JSON.stringify({action, ...fields}),
      signal: AbortSignal.timeout(20000)
    });
    assert.equal(response.status, 200, `fixture ${action}`);
    return response.json();
  };
  try {
    fixture = spawn(process.argv[2], [], {
      env: {...process.env, POWERCOMMSCADA_LOOP_ORIGIN: origin},
      stdio: ["ignore", "pipe", "pipe"]
    });
    fixture.stderr.on("data", data => { fixtureLogs = (fixtureLogs + data).slice(-24000); });
    info = await new Promise((resolve, reject) => {
      let output = "";
      const timeout = setTimeout(() => reject(new Error("Fixture startup timed out")), 45000);
      fixture.once("error", error => { clearTimeout(timeout); reject(error); });
      fixture.once("exit", code => {
        clearTimeout(timeout);
        reject(new Error(`Fixture exited during startup: ${code}`));
      });
      fixture.stdout.on("data", data => {
        output += data;
        const end = output.indexOf("\n");
        if (end >= 0) {
          clearTimeout(timeout);
          try { resolve(JSON.parse(output.slice(0, end))); } catch (error) { reject(error); }
        }
      });
    });
    await until(async () => {
      try { return (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`)).status; }
      catch { return 0; }
    }, value => value === 200, "SCADA process startup", 20000);
    await control("forward-start");
    proxy.setSecureContext({key: fs.readFileSync(info.key), cert: fs.readFileSync(info.certificate)});
    browser = await chromium.launch({headless: true,
      executablePath: process.env.POWERCOMMSCADA_TEST_BROWSER || undefined});
    const context = await browser.newContext({ignoreHTTPSErrors: true});
    const page = await context.newPage();
    const pageErrors = [];
    page.on("pageerror", error => pageErrors.push(error.message));
    const clickApi = async (selector, path, method, statuses = [200]) => {
      const waiting = page.waitForResponse(response =>
        new URL(response.url()).pathname === path && response.request().method() === method);
      await page.locator(selector).click();
      const response = await waiting;
      const body = await response.json();
      assert.ok(statuses.includes(response.status()), `${path}: ${response.status()} ${JSON.stringify(body)}`);
      return body;
    };
    const textIs = (selector, expected) => until(
      () => page.locator(selector).textContent(), value => value === expected, selector);
    const status = () => control("status");
    const pointQuery = "projectId=default-project&nodeId=loop-node&pointId=loop-point";
    const readPoint = async (pointId = "loop-point") => {
      try {
        const response = await context.request.get(`${origin}/api/v1/realtime/points/latest?${pointQuery.replace("pointId=loop-point", `pointId=${pointId}`)}`,
          {timeout: 3000});
        return {status: response.status(), ...await response.json()};
      } catch { return {status: 0}; }
    };

    await page.goto(`${origin}/login`);
    await page.locator("#password").fill("admin123");
    const login = await clickApi("#login-button", "/api/v1/auth/login", "POST");
    assert.equal(login.availableWorkspaces.length, 3);
    assert.ok((await context.cookies()).some(cookie => cookie.secure && cookie.httpOnly && cookie.sameSite === "Strict"));
    await page.locator('a[href="/engineering"]').click();
    await page.locator("#project-select").selectOption("default-project");
    await page.reload();
    await page.locator("#draft-create-id").fill("loop-revision");
    await page.locator("#draft-create-note").fill("isolated first-publication acceptance");
    await clickApi("#draft-create-button", "/api/v1/draft-revisions", "POST", [201]);

    await page.locator("#draft-channel-revision").fill("loop-revision");
    await clickApi("#draft-channel-check", "/api/v1/draft-channels/revision", "GET");
    for (const [selector, value] of Object.entries({"#draft-channel-id": "loop-channel",
      "#draft-channel-node": "loop-node", "#draft-channel-remote": "127.0.0.1",
      "#draft-channel-port": String(info.devicePort), "#draft-channel-reconnect": "100"}))
      await page.locator(selector).fill(value);
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-channel-timezone").fill("UTC");
    await page.locator("#draft-channel-enabled").check();
    await clickApi("#draft-channel-create", "/api/v1/draft-channels", "POST", [201]);
    await page.locator("#draft-point-revision").fill("loop-revision");
    await clickApi("#draft-point-check", "/api/v1/draft-points/revision", "GET");
    for (const [selector, value] of Object.entries({"#draft-point-id": "loop-point",
      "#draft-point-name": "模拟开关", "#draft-point-binding": "loop-binding",
      "#draft-point-channel": "loop-channel", "#draft-point-ioa": "1001"}))
      await page.locator(selector).fill(value);
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-type-id").fill("30");
    await page.locator("#draft-point-history").check();
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-history-source").selectOption("events");
    await clickApi("#draft-point-create", "/api/v1/draft-points", "POST", [201]);
    assert.equal((await status()).clients, 0, "draft must not connect the device");
    assert.equal((await readPoint()).status, 404);

    await page.locator("#publication-create-id").fill("loop-publication");
    await page.locator("#publication-create-revision").fill("loop-revision");
    await page.locator("#publication-create-node").fill("loop-node");
    await clickApi("#draft-prepare-check", "/api/v1/draft-artifacts", "GET");
    await clickApi("#draft-prepare-save", "/api/v1/draft-artifacts", "POST", [200, 201]);
    await clickApi("#publication-source-button", "/api/v1/publication-sources", "GET");
    const task = await clickApi("#publication-create-button", "/api/v1/activation-tasks", "POST", [201]);
    assert.equal(task.status, "pending_authorization");
    assert.equal((await status()).clients, 0, "pending task must not activate");
    const rejected = await context.request.post(`${origin}/api/v1/publication-tasks/dispatch`, {
      headers: {Origin: origin}, data: {schemaVersion: "1", projectId: "default-project",
        publicationId: "loop-publication", nodeId: "loop-node"}
    });
    assert.equal(rejected.status(), 403, "dispatch requires CSRF");
    await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/dispatch", "POST", [202]);
    await until(async () => {
      const response = await context.request.get(`${origin}/api/v1/publication-tasks?projectId=default-project&publicationId=loop-publication`);
      assert.equal(response.status(), 200);
      return (await response.json()).status;
    }, value => value === "completed", "durable publication completion");
    await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
    await until(status, value => value.clients === 1, "exactly one collector");
    await control("update", {value: true});
    await until(readPoint, value => value.availability === "current"
      && value.point?.value.value === true, "first live snapshot");
    await page.goto(`${origin}/ops`);
    await page.locator("#ops-project-id").fill("default-project");
    await page.locator("#ops-node-id").fill("loop-node");
    await page.locator("#ops-point-id").fill("loop-point");
    await page.locator("#ops-monitor-button").click();
    await textIs("#ops-availability", "当前");
    await textIs("#ops-revision", "loop-revision");
    const previousValue = await page.locator("#ops-value").textContent();
    await control("update", {value: false});
    await until(() => page.locator("#ops-value").textContent(),
      value => value !== previousValue, "real WebSocket update");
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#ops-history-source").selectOption("events");
    await until(async () => {
      await clickApi("#ops-history-load", process.env.POWERCOMMSCADA_LOOP_EVENTS === "1"
        ? "/api/v1/history/events" : "/api/v1/history/points", "GET");
      return page.locator("#ops-history-rows tr").count();
    }, count => count > 0, "history persisted and displayed");
    await control("device-stop");
    await textIs("#ops-availability", "陈旧");
    await control("device-start");
    await until(status, value => value.clients === 1, "device reconnection");
    await control("update", {value: true});
    await textIs("#ops-availability", "当前");

    // A real second revision inherits the first point and adds another binding.
    await page.goto(`${origin}/engineering`);
    await page.locator("#project-select").selectOption("default-project");
    await page.locator("#draft-create-id").fill("loop-revision-2");
    const secondDraft = await clickApi("#draft-create-button", "/api/v1/draft-revisions", "POST", [201]);
    assert.equal(secondDraft.basedOnRevisionId, "loop-revision");
    await page.locator("#draft-point-revision").fill("loop-revision-2");
    await clickApi("#draft-point-check", "/api/v1/draft-points/revision", "GET");
    for (const [selector, value] of Object.entries({"#draft-point-id": "loop-point-2",
      "#draft-point-name": "新增模拟开关", "#draft-point-binding": "loop-binding-2",
      "#draft-point-channel": "loop-channel", "#draft-point-ioa": "1002"}))
      await page.locator(selector).fill(value);
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-type-id").fill("30");
    await page.locator("#draft-point-history").check();
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-history-source").selectOption("events");
    await clickApi("#draft-point-create", "/api/v1/draft-points", "POST", [201]);
    assert.equal((await readPoint()).configRevision, "loop-revision");
    assert.equal((await readPoint("loop-point-2")).status, 404);
    assert.equal((await status()).clients, 1, "editing must retain the old single collector");
    await control("update", {ioa: 1002, value: false});

    const monitor = await context.newPage();
    monitor.on("pageerror", error => pageErrors.push(error.message));
    await monitor.goto(`${origin}/ops`);
    await monitor.locator("#ops-project-id").fill("default-project");
    await monitor.locator("#ops-node-id").fill("loop-node");
    await monitor.locator("#ops-point-id").fill("loop-point");
    await monitor.locator("#ops-monitor-button").click();
    await until(() => monitor.locator("#ops-availability").textContent(),
      value => value === "当前", "existing subscription before replacement");

    await page.locator("#publication-create-id").fill("loop-publication-failed");
    await page.locator("#publication-create-revision").fill("loop-revision-2");
    await page.locator("#publication-create-node").fill("loop-node");
    await clickApi("#draft-prepare-check", "/api/v1/draft-artifacts", "GET");
    await clickApi("#draft-prepare-save", "/api/v1/draft-artifacts", "POST", [200, 201]);
    const replacement = await clickApi("#publication-source-button", "/api/v1/publication-sources", "GET");
    assert.equal(replacement.expectedActualRevision, "loop-revision");
    assert.equal(replacement.activationRequired, false);
    await clickApi("#publication-create-button", "/api/v1/publication-tasks", "POST", [201]);
    const waitTask = publicationId => until(async () => {
      const response = await context.request.get(`${origin}/api/v1/publication-tasks?projectId=default-project&publicationId=${publicationId}`);
      assert.equal(response.status(), 200);
      return (await response.json()).status;
    }, value => ["completed", "failed", "rejected", "actual_unknown"].includes(value),
      `terminal publication ${publicationId}`, 30000);
    await control("snapshot-block");
    try {
      await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/dispatch", "POST", [202]);
      assert.equal(await waitTask("loop-publication-failed"), "failed",
        "confirmed rollback must be a failed task, not a completed or uncertain publication");
    } finally { await control("snapshot-unblock"); }
    await until(readPoint, value => value.availability === "current"
      && value.configRevision === "loop-revision", "rollback resumes old live revision");
    assert.equal((await readPoint("loop-point-2")).status, 404);
    assert.equal((await status()).clients, 1);
    await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
    assert.equal(await page.locator("#publication-dispatch-button").isHidden(), true,
      "terminal failed task cannot be dispatched again");
    // Confirm the old committed snapshot survives the failed replacement.
    await control("forward-stop");
    await control("forward-start");
    await until(readPoint, value => value.availability === "current"
      && value.configRevision === "loop-revision", "failed replacement retains old durable snapshot");

    await page.locator("#publication-create-id").fill("loop-publication-2");
    await clickApi("#publication-source-button", "/api/v1/publication-sources", "GET");
    await clickApi("#publication-create-button", "/api/v1/publication-tasks", "POST", [201]);
    const reconcileScenario = process.env.POWERCOMMSCADA_LOOP_RECONCILE === "1";
    if (reconcileScenario) await control("publication-commit-block");
    try {
      await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/dispatch", "POST", [202]);
      assert.equal(await waitTask("loop-publication-2"), reconcileScenario ? "actual_unknown" : "completed");
    } finally { if (reconcileScenario) await control("publication-commit-unblock"); }
    if (reconcileScenario) {
      assert.equal((await readPoint("loop-point-2")).status, 404, "unconfirmed revision is not trusted");
      await control("scada-stop");
      await control("forward-stop");
      await control("forward-start");
      await control("scada-start");
      await until(async () => {
        try { return (await context.request.get(`${origin}/api/v1/health`)).status(); }
        catch { return 0; }
      }, value => value === 200, "SCADA restart before reconciliation");
      await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
      await textIs("#publication-dispatch-button", "核查节点实际配置");
      const noCsrf = await context.request.post(`${origin}/api/v1/publication-tasks/reconcile`, {
        data: {schemaVersion: "1", projectId: "default-project", publicationId: "loop-publication-2", nodeId: "loop-node"}
      });
      assert.equal(noCsrf.status(), 403);
      await until(async () => {
        const accepted = await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/reconcile", "POST", [202, 409]);
        return accepted.accepted === true;
      }, value => value, "authenticated read-only reconciliation accepted");
      await until(async () => {
        const response = await context.request.get(`${origin}/api/v1/publication-tasks?projectId=default-project&publicationId=loop-publication-2`);
        return (await response.json()).status;
      }, value => value === "completed", "reconciliation confirms actual target without reactivation");
      console.log("PASS: failed SCADA commit → actual_unknown → both processes restart → authenticated configuration proof → durable completion");
    }
    await until(() => readPoint("loop-point-2"), value => value.availability === "current"
      && value.configRevision === "loop-revision-2", "second revision includes new point");
    await until(() => monitor.locator("#ops-revision").textContent(),
      value => value === "loop-revision-2", "existing subscription follows committed revision");
    await control("update", {ioa: 1002, value: true});
    await until(() => readPoint("loop-point-2"), value => value.point?.value.value === true,
      "new point live increment");
    assert.equal((await status()).clients, 1, "replacement must leave exactly one collector");
    await monitor.close();
    await page.goto(`${origin}/ops`);
    await page.locator("#ops-project-id").fill("default-project");
    await page.locator("#ops-node-id").fill("loop-node");
    await page.locator("#ops-point-id").fill("loop-point");
    await page.locator("#ops-monitor-button").click();
    await textIs("#ops-revision", "loop-revision-2");

    await control("scada-stop");
    assert.equal((await status()).clients, 1, "SCADA outage must not stop collection");
    await control("update", {value: false});
    await control("scada-start");
    await textIs("#ops-availability", "当前");
    await until(readPoint, value => value.point?.value.value === false
      && value.configRevision === "loop-revision-2", "recovered published revision");
    await control("forward-stop");
    await textIs("#ops-availability", "陈旧");
    await control("scada-stop");
    await control("scada-start");
    const restored = await until(readPoint, value => value.status === 200,
      "new SCADA process restores database checkpoint");
    assert.equal(restored.availability, "stale", "database checkpoint is never current on restart");
    assert.equal(restored.point.value.value, false);
    assert.equal(restored.configRevision, "loop-revision-2");
    await control("forward-start");
    await until(status, value => value.clients === 1, "Forward applied-snapshot restart");
    await control("update", {value: true});
    await textIs("#ops-availability", "当前");

    await until(() => readPoint("loop-point-2"), value => value.availability === "current"
      && value.configRevision === "loop-revision-2", "new binding survives both process restarts");

    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1") {
      const seconds = Math.floor(Date.now() / 1000);
      const query = `projectId=default-project&pointId=loop-point&fromSeconds=${seconds - 3600}&fromNanos=0&throughSeconds=${seconds + 1}&throughNanos=0&limit=100`;
      const recovered = await until(async () => {
        const response = await context.request.get(`${origin}/api/v1/history/events?${query}`);
        assert.equal(response.status(), 200);
        return response.json();
      }, value => value.samples.length >= 3, "event history consumer recovered after restarts");
      assert.ok(recovered.samples.some(sample => sample.event.sourceTime.nanos === 345000000
        && sample.event.effectiveConfigRevision === "loop-revision"));
      assert.equal(new Set(recovered.samples.map(sample => `${sample.nodeId}/${sample.streamId}/${sample.event.eventId}`)).size,
        recovered.samples.length, "recovery must not duplicate stable event samples");
      const realtime = await context.request.get(`${origin}/api/v1/history/points?${query}`);
      assert.equal(realtime.status(), 200);
      assert.equal((await realtime.json()).samples.length, 0,
        "events policy must not also record point-stream history");
      console.log(`PASS: ${recovered.samples.length} event history samples with original provenance; no duplicate realtime history`);
    }

    const otherTab = await context.newPage();
    await otherTab.goto(`${origin}/workspaces`);
    await otherTab.locator("#logout-button").click();
    await control("update", {value: false});
    await until(() => page.url(), url => new URL(url).pathname === "/login",
      "revocation affects existing subscription", 20000);
    assert.equal((await readPoint()).status, 401);
    assert.deepEqual(pageErrors, []);
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1") {
      const events = await until(() => control("event-status"),
        value => value.persisted >= 5 && value.queued === 0, "real Application event persistence and durable ACK");
      assert.equal(events.unique, events.persisted, "stable event IDs remain unique across process restarts");
      assert.equal(events.first.sourceTime.nanos, 345000000, "CP56 milliseconds reach real MySQL unchanged");
      assert.equal(events.first.effectiveConfigRevision, "loop-revision");
      console.log(`PASS: production Application persisted ${events.persisted} SOE inputs, unique IDs and empty Forward queue`);
    }
    console.log("PASS: browser login → draft → activation → independent Forward → live HTTP/WS → MySQL history/checkpoint → replacement/rollback → restart/revocation");
  } catch (error) {
    console.error(fixtureLogs);
    if (info && fs.existsSync(info.scadaLog)) console.error(fs.readFileSync(info.scadaLog, "utf8").slice(-10000));
    if (info && fs.existsSync(info.forwardLog)) console.error(fs.readFileSync(info.forwardLog, "utf8").slice(-10000));
    throw error;
  } finally {
    if (browser) await browser.close();
    if (fixture && fixture.exitCode === null) {
      if (info) {
        const exited = once(fixture, "exit");
        try { await control("quit"); } catch {}
        await Promise.race([exited, delay(8000)]);
      }
      if (fixture.exitCode === null) fixture.kill("SIGTERM");
    }
    for (const socket of sockets) socket.destroy();
    await new Promise(resolve => proxy.close(resolve));
  }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
