"use strict";

// No intercepted routes or injected application state. Configuration is entered
// through the shipped page; all samples come from the IEC104 simulator.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const net = require("node:net");
const tls = require("node:tls");
const {spawn} = require("node:child_process");
const {once} = require("node:events");
const {randomBytes} = require("node:crypto");
const {setTimeout: delay} = require("node:timers/promises");
const {openRuntimePointTable, runtimePointRow} = require("./runtime_point_views.cjs");

const pointName = "模拟开关";

const disposableDatabase = process.env.POWERCOMM_TEST_MIGRATE_EXECUTABLE
  ? process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE === "powercommscada"
  : process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE?.startsWith("powercommscada_loop_");
if (!disposableDatabase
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
  // Ephemeral credentials stay inside this disposable test process and its
  // children. Bootstrap follows the same mandatory password change as users.
  const bootstrapPassword = randomBytes(24).toString("base64url");
  let loginPassword = randomBytes(24).toString("base64url");
  let fixture, browser, info, primaryPage, fixtureLogs = "";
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
  const mixed = process.env.POWERCOMMSCADA_LOOP_AUX_MIXED === "1";
  let mixedCleanup, interrupted = false;
  const cleanupMixed = () => mixedCleanup ??= (async () => {
    let browserClosed = !browser;
    if (browser) { await browser.close().catch(() => {}); browserClosed = !browser.isConnected(); }
    const waitFixture = async milliseconds => {
      if (fixture && fixture.exitCode === null && fixture.signalCode === null)
        await Promise.race([once(fixture, "exit"), delay(milliseconds, undefined, {ref:false})]);
    };
    if (fixture && fixture.exitCode === null && fixture.signalCode === null) {
      if (info) { try { await control("quit"); } catch {} }
      await waitFixture(25000);
      if (fixture.exitCode === null && fixture.signalCode === null) {
        fixture.kill("SIGTERM"); await waitFixture(3000);
      }
      if (fixture.exitCode === null && fixture.signalCode === null) {
        fixture.kill("SIGKILL"); await waitFixture(3000);
      }
    }
    for (const socket of sockets) socket.destroy();
    await new Promise(resolve => proxy.close(resolve));
    const fixtureStopped = Boolean(fixture && (fixture.exitCode !== null || fixture.signalCode !== null));
    const fixtureExitedNormally = fixture?.exitCode === 0 && fixture?.signalCode === null;
    const fixtureFilesDeleted = Boolean(info?.certificate && !fs.existsSync(path.dirname(info.certificate)));
    const receipt = {schemaVersion:1, browserClosed, fixtureStopped, fixtureExitedNormally,
      fixtureFilesDeleted, interrupted,
      cleanupCompleted:browserClosed && fixtureStopped && fixtureExitedNormally && fixtureFilesDeleted};
    const filename = process.env.POWERCOMMSCADA_LOOP_RTDB_EVIDENCE;
    if (filename) {
      fs.mkdirSync(path.dirname(filename), {recursive:true});
      fs.writeFileSync(`${filename}.runtime-cleanup.json`, JSON.stringify(receipt,null,2)+"\n", {flag:"wx",mode:0o600});
    }
    if (!receipt.cleanupCompleted) throw new Error("Mixed runtime cleanup incomplete; inspect cleanup receipt");
  })();
  const terminateMixed = () => {
    interrupted = true;
    cleanupMixed().then(() => process.exit(143), error => {console.error(process.env.POWERCOMMSCADA_LOOP_COLLECTOR ? error.stack : error.message);process.exit(143);});
  };
  if (mixed) process.once("SIGTERM", terminateMixed);
  try {
    fixture = spawn(process.argv[2], [], {
      env: {...process.env, POWERCOMMSCADA_LOOP_ORIGIN: origin,
        POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD: bootstrapPassword},
      stdio: ["ignore", "pipe", "pipe"]
    });
    fixture.stderr.on("data", data => { fixtureLogs = (fixtureLogs + data).slice(-24000); });
    info = await new Promise((resolve, reject) => {
      let output = "";
      // This phase creates all versioned tables in a new disposable database.
      // It is separate from API, publication, snapshot and lease deadlines.
      const timeout = setTimeout(() => reject(new Error("Fixture startup timed out")), 180000);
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
    if (process.env.POWERCOMMSCADA_DRAINAGE_PUMP_EVIDENCE) {
      await control("forward-start");
      proxy.setSecureContext({key:fs.readFileSync(info.key),cert:fs.readFileSync(info.certificate)});
      const request = await require("playwright").request.newContext({baseURL:origin,ignoreHTTPSErrors:true});
      try {
        await require("./drainage_pump.cjs")({request, origin, control, until, devicePort:info.devicePort, secondaryDevicePort:info.secondaryDevicePort,
          bootstrapPassword, loginPassword, evidencePath:process.env.POWERCOMMSCADA_DRAINAGE_PUMP_EVIDENCE});
      } finally { await request.dispose(); }
      return;
    }
    const startupHealth = await (await fetch(`http://127.0.0.1:${info.httpPort}/api/v1/health`)).json();
    const pipelineHealth = startupHealth.checks.find(check => check.name === "data-pipeline");
    assert.ok(pipelineHealth, "production host exposes a single data-pipeline overview");
    for (const stage of ["forward-ingress", "realtime-storage", "raw-observation-transport",
      "point-checkpoints", "history-batches", "alarm-pipeline", "calculations"]) {
      const sampled = startupHealth.checks.find(check => check.name === stage);
      assert.ok(sampled, `pipeline stage ${stage} is registered`);
      assert.ok(pipelineHealth.detail.includes(`${stage}=${sampled.status}{${sampled.detail || ""}}`),
        `pipeline overview reuses the sampled ${stage} result`);
    }
    await control("forward-start");
    proxy.setSecureContext({key: fs.readFileSync(info.key), cert: fs.readFileSync(info.certificate)});
    browser = await chromium.launch({headless: true,
      executablePath: process.env.POWERCOMMSCADA_TEST_BROWSER || undefined});
    const context = await browser.newContext({ignoreHTTPSErrors: true});
    const page = await context.newPage();
    primaryPage = page;
    const pageErrors = [];
    page.on("pageerror", error => {pageErrors.push(error.message); console.error("Browser page error: " + error.message);});
    const clickApi = async (selector, path, method, statuses = [200]) => {
      const waiting = page.waitForResponse(response =>
        new URL(response.url()).pathname === path && response.request().method() === method);
      // Keep a failed click's outstanding response wait from masking its error
      // with an unhandled rejection when cleanup closes the browser context.
      void waiting.catch(() => {});
      await page.locator(selector).click();
      let response;
      try { response = await waiting; }
      catch (error) {
        if (process.env.POWERCOMMSCADA_CONTROL_BATCH2 === "1") {
          const directory = process.env.POWERCOMMSCADA_CONTROL_ARTIFACT_DIR;
          if (directory) {
            fs.mkdirSync(directory, {recursive: true});
            await page.screenshot({path: path.join(directory, "harness-failure.png")}).catch(() => {});
          }
        }
        throw new Error(`${method} ${path}: response not received; page errors=${JSON.stringify(pageErrors)}; ${error.message}`);
      }
      const body = await response.json();
      const fencedDispatch = ["/api/v1/publication-tasks/dispatch", "/api/v1/publication-tasks/reconcile",
        "/api/v1/publication-batches/dispatch", "/api/v1/publication-batches/reconcile"].includes(path)
        && statuses.includes(202) && response.status() === 503 && body.code === "SCOPE_RESULT_UNKNOWN";
      // Dispatch may already have closed the old security epoch. The callers
      // below query their original task ID; they never repeat this operation.
      assert.ok(statuses.includes(response.status()) || fencedDispatch,
        `${path}: ${response.status()} ${JSON.stringify(body)}`);
      return body;
    };
    const textIs = (selector, expected) => until(
      () => page.locator(selector).textContent(), value => value === expected, selector);
    const selectDevice = async id => {
      // Card names also include the draft badge, protocol and endpoint. Select
      // their stable ID text without depending on that presentation order.
      await page.locator('[aria-label="采集设备列表"]')
        .getByRole("button").filter({has: page.getByText(id, {exact: true})}).click();
    };
    const openDetails = async selector => {
      if (selector === "#ops-alarm-tools") await page.locator("#ops-tab-alarms").click();
      const details = page.locator(selector);
      if (await details.getAttribute("open") === null)
        await details.locator("summary").first().click();
    };
    const readRuntimePointStatus = async targetPage => {
      const row = runtimePointRow(targetPage, pointName);
      return await row.isVisible() ? (await row.getAttribute("aria-label")).split("，").at(-1) : null;
    };
    const waitForRuntimePoint = (targetPage = page, matches = value => value === "当前有效") =>
      until(() => readRuntimePointStatus(targetPage), matches, "published point table status");
    const waitForStaleRuntimePoint = () => waitForRuntimePoint(page, value => /陈旧|通道已断线|流已失效/.test(value));
    const verifyRuntimeRevision = async (targetPage, revision) => {
      const row = await openRuntimePointTable(targetPage, pointName);
      await waitForRuntimePoint(targetPage);
      await row.getByRole("button", {name:pointName, exact:true}).click();
      const details = targetPage.getByRole("region", {name:"点位详情", exact:true});
      await details.getByText("高级信息与稳定 ID", {exact:true}).click();
      await details.getByText(revision, {exact:true}).waitFor();
      await details.getByRole("button", {name:"关闭点位详情"}).click();
    };
    const waitForReauthorizedCurrentPoint = async (targetPage = page) => {
      // Reopen the authorized point table if the shell cleared the old view.
      await until(async () => {
        const revalidate = targetPage.getByRole("button", {name:"重新核验并读取", exact:true});
        if (await revalidate.isVisible()) {
          await revalidate.click();
          await openRuntimePointTable(targetPage, pointName);
        } else if (await targetPage.getByRole("table", {name:"采集与转发通道详情"}).isVisible()) {
          await openRuntimePointTable(targetPage, pointName);
        }
        return readRuntimePointStatus(targetPage);
      }, value => value === "当前有效", "authorized point table after process restart", 30000);
    };
    const showDetailedEngineering = async () => {
      const detailed=page.getByRole('button',{name:'详细配置',exact:true});
      const projectSelect=page.locator('#project-select');
      try { await until(async()=>{
        const loaded=await projectSelect.locator('option[value="default-project"]').count()>0;
        if(loaded&&await projectSelect.isVisible()&&await projectSelect.isEnabled())return true;
        if(await detailed.isVisible()&&await detailed.isEnabled())await detailed.click();
        return loaded&&await projectSelect.isVisible()&&await projectSelect.isEnabled();
      },ready=>ready,'loaded engineering setup or detailed view'); } catch(error) {
        console.error('Engineering entry diagnostic: '+JSON.stringify(await page.evaluate(()=>({path:location.pathname,body:document.body.innerText.slice(0,4000),surfaceCount:document.querySelectorAll('.scada-native-surface').length,projects:[...document.querySelectorAll('#project-select option')].map(item=>({value:item.value,text:item.textContent})),layouts:[...document.querySelectorAll('#engineering-layout,#engineering-setup-root')].map(item=>({id:item.id,hidden:item.hidden,display:getComputedStyle(item).display}))}))));
        console.error('Browser errors: '+JSON.stringify(pageErrors)); throw error;
      }
      await projectSelect.waitFor({state:'visible'});
    };
    const enterRestoredWorkspace = async (targetPage, entryPath) => {
      // The current shell can resume the unique project directly. Otherwise
      // choose the visible server-authorized workspace link.
      await until(async()=>{
        const reconnect=targetPage.getByRole('button',{name:'重新连接',exact:true});
        if(await reconnect.isVisible()&&await reconnect.isEnabled()){await reconnect.click();return false;}
        const current=new URL(targetPage.url()).pathname;
        if(current===entryPath)return true;
        const entry=targetPage.locator(`a[href="${entryPath}"]:visible`).first();
        if(await entry.isVisible()){await entry.click();return false;}
        return false;
      },Boolean,'authorized restored workspace '+entryPath,30000);
      await targetPage.waitForURL(url=>url.pathname===entryPath);
    };
    const showPublication = async () => {
      await until(async()=>{
        // A security epoch change remounts the workspace. Recover its original
        // project and pending request through visible controls before reading
        // the receipt; never repeat the dispatch to recover the page.
        const revalidate = page.getByRole("button", {name:"重新核验并读取", exact:true});
        const reconnect=page.getByRole('button',{name:'重新连接',exact:true});
        if(await reconnect.isVisible()&&await reconnect.isEnabled()){await reconnect.click();return false;}
        const entry=page.locator('#workspace-list a[href="/engineering"]');
        if(new URL(page.url()).pathname==='/workspaces'&&await entry.isVisible()){await entry.click();return false;}
        if(await revalidate.isVisible()&&await revalidate.isEnabled()){
          await revalidate.click();return false;
        }
        if(await page.locator('#publication-batch-operation').isVisible())return true;
        const detailed=page.getByRole('button',{name:'详细配置',exact:true});
        if(await detailed.isVisible()&&await detailed.isEnabled())await detailed.click();
        const project=page.locator('#project-select');
        if(await project.isVisible()&&await project.isEnabled()&&await project.locator('option[value="default-project"]').count()
          &&await project.inputValue()!=='default-project')await project.selectOption('default-project');
        const nav=page.locator('#engineering-nav-publication');
        if(await nav.isVisible()&&await nav.isEnabled()){await nav.click();return true;}
        return false;
      },Boolean,'visible original publication context after security revalidation',30000);
      await openDetails("#publication-advanced");
    };
    const status = () => control("status");
    const forwardingEnabled=process.env.POWERCOMMSCADA_LOOP_FORWARDING === "1";
    const equipmentScopeEnabled=process.env.POWERCOMMSCADA_LOOP_EQUIPMENT_SCOPE === "1";
    const equipmentScope=equipmentScopeEnabled?require("./equipment_scope_scenario.cjs"):null;
    const projectTemplates=process.env.POWERCOMMSCADA_LOOP_PROJECT_TEMPLATES === "1"
      ? require("./project_template_scenario.cjs") : null;
    const calculations=process.env.POWERCOMMSCADA_LOOP_CALCULATIONS === "1"
      ? require("./calculation_scenario.cjs") : null;
    const observationMono=process.env.POWERCOMMSCADA_LOOP_OBSERVATION_MONO === "1"
      ? require("./observation_mono_scenario.cjs") : null;
    const forwarded = async (expected,after=0) => until(status, value => value.forwardingSamples?.some(sample =>
      sample.ordinal>after && sample.key==="center.forwarded.position" && sample.value===expected
      && sample.sourceTime==="2026-09-26T12:00:00.345Z" && sample.validity===0 && !sample.test && !sample.substituted && !sample.oldData),
      "actual native UDP forwarding retains source value, quality and source timestamp",20000);
    const pointQuery = "projectId=default-project&nodeId=loop-node&pointId=loop-point";
    const readPoint = async (pointId = "loop-point") => {
      try {
        const response = await context.request.get(`${origin}/api/v1/realtime/points/latest?${pointQuery.replace("pointId=loop-point", `pointId=${pointId}`)}`,
          {timeout: 3000});
        return {status: response.status(), ...await response.json()};
      } catch { return {status: 0}; }
    };
    const readPublication = async publicationId => {
      const response = await context.request.get(`${origin}/api/v1/publication-tasks?projectId=default-project&publicationId=${publicationId}`);
      const body = await response.json();
      if (response.status() === 403 && body.code === "SCOPE_CHANGED") {
        console.log(`READ RETRY ${publicationId}: ${JSON.stringify(body)}`);
        return "scope_changed"; // reread the same task; never repeat a dispatch
      }
      assert.equal(response.status(), 200, `publication ${publicationId}: ${JSON.stringify(body)}`);
      return body.status;
    };

    const alarmsEnabled = process.env.POWERCOMMSCADA_LOOP_ALARMS === "1";
    const readAlarm = async () => {
      const response = await context.request.get(`${origin}/api/v1/alarms/states?projectId=default-project&ruleId=loop-alarm`);
      const body = await response.json();
      if (response.status() !== 200) {
        for (const field of ["states", "record", "configRevision", "events", "rules"])
          assert.equal(Object.hasOwn(body, field), false, `rejected alarm read must omit ${field}`);
        return {status: response.status(), code: body.code};
      }
      const health = !body.states.length ? await (await context.request.get(`${origin}/api/v1/health`)).json() : undefined;
      return {status: 200, configRevision: body.configRevision, record: body.states[0], health};
    };

    await page.goto(`${origin}/login`);
    await page.locator("#password").fill(bootstrapPassword);
    const firstLogin = await clickApi("#login-button", "/api/v1/auth/login", "POST");
    let login=firstLogin;
    if(firstLogin.user.passwordChangeRequired){
      assert.equal(firstLogin.availableWorkspaces.length, 0);
      await page.locator("#current-password").fill(bootstrapPassword);
      await page.locator("#new-password").fill(loginPassword);
      await page.locator("#confirm-password").fill(loginPassword);
      await clickApi("#save-password-button", "/api/v1/auth/password", "POST");
      await page.locator("#password").fill(loginPassword);
      login=await clickApi("#login-button", "/api/v1/auth/login", "POST");
    }else loginPassword=bootstrapPassword;
    assert.equal(login.user.passwordChangeRequired, false);
    assert.equal(login.availableWorkspaces.length, 3);
    assert.ok((await context.cookies()).some(cookie => cookie.secure && cookie.httpOnly && cookie.sameSite === "Strict"));
    if (alarmsEnabled) {
      const cookie = (await context.cookies()).find(value => value.name === "__Secure-PowerCommSCADA-Session");
      assert.ok(cookie && cookie.path === "/api", "one authenticated session covers v1 and v2");
      // Reproduce a browser opened before the cookie-path upgrade, using only
      // its already server-issued token. The normal me request must migrate it.
      await context.clearCookies({name: cookie.name});
      await context.addCookies([{...cookie, path: "/api/v1"}]);
    }
    if (mixed || process.env.POWERCOMMSCADA_LOOP_COLLECTOR === "1") {
      await enterRestoredWorkspace(page, "/engineering");
      const {configure, publish} = require("./capacity_setup.cjs")({context, origin, login});
      const createdPoint = await configure(info.devicePort);
      const scenario = {page, context, origin, login, createdPoint, publish,
        readPublication, readPoint, status, control, until};
      if (mixed) {
        await require("./auxiliary_mixed_scenario.cjs").run({...scenario, browser, loginPassword, enterRestoredWorkspace});
        assert.deepEqual(pageErrors, []);
      } else {
        await require("./collector_scenario.cjs").run({...scenario,
          enterRestoredWorkspace: path => enterRestoredWorkspace(page, path)});
      }
      return;
    }
    await page.locator('a[href="/engineering"]').click();
    await showDetailedEngineering();
    await page.locator("#project-select").selectOption("default-project");
    await page.reload();
    await enterRestoredWorkspace(page, "/engineering");
    await showDetailedEngineering();
    if (alarmsEnabled) {
      await until(async () => (await context.cookies()).filter(cookie => cookie.name === "__Secure-PowerCommSCADA-Session"),
        cookies => cookies.length === 1 && cookies[0].path === "/api", "authenticated me migrates the legacy cookie path without duplicates");
    }
    await openDetails("#engineering-draft-selector");
    await page.locator("#draft-create-id").fill("loop-revision");
    await page.locator("#draft-create-note").fill("isolated first-publication acceptance");
    await clickApi("#draft-create-button", "/api/v1/draft-revisions", "POST", [201]);

    await until(() => page.locator("#draft-channel-revision").inputValue(),
      value => value === "loop-revision", "created draft selects the acquisition context");
    assert.notEqual(await page.locator("#draft-channel-revision").getAttribute("readonly"), null,
      "the acquisition revision comes from the shared draft context");
    await clickApi("#draft-channel-check", "/api/v1/draft-channels/list", "GET");
    await page.locator("#draft-channel-new").click();
    for (const [selector, value] of Object.entries({"#draft-channel-id": "loop-channel",
      "#draft-channel-node": "loop-node", "#draft-channel-remoteAddress": "127.0.0.1",
      "#draft-channel-port": String(info.devicePort)}))
      await page.locator(selector).fill(value);
    await openDetails("details.pc-channel-advanced");
    await page.locator("#draft-channel-reconnectIntervalMs").fill("100");
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-channel-stationTimeZone").fill("UTC");
    await page.locator("#draft-channel-enabled").check();
    const createdChannel = await clickApi("#draft-channel-create", "/api/v1/draft-channels", "POST", [201]);
    const channelQuery = "projectId=default-project&revisionId=loop-revision";
    const channelList = await until(async () => {
      const response = await context.request.get(`${origin}/api/v1/draft-channels/list?${channelQuery}`);
      assert.equal(response.status(), 200);
      return response.json();
    }, value => value.channels.length === 1, "created channel listed");
    assert.equal(channelList.revisionRowVersion, "2");
    assert.equal(channelList.channels[0].channelId, "loop-channel");
    await page.locator("#draft-channel-edit").click();
    await openDetails("details.pc-channel-advanced");
    await page.locator("#draft-channel-reconnectIntervalMs").fill("200");
    const editedChannel = await clickApi("#draft-channel-create", "/api/v1/draft-channels", "PUT");
    assert.equal(editedChannel.rowVersion, "2");
    assert.equal(editedChannel.iec104Client.reconnectIntervalMs, 200);
    const staleChannel = await context.request.put(`${origin}/api/v1/draft-channels`, {
      headers: {"Origin": origin, "X-CSRF-Token": login.csrfToken},
      data: {schemaVersion: "1", projectId: "default-project", revisionId: "loop-revision",
        channelId: createdChannel.channelId, nodeId: createdChannel.nodeId,
        expectedRevisionRowVersion: "2", expectedChannelRowVersion: "1",
        enabled: createdChannel.enabled, iec104Client: createdChannel.iec104Client}
    });
    assert.equal(staleChannel.status(), 409, "stale channel edit must not overwrite draft");
    assert.equal((await status()).clients, 0, "editing channel draft must not connect device");
    await page.locator("#draft-channel-new").click();
    for (const [selector, value] of Object.entries({"#draft-channel-id": "loop-unused",
      "#draft-channel-node": "loop-node", "#draft-channel-remoteAddress": "127.0.0.1"}))
      await page.locator(selector).fill(value);
    const unusedChannel = await clickApi("#draft-channel-create", "/api/v1/draft-channels", "POST", [201]);
    let deleteRequests = 0;
    page.on("request", request => {if (request.method() === "DELETE" && new URL(request.url()).pathname === "/api/v1/draft-channels") deleteRequests++;});
    await page.locator("#draft-channel-delete").click();
    await page.locator("#draft-channel-delete-cancel").click();
    assert.equal(deleteRequests, 0, "cancel must leave the draft intact");
    await page.locator("#draft-channel-delete").click();
    const beforeConcurrentDelete = await (await context.request.get(`${origin}/api/v1/draft-channels/list?${channelQuery}`)).json();
    const concurrentEdit = await context.request.put(`${origin}/api/v1/draft-channels`, {
      headers: {"Origin": origin, "X-CSRF-Token": login.csrfToken},
      data: {schemaVersion: "1", projectId: "default-project", revisionId: "loop-revision",
        channelId: unusedChannel.channelId, nodeId: unusedChannel.nodeId,
        expectedRevisionRowVersion: beforeConcurrentDelete.revisionRowVersion,
        expectedChannelRowVersion: unusedChannel.rowVersion, enabled: false,
        iec104Client: {...unusedChannel.iec104Client, port: 2405}}
    });
    assert.equal(concurrentEdit.status(), 200);
    const conflictDelete = await clickApi("#draft-channel-delete-confirm", "/api/v1/draft-channels", "DELETE", [409]);
    assert.equal(conflictDelete.code, "DRAFT_CHANNEL_CONFLICT");
    await until(() => page.locator("#draft-channel-version").inputValue(), value => value === "", "delete conflict clears CAS");
    await clickApi("#draft-channel-check", "/api/v1/draft-channels/list", "GET");
    await selectDevice("loop-unused");
    await page.locator("#draft-channel-delete").click();
    const deleted = await clickApi("#draft-channel-delete-confirm", "/api/v1/draft-channels", "DELETE");
    assert.equal(deleted.deleted, true);
    const afterDelete = await until(async () => {
      const response = await context.request.get(`${origin}/api/v1/draft-channels/list?${channelQuery}`);
      return response.json();
    }, value => value.channels.length === 1, "deleted channel absent from list");
    assert.equal(afterDelete.revisionRowVersion, deleted.revisionRowVersion);
    assert.equal(afterDelete.channels[0].channelId, "loop-channel");
    assert.equal((await status()).clients, 0, "draft deletion must not connect or change the running device");
    await selectDevice("loop-channel");
    const emptyPointList = await clickApi("#draft-point-check", "/api/v1/draft-points/list", "GET");
    assert.equal(emptyPointList.points.length, 0);
    await page.locator("#draft-point-new").click();
    for (const [selector, value] of Object.entries({"#draft-point-id": "loop-point",
      "#draft-point-name": pointName, "#draft-point-binding": "loop-binding",
      "#draft-point-ioa": "1001"}))
      await page.locator(selector).fill(value);
    assert.equal(await page.locator("#draft-point-channel").inputValue(), "loop-channel",
      "the selected acquisition device supplies the new point's source channel");
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-type-id").selectOption("30");
    await page.locator("#draft-point-enabled").check();
    await page.locator("#draft-point-history").check();
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-history-source").selectOption("events");
    const createdPoint = await clickApi("#draft-point-create", "/api/v1/draft-points", "POST", [201]);
    if (process.env.POWERCOMMSCADA_LOOP_RTDB_POINTS) {
      await require("./auxiliary_rtdb_scenario.cjs").run({page,context,origin,login,createdPoint,clickApi,
        showPublication,readPublication,readPoint,status,control,until,
        timings:()=>{
          if(!(process.env.QT_LOGGING_RULES||"").includes("powercommscada.recovery"))return [];
          return [info.scadaLog,info.forwardLog].flatMap(filename=>{
            const fd=fs.openSync(filename,"r");
            try{const size=fs.fstatSync(fd).size,bytes=Buffer.alloc(Math.min(size,32768));
              fs.readSync(fd,bytes,0,bytes.length,size-bytes.length);
              return bytes.toString("utf8").split("\n").filter(line=>/RECOVERY_(INPUT|INBOX)_TIMING|OBSERVATION_TRANSPORT_TIMING/.test(line)).slice(-64);
            }finally{fs.closeSync(fd);}
          });
        },
        enterRestoredWorkspace:async destination=>{await page.goto(`${origin}${destination}`);await enterRestoredWorkspace(page,destination);}});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    const expectedHistoryPolicy = {schemaVersion: 1, onValueChange: true, onQualityChange: true,
      periodicMillis: null, maximumGapMillis: null, floatDeadband: 0,
      inputSource: process.env.POWERCOMMSCADA_LOOP_EVENTS === "1" ? "events" : "realtime"};
    assert.deepEqual(createdPoint.historyPolicy, expectedHistoryPolicy);
    const pointList = await clickApi("#draft-point-check", "/api/v1/draft-points/list", "GET");
    assert.equal(pointList.points.length, 1);
    assert.equal(pointList.points[0].pointId, "loop-point");
    assert.deepEqual(pointList.points[0].iec104Inputs, createdPoint.iec104Inputs);
    assert.deepEqual(pointList.points[0].historyPolicy, expectedHistoryPolicy);
    await page.getByRole("button", {name: createdPoint.name, exact: true}).click();
    await page.getByRole("dialog", {name: `编辑点 · ${createdPoint.name}`, exact: true}).waitFor({state: "visible"});
    assert.notEqual(await page.locator("#draft-point-id").getAttribute("readonly"), null,
      "editing must retain the stable logical point ID");
    assert.equal(await page.locator("#draft-point-type").isDisabled(), true,
      "an existing logical point type must remain stable");
    await page.locator("#draft-point-name").fill("模拟开关（已编辑）");
    const editedPoint = await clickApi("#draft-point-create", "/api/v1/draft-points", "PUT");
    assert.equal(editedPoint.pointId, createdPoint.pointId);
    assert.equal(editedPoint.type, createdPoint.type);
    assert.equal(editedPoint.name, "模拟开关（已编辑）");
    assert.equal(editedPoint.rowVersion, "2");
    assert.deepEqual(editedPoint.iec104Inputs, createdPoint.iec104Inputs,
      "editing descriptive fields must preserve every input binding");
    assert.deepEqual(editedPoint.historyPolicy, expectedHistoryPolicy,
      "editing must retain the complete history policy and input source");
    const stalePoint = await context.request.put(`${origin}/api/v1/draft-points`, {
      headers: {"Origin": origin, "X-CSRF-Token": login.csrfToken},
      data: {schemaVersion: "1", projectId: createdPoint.projectId, revisionId: createdPoint.revisionId,
        pointId: createdPoint.pointId, type: createdPoint.type, name: createdPoint.name, unit: createdPoint.unit,
        expectedRevisionRowVersion: pointList.revisionRowVersion, expectedPointRowVersion: createdPoint.rowVersion,
        iec104Inputs: createdPoint.iec104Inputs, historyPolicy: createdPoint.historyPolicy}
    });
    assert.equal(stalePoint.status(), 409, "stale point edit must not overwrite the draft");
    let bindingPutRequests = 0;
    page.on("request", request => {
      if (request.method() === "PUT" && new URL(request.url()).pathname === "/api/v1/draft-points")
        bindingPutRequests++;
    });
    const assertBindingOwner = owner => {
      assert.equal(owner.projectId, createdPoint.projectId);
      assert.equal(owner.revisionId, createdPoint.revisionId);
      assert.equal(owner.pointId, editedPoint.pointId, "binding writes retain the logical point ID");
      assert.equal(owner.type, editedPoint.type, "binding writes retain the logical point type");
      assert.equal(owner.name, editedPoint.name, "binding writes retain point metadata");
      assert.equal(owner.unit, editedPoint.unit);
      assert.deepEqual(owner.historyPolicy, expectedHistoryPolicy,
        "binding writes retain the complete history policy and input source");
    };
    await openDetails("details.pc-acquisition-bindings");
    await clickApi("#draft-binding-check", "/api/v1/draft-points/list", "GET");
    const bindingOwners = await clickApi("#draft-binding-check", "/api/v1/draft-points/list", "GET");
    assert.equal(bindingOwners.points.length, 1);
    assert.deepEqual(bindingOwners.points[0].iec104Inputs, createdPoint.iec104Inputs);
    await page.getByRole("button", {name: "loop-binding", exact: true}).click();
    await page.locator("#draft-binding-edit").click();
    assert.notEqual(await page.locator("#draft-binding-id").getAttribute("readonly"), null,
      "editing retains the input binding ID");
    assert.equal(await page.locator("#draft-binding-point-select").isDisabled(), true,
      "editing retains the owning logical point");
    await page.locator("#draft-binding-ioa").fill("1003");
    await page.locator("#draft-binding-cancel").click();
    assert.equal(bindingPutRequests, 0, "canceling a binding edit must not write the draft");
    await page.locator("#draft-binding-edit").click();
    assert.equal(await page.locator("#draft-binding-ioa").inputValue(), "1001",
      "canceling discards the unsaved address change");
    await page.locator("#draft-binding-enabled").uncheck();
    const disabledBindingOwner = await clickApi("#draft-binding-save", "/api/v1/draft-points", "PUT");
    assertBindingOwner(disabledBindingOwner);
    const disabledInputs = createdPoint.iec104Inputs.map(input => ({...input, enabled: false}));
    assert.deepEqual(disabledBindingOwner.iec104Inputs, disabledInputs);
    const disabledBindingList = await clickApi("#draft-binding-check", "/api/v1/draft-points/list", "GET");
    assert.deepEqual(disabledBindingList.points[0].iec104Inputs, disabledInputs,
      "the channel filter retains disabled input references");
    await page.locator("#draft-binding-new").click();
    assert.equal(await page.locator("#draft-binding-point-select").inputValue(), "loop-point");
    await page.locator("#draft-binding-id").fill("loop-temp");
    assert.equal(await page.locator("#draft-binding-channel").inputValue(), "loop-channel",
      "the selected acquisition device supplies the new binding's channel");
    await page.locator("#draft-binding-ioa").fill("1002");
    await page.locator("#draft-binding-type-id").selectOption(String(createdPoint.iec104Inputs[0].typeId));
    await page.locator("#draft-binding-enabled").uncheck();
    const addedBindingOwner = await clickApi("#draft-binding-save", "/api/v1/draft-points", "PUT");
    assertBindingOwner(addedBindingOwner);
    const temporaryInput = {bindingId: "loop-temp", channelId: "loop-channel", ioa: 1002,
      typeId: createdPoint.iec104Inputs[0].typeId, enabled: false};
    assert.deepEqual(addedBindingOwner.iec104Inputs, [...disabledInputs, temporaryInput],
      "adding one input retains all existing inputs");
    await page.locator("#draft-binding-delete").click();
    await page.locator("#draft-binding-delete-cancel").click();
    assert.equal(bindingPutRequests, 2, "canceling removal must not write the draft");
    await page.locator("#draft-binding-delete").click();
    const removedBindingOwner = await clickApi("#draft-binding-delete-confirm", "/api/v1/draft-points", "PUT");
    assertBindingOwner(removedBindingOwner);
    assert.deepEqual(removedBindingOwner.iec104Inputs, disabledInputs,
      "removing one input retains the logical point and all other inputs");
    await page.getByRole("button", {name: "loop-binding", exact: true}).click();
    await page.locator("#draft-binding-edit").click();
    await page.locator("#draft-binding-enabled").check();
    const restoredBindingOwner = await clickApi("#draft-binding-save", "/api/v1/draft-points", "PUT");
    assertBindingOwner(restoredBindingOwner);
    assert.deepEqual(restoredBindingOwner.iec104Inputs, createdPoint.iec104Inputs,
      "the original complete input configuration is restored before publication");
    assert.equal(bindingPutRequests, 4);
    assert.equal((await status()).clients, 0, "binding draft edits must not start device collection");
    const referencedPage = await clickApi("#draft-channel-check", "/api/v1/draft-channels/list", "GET");
    await selectDevice("loop-channel");
    await page.locator("#draft-channel-delete").click();
    const refusedDelete = await clickApi("#draft-channel-delete-confirm", "/api/v1/draft-channels", "DELETE", [409]);
    assert.equal(refusedDelete.code, "DRAFT_CHANNEL_REFERENCED");
    await until(() => page.locator("#draft-channel-message").textContent(), value => value.includes("输入绑定"), "reference conflict shown");
    const afterRefusal = await (await context.request.get(`${origin}/api/v1/draft-channels/list?${channelQuery}`)).json();
    assert.equal(afterRefusal.revisionRowVersion, referencedPage.revisionRowVersion);
    assert.equal(afterRefusal.channels.length, 1);
    assert.equal((await status()).clients, 0, "draft must not connect the device");
    assert.equal((await readPoint()).status, 403, "missing trusted security graph is fail closed");

    if (process.env.POWERCOMMSCADA_LOOP_EQUIPMENT === "1") {
      await require("./equipment_scenario.cjs").createDraft({page, context, origin, clickApi, until});
      if(projectTemplates)await projectTemplates.createDraft({page,context,origin,clickApi,until});
      if(equipmentScope)await equipmentScope.createDraft({page,context,origin,clickApi,until});
      assert.equal((await status()).clients, 0, "equipment draft must not start collection");
    }
    if(process.env.POWERCOMMSCADA_CONTROL_SIMULATION==="1")await require("./control_scenario.cjs").createDraft({page,context,origin,clickApi,until});
    if(observationMono)await observationMono.createDraft({page,context,origin,clickApi,until});
    if(forwardingEnabled){
      await require("./forwarding_scenario.cjs").createDraft({page,context,origin,clickApi,until,forwardingUdpPort:info.forwardingUdpPort});
      const dormant=await status();assert.equal(dormant.clients,0);assert.equal(dormant.forwardingReceived,0,"saving forwarding draft must not transmit");
    }
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.setViewportSize({width: 1600, height: 1200});
      await page.locator("#engineering-nav-screens").click();
      await page.getByRole("button", {name: "新建画面", exact: true}).click();
      const newScene = page.locator("form.sc-new");
      await newScene.locator(".sc-new-advanced > summary").click();
      await newScene.getByLabel("新建画面 ID", {exact: true}).fill("loop-screen");
      await newScene.getByLabel("新建画面名称", {exact: true}).fill("10kV 主接线监控图");
      await newScene.getByRole("button", {name: "创建", exact: true}).click();
      assert.ok(await page.locator("#screen-management-root svg.sc-scene").isVisible());
      await page.locator('#screen-management-root [data-element-kind="breaker"]').first().click();
      await page.locator(".sc-properties").getByRole("button", {name: "配置点位与状态 →", exact: true}).click();
      await clickApi(".sc-properties button:has-text('刷新点目录')", "/api/v1/screens/points", "GET");
      await page.locator("#screen-management-root").getByLabel("绑定逻辑点", {exact: true}).selectOption(JSON.stringify(["loop-point", "loop-node"]));
      const storedScreen = await clickApi("button.sc-primary:has-text('保存草稿')", "/api/v1/screens/draft", "PUT");
      assert.equal(storedScreen.scene.screenId, "loop-screen");
      assert.equal(storedScreen.scene.elements.filter(element => element.binding).length, 1);
      assert.equal(await page.locator("#screen-management-root").getByLabel("绑定逻辑点", {exact: true}).inputValue(), JSON.stringify(["loop-point", "loop-node"]), "saved binding remains selected while picker pages reload");
      assert.equal((await status()).clients, 0, "saving graphics must not start collection");
      const beforePublish = await context.request.get(`${origin}/api/v1/screens/published?projectId=default-project&screenId=loop-screen`);
      assert.equal(beforePublish.status(), 403, "a draft has no trusted runtime security graph");
      const unpublishedScreen = await beforePublish.json();
      assert.equal(unpublishedScreen.code, "SCOPE_CHANGED");
      for (const key of ["scene", "screens", "revisionId", "rowVersion", "revisionRowVersion"])
        assert.equal(key in unpublishedScreen, false, "closed runtime screen response exposes no scene or revision payload");
      await page.getByRole("button", {name: "只读预览", exact: true}).click();
      assert.ok(await page.locator(".sc-preview").isVisible());
      assert.equal(await page.locator(".sc-palette").getByRole("button", {name: "断路器", exact: true}).isDisabled(), true);
      await page.getByRole("button", {name: "返回编辑", exact: true}).click();
      const graphicsDir = process.env.POWERCOMMSCADA_SCREEN_ARTIFACT_DIR || "/tmp/powercommscada-screen-browser";
      fs.mkdirSync(graphicsDir, {recursive: true});
      await page.locator("#screen-management-root").screenshot({path: `${graphicsDir}/editor.png`});
      console.log("PASS: real browser scene template → point selector → MySQL draft save → isolated preview");
      if (process.env.POWERCOMMSCADA_LOOP_CAD === "1")
        await require("./cad_layout_scenario.cjs").createDraft({page, context, origin, clickApi, until});
    }

    if (alarmsEnabled) {
      await page.locator("#engineering-nav-alarms").click();
      const editor = page.locator("#alarm-management-root");
      await editor.getByRole("button", {name: "新建规则", exact: true}).click();
      for (const [label, value] of Object.entries({"规则 ID": "loop-alarm", "规则版本": "v1",
        "逻辑点 ID": "loop-point", "负责节点 ID": "loop-node", "采集通道 ID": "loop-channel", "输入绑定 ID": "loop-binding"}))
        await editor.getByLabel(label, {exact: true}).fill(value);
      const saved = await clickApi("#alarm-management-root button:has-text('保存草稿')", "/api/v1/alarms/draft", "PUT");
      assert.equal(saved.record.rule.ruleId, "loop-alarm");
      assert.equal(saved.record.rule.kind, "booleanEquals");
      assert.equal(saved.record.enabled, true);
      assert.equal((await status()).clients, 0, "alarm draft save must not start collection");
      const unpublishedAlarm = await readAlarm();
      assert.deepEqual(unpublishedAlarm, {status: 403, code: "ALARM_ACCESS_DENIED"},
        "unpublished alarm has no current trusted scope and exposes no runtime state");
      const installationResponse = await context.request.get(
        `${origin}/api/v2/equipment/scope-installation?projectId=default-project`);
      assert.equal(installationResponse.status(), 200);
      const installation = await installationResponse.json();
      assert.equal(installation.state, "awaiting_publication");
      assert.equal(installation.runtimeReady, false);
      assert.equal(installation.scopeGraphVersion, "0");
      assert.equal(installation.revisionId, "");
      assert.equal(installation.pendingPublicationId, "");
      console.log("PASS: real browser alarm draft → typed binding validation → no runtime activation before publish");
    }

    if(calculations){
      await calculations.createDraft({page,context,origin,clickApi,until,info,control});
      if(process.env.POWERCOMMSCADA_LOOP_CALCULATIONS_DRAFT_ONLY==="1")return;
      await showPublication();
      await calculations.publish({page,context,origin,clickApi,until,showPublication});
      await calculations.verifyPublished({page,context,origin,clickApi,until,control,status,showPublication,
        enterRestoredWorkspace:async destination=>{await page.goto(`${origin}${destination}`);await enterRestoredWorkspace(page,destination);}});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    if(equipmentScope)await equipmentScope.preparePublication({page,context,origin,until},"loop-revision","first");
    await showPublication();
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
    await until(() => readPublication("loop-publication"), value => value === "completed", "durable publication completion");
    await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
    await until(status, value => value.clients === 1, "exactly one collector");
    const initialValue=observationMono||process.env.POWERCOMMSCADA_AUTOMATIC_TRIGGER==='alarm'?false:true;
    await control("update", {value: initialValue});
    if (process.env.POWERCOMMSCADA_CONTROL_FEEDBACK === "1")
      await control("update", {ioa: 1002, value: false});
    await until(readPoint, value => value.availability === "current"
      && value.point?.value.value === initialValue, "first live snapshot");
    await page.goto(`${origin}/ops`);
    await enterRestoredWorkspace(page, "/ops");
    if (process.env.POWERCOMMSCADA_LOOP_DIAGNOSTICS === "1")
      await require("./point_diagnostics_scenario.cjs").verifyPublished({page, context, origin, clickApi, until});
    if(process.env.POWERCOMMSCADA_CONTROL_SIMULATION==="1")await require("./control_scenario.cjs").verifyPublished({page,context,origin,clickApi,until,control});
    if(process.env.POWERCOMMSCADA_AUTOMATIC_SCENES==="1")return;
    if(process.env.POWERCOMMSCADA_CONTROL_PROTOCOL==="1"){
      await control("forward-stop");await control("scada-stop");await control("scada-start");
      const restored=await until(readPoint,value=>value.status===200,"protocol test SCADA restart");
      assert.equal(restored.availability,"stale");
      await control("forward-start");await until(status,value=>value.clients===1,"protocol test Forward restart");
      await control("update",{value:true});await until(readPoint,value=>value.availability==="current","protocol test resynchronization");
      await require("./control_scenario.cjs").verifyRetained({context,origin,control});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    if(forwardingEnabled){await require("./forwarding_scenario.cjs").verifyPublished({page,context,origin});await forwarded(true);}
    if (process.env.POWERCOMMSCADA_LOOP_EQUIPMENT === "1") {
      await require("./equipment_scenario.cjs").verifyPublished({page, context, origin, clickApi, until});
    }
    if(projectTemplates){
      await projectTemplates.verifyPublished({page,context,origin,until,control});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    if(process.env.POWERCOMMSCADA_LOOP_HISTORY_GOVERNANCE === '1'){
      await require('./history_governance_scenario.cjs').verifyPublished({page,context,origin,clickApi,until,control});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    if(observationMono){
      await observationMono.verifyPublished({page,context,origin,clickApi,until,control,status,
        enterRestoredWorkspace:async destination=>{await page.goto(`${origin}${destination}`);await enterRestoredWorkspace(page,destination);}});
      assert.deepEqual(pageErrors,[]);
      return;
    }
    if(equipmentScope)await equipmentScope.verifyPublished({page,context,origin,clickApi,until});
    let acknowledgedOccurrence = "";
    let recoveredEvidenceIds = [];
    let retainedAnchorIds = [];
    let retainedReplayQuery = null;
    let retainedReplayIds = [];
    let retainedReplayCheckpoints = [];
    let retainedAlarmHistoryQuery = null;
    let retainedAlarmHistoryIds = [];
    if (alarmsEnabled) {
      await until(readAlarm, value => value.record?.state.synchronized, "published alarm consumer synchronized");
      await control("update", {value: false});
      await until(readAlarm, value => value.record?.state.synchronized && !value.record.state.active, "normal alarm baseline");
      await control("update", {value: true});
      const active = await until(readAlarm, value => value.record?.state.synchronized && value.record.state.active && !value.record.state.acknowledged, "real input activates alarm");
      acknowledgedOccurrence = active.record.state.occurrenceId;
      await openDetails("#ops-alarm-tools");
      const runtime = page.locator("#alarm-runtime-root");
      await runtime.getByLabel("工程 ID", {exact: true}).fill("default-project");
      await clickApi("#alarm-runtime-root button:has-text('查询告警')", "/api/v1/alarms/states", "GET");
      const ack = await clickApi("#alarm-runtime-root button:text-is('确认')", "/api/v1/alarms/ack", "POST");
      assert.equal(ack.record.state.active, true, "acknowledgement does not recover the device");
      assert.equal(ack.record.state.acknowledged, true);
      assert.equal(ack.record.state.occurrenceId, acknowledgedOccurrence);
      assert.ok(ack.record.state.acknowledgedBy);
      const events = await clickApi("#alarm-runtime-root button:text-is('记录')", "/api/v1/alarms/events", "GET");
      assert.ok(events.events.some(event => event.transition.kind === "activated"));
      assert.ok(events.events.some(event => event.transition.kind === "acknowledged" && event.transition.operatorId === ack.record.state.acknowledgedBy));
      console.log("PASS: published alarm → real live activation → current authorized browser acknowledgement → persisted transitions");
    }
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.locator("#ops-tab-screen").click();
      await clickApi('#screen-runtime-root [aria-label="读取已发布画面"]', "/api/v1/screens/published", "GET");
      const waitingScreen = page.waitForResponse(response => new URL(response.url()).pathname === "/api/v1/screens/published" && new URL(response.url()).searchParams.get("screenId") === "loop-screen");
      await page.getByLabel("已发布画面", {exact: true}).selectOption("loop-screen");
      assert.equal((await waitingScreen).status(), 200);
      await until(() => page.locator(".sc-runtime-metric").first().locator("strong").textContent(), value => value.replace(/\s/g, "") === "1/1", "screen live binding confirmation");
      const graphicsDir = process.env.POWERCOMMSCADA_SCREEN_ARTIFACT_DIR || "/tmp/powercommscada-screen-browser";
      await page.locator("#screen-runtime-root").screenshot({path: `${graphicsDir}/runtime.png`});
      await clickApi('#screen-runtime-root [aria-label="读取已发布画面"]', "/api/v1/screens/published", "GET");
      if (process.env.POWERCOMMSCADA_LOOP_CAD === "1") {
        await until(() => page.getByLabel("已发布画面", {exact: true}).locator('option[value="loop-screen"]').count(),
          value => value === 1, "multiple published scenes are reauthorized after refresh");
        assert.equal(await page.getByLabel("已发布画面", {exact: true}).inputValue(), "",
          "multiple published scenes require an explicit selection");
        const cadPublished = await context.request.get(`${origin}/api/v1/screens/published?projectId=default-project&screenId=loop-cad-screen`);
        assert.equal(cadPublished.status(), 200);
        assert.equal((await cadPublished.json()).scene.screenId, "loop-cad-screen");
      } else {
        await until(() => page.getByLabel("已发布画面", {exact: true}).inputValue(), value => value === "loop-screen", "single published scene reauthorized and selected after refresh");
      }
      await page.getByLabel("已发布画面", {exact: true}).selectOption("loop-screen");
      await until(() => page.locator(".sc-runtime-metric").first().locator("strong").textContent(), value => value.replace(/\s/g, "") === "1/1", "same scene selectable after list refresh");
      console.log("PASS: published graphics → authorized real HTTP/WS point state → shared SVG renderer");
    }
    await verifyRuntimeRevision(page, "loop-revision");
    const displayedValue = runtimePointRow(page, pointName).locator('[title^="单点原始值 "]');
    const previousValue = await displayedValue.textContent();
    await control("update", {value: false});
    await until(() => displayedValue.textContent(), value => value !== previousValue, "real point-table WebSocket update");
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.locator("#ops-tab-screen").click();
      await until(() => page.getByLabel("已发布画面", {exact: true}).locator('option[value="loop-screen"]').count(),
        value => value === 1, "published scene choice after returning to the runtime tab");
      if (await page.getByLabel("已发布画面", {exact: true}).inputValue() !== "loop-screen")
        await page.getByLabel("已发布画面", {exact: true}).selectOption("loop-screen");
      await until(() => page.locator("#screen-runtime-root svg.sc-scene").textContent(), value => value.includes("分闸"), "breaker state follows real point update");
      await openRuntimePointTable(page, pointName);
      await waitForRuntimePoint();
    }
    if (alarmsEnabled) {
      const recovered = await until(readAlarm, value => value.record?.state.synchronized && !value.record.state.active, "alarm recovers after real false input");
      assert.equal(recovered.record.state.acknowledged, true, "recovery preserves operator acknowledgement");
      assert.equal(recovered.record.state.occurrenceId, acknowledgedOccurrence);
      await openDetails("#ops-alarm-tools");
      await clickApi("#alarm-runtime-root button:has-text('刷新状态')", "/api/v1/alarms/states", "GET");
      const filters = page.locator("#alarm-current-filters");
      const beforeFiltering = (await readAlarm()).record.state;
      await filters.getByLabel("活动状态筛选", {exact: true}).selectOption("true");
      assert.equal(await page.locator("#alarm-current-state-rows tr").count(), 0);
      await filters.getByLabel("活动状态筛选", {exact: true}).selectOption("false");
      await filters.getByLabel("确认状态筛选", {exact: true}).selectOption("true");
      await filters.getByLabel("判定状态筛选", {exact: true}).selectOption("true");
      assert.equal(await page.locator("#alarm-current-state-rows tr").count(), 1);
      await filters.getByLabel("判定状态筛选", {exact: true}).selectOption("false");
      assert.equal(await page.locator("#alarm-current-state-rows tr").count(), 0);
      for (const label of ["活动状态筛选", "确认状态筛选", "判定状态筛选"])
        await filters.getByLabel(label, {exact: true}).selectOption("all");
      assert.equal(await page.locator("#alarm-current-state-rows tr").count(), 1);
      const afterFiltering = (await readAlarm()).record.state;
      for (const key of ["active", "acknowledged", "occurrenceId", "acknowledgementId", "rowVersion"])
        assert.equal(afterFiltering[key], beforeFiltering[key], `display filters leave ${key} unchanged`);
      const records = await clickApi("#alarm-runtime-root button:text-is('记录')", "/api/v1/alarms/events", "GET");
      assert.ok(records.events.some(event => event.transition.kind === "recovered"));
      assert.equal(new Set(records.events.map(event => event.transition.transitionId)).size, records.events.length);
      if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1") {
        const isolated = await until(async () => {
          const response = await context.request.get(`${origin}/api/v1/alarms/recovery?projectId=default-project&pointId=loop-point&limit=100`);
          assert.equal(response.status(), 200);
          return response.json();
        }, body => body.records.some(item => item.record.transition === "activated")
          && body.records.some(item => item.record.transition === "recovered")
          && body.records.some(item => item.record.kind === "gap"), "isolated event alarm recovery and explicit baseline gap");
        assert.equal(isolated.complete, false);
        for (const item of isolated.records) {
          assert.equal(item.record.pointId, "loop-point");
          assert.equal(item.record.configRevision, "loop-revision");
          assert.equal(item.record.complete, false);
          assert.ok(item.record.event.sourceTime);
          assert.equal(item.record.event.sourceTime.nanos, 345000000);
        }
        recoveredEvidenceIds = isolated.records.map(item => item.record.recordId);
        assert.equal(new Set(recoveredEvidenceIds).size, recoveredEvidenceIds.length);
        await page.locator("#alarm-recovery-root").getByLabel("重建点 ID", {exact: true}).fill("loop-point");
        const displayed = await clickApi("#alarm-recovery-root button:has-text('查询重建记录')", "/api/v1/alarms/recovery", "GET");
        assert.equal(displayed.complete, false);
        assert.ok(displayed.records.length >= 3);
        assert.equal(await page.locator("#alarm-recovery-root").getAttribute("data-complete"), "false");
        const untouched = await readAlarm();
        assert.equal(untouched.record.state.occurrenceId, acknowledgedOccurrence);
        assert.equal(untouched.record.state.acknowledged, true, "isolated historical recovery preserves current operator acknowledgement");
        console.log("PASS: durable event alarm reconstruction → original rule/value/time → explicit baseline gaps → authorized browser history; current acknowledgement untouched");
        const anchors = await until(async () => {
          const response = await context.request.get(`${origin}/api/v1/alarms/anchors?projectId=default-project&pointId=loop-point&limit=100`);
          assert.equal(response.status(), 200);
          return response.json();
        }, body => body.anchors.length > 0 && body.anchors.some(item => item.inputStatus === "covered"
          && BigInt(item.consumerNextSequence) >= BigInt(item.anchor.eventNextSequence)), "authenticated snapshot and event cursor anchor persisted and consumed");
        assert.equal(anchors.complete, false);
        for (const item of anchors.anchors) {
          assert.equal(item.point.pointId, "loop-point");
          assert.equal(item.anchor.configRevision, "loop-revision");
          assert.equal(item.anchor.coverage, "soeOnly");
          assert.match(item.anchor.snapshotChunksSha256, /^[0-9a-f]{64}$/);
          assert.equal(item.point.value.kind, "singlePoint");
          assert.ok(item.ruleFingerprints.some(rule => rule.ruleId === "loop-alarm" && /^[0-9a-f]{64}$/.test(rule.sha256)));
        }
        retainedAnchorIds = anchors.anchors.map(item => item.anchor.anchorId);
        await page.locator("#alarm-anchor-root").getByLabel("恢复边界点 ID", {exact: true}).fill("loop-point");
        const visible = await clickApi("#alarm-anchor-root button:has-text('查询恢复边界')", "/api/v1/alarms/anchors", "GET");
        assert.equal(visible.complete, false);
        assert.ok(visible.anchors.length > 0);
        assert.equal(await page.locator("#alarm-anchor-root").getAttribute("data-complete"), "false");
        assert.equal((await readAlarm()).record.state.acknowledged, true);
        console.log("PASS: authenticated SOE-only snapshot/event anchor → persisted original point/rule evidence → separate input and alarm watermarks → authorized browser query");
      }
    }

    if (alarmsEnabled) {
      await openRuntimePointTable(page, pointName);
      await waitForRuntimePoint();
    }
    const row = runtimePointRow(page, pointName);
    const historyButton = row.getByRole("button", {name:/^(查看)?历史$/});
    if (await historyButton.isVisible()) await historyButton.click();
    else {
      await row.getByRole("button", {name:pointName, exact:true}).click();
      await page.getByRole("region", {name:"点位详情", exact:true})
        .getByRole("button", {name:/^(查看历史|查询已有历史)$/}).click();
    }
    const history = page.getByRole("dialog", {name:`${pointName}历史`, exact:true});
    const source = process.env.POWERCOMMSCADA_LOOP_EVENTS === "1" ? "events" : "realtime";
    await history.getByLabel("历史记录来源", {exact:true}).selectOption(source);
    await until(async () => {
      await history.getByRole("button", {name:"最近 1 小时", exact:true}).click();
      await clickApi('.pc-data-history button:text-is("查询历史")',
        source === "events" ? "/api/v1/history/events" : "/api/v1/history/points", "GET");
      await history.getByRole("region", {name:"历史查询结果", exact:true}).waitFor();
      return history.locator(".pc-data-history-table tbody tr").count();
    }, count => count > 0, "history persisted and displayed");
    await history.getByRole("button", {name:"关闭历史侧栏", exact:true}).click();
    await control("device-stop");
    await waitForStaleRuntimePoint();
    await control("device-start");
    await until(status, value => value.clients === 1, "device reconnection");
    await control("update", {value: true});
    await waitForRuntimePoint();

    // A real second revision inherits the first point and adds another binding.
    await page.goto(`${origin}/engineering`);
    await enterRestoredWorkspace(page, "/engineering");
    await showDetailedEngineering();
    await page.locator("#project-select").selectOption("default-project");
    await page.locator("#engineering-start-edit").click();
    // This scene explicitly creates its named second draft below. The shared
    // entry may offer saved drafts instead of automatically selecting one.
    await until(async()=>Boolean(await page.locator("#draft-channel-revision").inputValue())
      ||(await page.locator("#engineering-draft-options").isVisible()
        &&await page.locator("#engineering-draft-options button").count()>0),
      Boolean,"editable draft or explicit saved-draft choice");
    await openDetails("#engineering-draft-selector");
    await until(()=>page.locator("#draft-create-button").isEnabled(),Boolean,"explicit draft creation ready");
    await page.locator("#draft-create-id").fill("loop-revision-2");
    const secondDraft = await clickApi("#draft-create-button", "/api/v1/draft-revisions", "POST", [201]);
    assert.equal(secondDraft.basedOnRevisionId, "loop-revision");
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      const inherited = await context.request.get(`${origin}/api/v1/screens/draft?projectId=default-project&revisionId=loop-revision-2&screenId=loop-screen`);
      assert.equal(inherited.status(), 200);
      assert.equal((await inherited.json()).scene.name, "10kV 主接线监控图");
    }
    await until(() => page.locator("#draft-channel-revision").inputValue(),
      value => value === "loop-revision-2", "second draft selects the shared acquisition context");
    await selectDevice("loop-channel");
    const inheritedPointList = await clickApi("#draft-point-check", "/api/v1/draft-points/list", "GET");
    assert.equal(inheritedPointList.points.length, 1);
    assert.equal(inheritedPointList.points[0].pointId, editedPoint.pointId);
    assert.equal(inheritedPointList.points[0].name, editedPoint.name);
    assert.deepEqual(inheritedPointList.points[0].iec104Inputs, editedPoint.iec104Inputs);
    assert.deepEqual(inheritedPointList.points[0].historyPolicy, expectedHistoryPolicy);
    await page.locator("#draft-point-new").click();
    for (const [selector, value] of Object.entries({"#draft-point-id": "loop-point-2",
      "#draft-point-name": "新增模拟开关", "#draft-point-binding": "loop-binding-2",
      "#draft-point-ioa": "1002"}))
      await page.locator(selector).fill(value);
    assert.equal(await page.locator("#draft-point-channel").inputValue(), "loop-channel",
      "the inherited selected device supplies the second point's source channel");
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-type-id").selectOption("30");
    await page.locator("#draft-point-enabled").check();
    await page.locator("#draft-point-history").check();
    if (process.env.POWERCOMMSCADA_LOOP_EVENTS === "1")
      await page.locator("#draft-point-history-source").selectOption("events");
    await clickApi("#draft-point-create", "/api/v1/draft-points", "POST", [201]);
    if(equipmentScope)await equipmentScope.prepareReplacement({page,context,origin,until});
    assert.equal((await readPoint()).configRevision, "loop-revision");
    assert.equal((await readPoint("loop-point-2")).status, 403, "an unpublished point has no current trusted scope");
    assert.equal((await status()).clients, 1, "editing must retain the old single collector");
    await control("update", {ioa: 1002, value: false});

    const monitor = await context.newPage();
    monitor.on("pageerror", error => pageErrors.push(error.message));
    await monitor.goto(`${origin}/ops`);
    await enterRestoredWorkspace(monitor, "/ops");
    await openRuntimePointTable(monitor, pointName);
    await waitForRuntimePoint(monitor);

    await showPublication();
    await page.locator("#publication-create-id").fill("loop-publication-failed");
    await page.locator("#publication-create-revision").fill("loop-revision-2");
    await page.locator("#publication-create-node").fill("loop-node");
    await clickApi("#draft-prepare-check", "/api/v1/draft-artifacts", "GET");
    await clickApi("#draft-prepare-save", "/api/v1/draft-artifacts", "POST", [200, 201]);
    const replacement = await clickApi("#publication-source-button", "/api/v1/publication-sources", "GET");
    assert.equal(replacement.expectedActualRevision, "loop-revision");
    assert.equal(replacement.activationRequired, false);
    await clickApi("#publication-create-button", "/api/v1/publication-tasks", "POST", [201]);
    const waitTask = publicationId => until(() => readPublication(publicationId),
      value => ["completed", "failed", "rejected", "actual_unknown"].includes(value),
      `terminal publication ${publicationId}`, 30000);
    await control("snapshot-block");
    try {
      await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/dispatch", "POST", [202]);
      assert.equal(await waitTask("loop-publication-failed"), "failed",
        "confirmed rollback must be a failed task, not a completed or uncertain publication");
    } finally { await control("snapshot-unblock"); }
    await until(readPoint, value => value.availability === "current"
      && value.configRevision === "loop-revision", "rollback resumes old live revision");
    assert.equal((await readPoint("loop-point-2")).status, 403, "rolled back replacement does not install the new point's scope");
    assert.equal((await status()).clients, 1);
    await showPublication();
    await page.locator("#publication-create-id").fill("loop-publication-failed");
    await page.locator("#publication-create-revision").fill("loop-revision-2");
    await page.locator("#publication-create-node").fill("loop-node");
    await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
    assert.equal(await page.locator("#publication-dispatch-button").isHidden(), true,
      "terminal failed task cannot be dispatched again");
    // Confirm the old committed snapshot survives the failed replacement.
    await control("forward-stop");
    if (process.env.POWERCOMMSCADA_LOOP_DIAGNOSTICS === "1")
      await require("./point_diagnostics_scenario.cjs").verifyOffline({context, origin, until});
    await control("forward-start");
    await until(readPoint, value => value.availability === "current"
      && value.configRevision === "loop-revision", "failed replacement retains old durable snapshot");

    if (process.env.POWERCOMMSCADA_SCOPE_COMMIT_FAULT) {
      // Start the proxy only after setup and all password changes. It must
      // perturb this publication transaction, not add timing to unrelated KDFs.
      await control("scada-stop");
      await control("scope-commit-proxy-enable");
      await control("scada-start");
      await until(async () => {
        try { return (await context.request.get(`${origin}/api/v1/health`)).status(); }
        catch { return 0; }
      }, value => value === 200, "SCADA restart using isolated COMMIT fault transport");
      await until(readPoint, value => value.availability === "current"
        && value.configRevision === "loop-revision", "original graph ready before COMMIT fault publication");
    }
    if(equipmentScope)await equipmentScope.preparePublication({page,context,origin,until},"loop-revision-2","replacement");
    await showPublication();
    await page.locator("#publication-create-id").fill("loop-publication-2");
    await clickApi("#publication-source-button", "/api/v1/publication-sources", "GET");
    await clickApi("#publication-create-button", "/api/v1/publication-tasks", "POST", [201]);
    const commitFaultMode = process.env.POWERCOMMSCADA_SCOPE_COMMIT_FAULT;
    const triggerFault = process.env.POWERCOMMSCADA_LOOP_RECONCILE === "1";
    const reconcileScenario = triggerFault || commitFaultMode === "before_commit";
    if (triggerFault) await control("publication-commit-block");
    try {
      await clickApi("#publication-dispatch-button", "/api/v1/publication-tasks/dispatch", "POST", [202]);
      if(commitFaultMode)await require("./scope_commit_faults.cjs")({context,origin,until,control,
        verifyChangedCursor:equipmentScope?()=>equipmentScope.verifyChangedCursor({context,origin,until}):undefined});
      assert.equal(await waitTask("loop-publication-2"), reconcileScenario ? "actual_unknown" : "completed");
    } finally { if (triggerFault) await control("publication-commit-unblock"); }
    if (reconcileScenario) {
      assert.equal((await readPoint("loop-point-2")).status, 403, "unconfirmed revision is not trusted");
      await control("scada-stop");
      await control("forward-stop");
      await control("forward-start");
      await control("scada-start");
      await until(async () => {
        try { return (await context.request.get(`${origin}/api/v1/health`)).status(); }
        catch { return 0; }
      }, value => value === 200, "SCADA restart before reconciliation");
      await showPublication();
      await page.locator("#publication-create-id").fill("loop-publication-2");
      await page.locator("#publication-create-revision").fill("loop-revision-2");
      await page.locator("#publication-create-node").fill("loop-node");
      await clickApi("#publication-task-button", "/api/v1/publication-tasks", "GET");
      await textIs("#publication-dispatch-button", "核查节点实际配置");
      // The shipped shell transfers an accepted legacy task to the common
      // workflow. Its advanced button is intentionally disabled to prevent
      // competing dispatch paths; use the visible read-only recovery action.
      assert.equal(await page.locator("#publication-dispatch-button").isDisabled(), true);
      await textIs("#publication-flow-prepare", "核查节点状态");
      const noCsrf = await context.request.post(`${origin}/api/v1/publication-tasks/reconcile`, {
        data: {schemaVersion: "1", projectId: "default-project", publicationId: "loop-publication-2", nodeId: "loop-node"}
      });
      assert.equal(noCsrf.status(), 403);
      await until(async () => {
        const accepted = await clickApi("#publication-flow-prepare", "/api/v1/publication-tasks/reconcile", "POST", [202, 409]);
        return accepted.accepted === true || accepted.code === "SCOPE_RESULT_UNKNOWN";
      }, value => value, "authenticated read-only reconciliation accepted");
      await until(() => readPublication("loop-publication-2"), value => value === "completed", "reconciliation confirms actual target without reactivation");
      console.log("PASS: failed SCADA commit → actual_unknown → both processes restart → authenticated configuration proof → durable completion");
    }
    await until(() => readPoint("loop-point-2"), value => value.availability === "current"
      && value.configRevision === "loop-revision-2", "second revision includes new point");
    if(equipmentScope)await equipmentScope.verifyReplacement({page,context,origin,until});
    if (process.env.POWERCOMMSCADA_LOOP_DIAGNOSTICS === "1")
      await require("./point_diagnostics_scenario.cjs").verifyReplacement({context, origin, until});
    if (alarmsEnabled) {
      const inherited = await until(readAlarm, value => value.configRevision === "loop-revision-2" && value.record?.state.synchronized, "second revision inherits and synchronizes alarm rule");
      assert.equal(inherited.record.rule.ruleId, "loop-alarm");
      assert.equal(inherited.record.rule.configRevision, "loop-revision-2");
    }

    const revalidateMonitor = monitor.getByRole("button", {name:"重新核验并读取", exact:true});
    if (await revalidateMonitor.isVisible()) {
      // A scope epoch change aborts the old connection and clears its view.
      // Explicitly reauthorize the same point through the shipped controls.
      await monitor.bringToFront(); await revalidateMonitor.click();
    }
    await verifyRuntimeRevision(monitor, "loop-revision-2");
    await control("update", {ioa: 1002, value: true});
    await until(() => readPoint("loop-point-2"), value => value.point?.value.value === true,
      "new point live increment");
    assert.equal((await status()).clients, 1, "replacement must leave exactly one collector");
    await monitor.close();
    await page.goto(`${origin}/ops`);
    await enterRestoredWorkspace(page, "/ops");
    await verifyRuntimeRevision(page, "loop-revision-2");
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      const published = await context.request.get(`${origin}/api/v1/screens/published?projectId=default-project&screenId=loop-screen`);
      assert.equal(published.status(), 200);
      assert.equal((await published.json()).revisionId, "loop-revision-2");
    }

    await control("scada-stop");
    assert.equal((await status()).clients, 1, "SCADA outage must not stop collection");
    const forwardingBeforeOutage=forwardingEnabled?(await status()).forwardingReceived:0;
    await control("update", {value: false});
    if(forwardingEnabled)await forwarded(false,forwardingBeforeOutage);
    await control("scada-start");
    await waitForReauthorizedCurrentPoint();
    await until(readPoint, value => value.point?.value.value === false
      && value.configRevision === "loop-revision-2", "recovered published revision");
    if (alarmsEnabled && process.env.POWERCOMMSCADA_LOOP_EVENTS === "1") {
      const pair = await until(async () => {
        const response = await context.request.get(`${origin}/api/v1/alarms/anchors?projectId=default-project&pointId=loop-point&limit=100`);
        assert.equal(response.status(), 200);
        const rows = (await response.json()).anchors.filter(item => item.anchor.configRevision === "loop-revision-2");
        for (const end of [...rows].reverse()) {
          const start = rows.find(item => BigInt(item.ordinal) < BigInt(end.ordinal)
            && item.anchor.captureId === end.anchor.captureId
            && item.anchor.eventStreamId === end.anchor.eventStreamId
            && BigInt(item.anchor.eventNextSequence) < BigInt(end.anchor.eventNextSequence));
          if (start) return {start, end};
        }
        return null;
      }, value => value !== null, "paired authenticated anchors across SCADA-only restart");
      assert.notEqual(pair.start.anchor.instanceId, pair.end.anchor.instanceId,
        "runtime capture continuity survives a new TLS connection instance");
      retainedReplayQuery = new URLSearchParams({projectId: "default-project", pointId: "loop-point",
        startOrdinal: pair.start.ordinal, endOrdinal: pair.end.ordinal}).toString();
      await openDetails("#ops-alarm-tools");
      await page.locator("#alarm-runtime-root").getByLabel("工程 ID", {exact: true}).fill("default-project");
      await clickApi("#alarm-runtime-root button:text-is('查询告警')", "/api/v1/alarms/states", "GET");
      await page.locator("#alarm-anchor-root").getByLabel("恢复边界点 ID", {exact: true}).fill("loop-point");
      const displayedAnchors = await clickApi("#alarm-anchor-root button:text-is('查询恢复边界')", "/api/v1/alarms/anchors", "GET");
      assert.ok(displayedAnchors.anchors.some(item => item.ordinal === pair.start.ordinal));
      assert.ok(displayedAnchors.anchors.some(item => item.ordinal === pair.end.ordinal));
      await until(async () => ({count: await page.locator("#alarm-anchor-root select").count(),
        messages: await page.locator("#alarm-runtime-root [role='status']").allTextContents()}),
        result => result.count === 2, "paired boundary selectors rendered after authorized query");
      await page.locator("#alarm-anchor-root").getByLabel("起始边界", {exact: true}).selectOption(pair.start.ordinal);
      await page.locator("#alarm-anchor-root").getByLabel("结束边界", {exact: true}).selectOption(pair.end.ordinal);
      const before = (await readAlarm()).record.state;
      const report = await clickApi("#alarm-anchor-root button:text-is('隔离核对')", "/api/v2/alarms/anchor-replay", "GET");
      assert.equal(report.schemaVersion, 2);
      assert.equal(report.complete, false);
      assert.equal(report.installable, false);
      assert.equal(report.coverage, "soeOnly");
      assert.equal(report.start.ordinal, pair.start.ordinal);
      assert.equal(report.end.ordinal, pair.end.ordinal);
      assert.equal(report.configRevision, "loop-revision-2");
      assert.equal(report.pointId, "loop-point");
      assert.ok(report.pointInputCount > 0);
      assert.equal(report.checkedNextSequence, pair.end.anchor.eventNextSequence);
      assert.equal(report.pointComparison.candidate.pointId, "loop-point");
      assert.equal(report.pointComparison.candidate.value.value, false);
      assert.ok(report.rules.some(rule => rule.ruleId === "loop-alarm"
        && rule.rule.pointId === "loop-point" && rule.candidateCondition === "normal"
        && rule.endCondition === "normal" && rule.comparison === "match"));
      for (const rule of report.rules) {
        assert.ok(rule.startCheckpoint && rule.endCheckpoint, "new boundaries atomically retain original rule state");
        for (const [checkpoint, anchor] of [[rule.startCheckpoint, pair.start], [rule.endCheckpoint, pair.end]]) {
          assert.equal(checkpoint.provenance, "postBoundary");
          assert.equal(checkpoint.state.identity.instanceId, anchor.anchor.instanceId);
          assert.equal(checkpoint.state.identity.streamId, anchor.anchor.pointStreamId);
          assert.equal(BigInt(checkpoint.state.lastSequence) + 1n, BigInt(anchor.anchor.pointNextSequence));
          assert.deepEqual(checkpoint.state.lastPoint, anchor.point);
        }
        assert.ok(rule.candidateState && !rule.candidateState.active);
        assert.equal(Object.hasOwn(rule.candidateState, "synchronized"), false);
        assert.equal(Object.hasOwn(rule.candidateState, "rowVersion"), false);
      }
      assert.ok(report.gaps.length > 0, "SOE-only evidence always declares incomplete coverage");
      assert.ok(report.transitions.every(item => item.event.pointId === "loop-point"));
      assert.equal(await page.locator("#alarm-anchor-replay-report").getAttribute("data-complete"), "false");
      assert.equal(await page.locator("#alarm-anchor-replay-report").getAttribute("data-installable"), "false");
      const after = (await readAlarm()).record.state;
      for (const key of ["active", "acknowledged", "occurrenceId", "acknowledgementId", "acknowledgedBy", "rowVersion"])
        assert.equal(after[key], before[key], `isolated replay leaves current ${key} unchanged`);
      const compatibility = await context.request.get(`${origin}/api/v1/alarms/anchor-replay?${retainedReplayQuery}`);
      assert.equal(compatibility.status(), 200, "v1 remains available alongside checkpoint replay");
      const originalReport = await compatibility.json();
      assert.equal(originalReport.schemaVersion, 1);
      assert.ok(originalReport.rules.every(rule => !Object.hasOwn(rule, "startCheckpoint")));
      const again = await context.request.get(`${origin}/api/v2/alarms/anchor-replay?${retainedReplayQuery}`);
      assert.equal(again.status(), 200);
      retainedReplayIds = report.transitions.map(item => item.recordId);
      retainedReplayCheckpoints = report.rules.flatMap(rule => [rule.startCheckpoint.checkpointId, rule.endCheckpoint.checkpointId]);
      assert.deepEqual((await again.json()).transitions.map(item => item.recordId), retainedReplayIds);
      if (process.env.POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT) {
        const artifact = process.env.POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT;
        assert.ok(path.isAbsolute(artifact), "alarm replay artifact destination must be absolute");
        fs.mkdirSync(path.dirname(artifact), {recursive: true});
        fs.writeFileSync(artifact, JSON.stringify(report));
      }
      console.log("PASS: real post-boundary checkpoints across TLS instances → v2 read-only replay and v1 compatibility → explicit incomplete coverage → current acknowledgement unchanged");
      await openRuntimePointTable(page, pointName);
      await waitForRuntimePoint();
    }
    if (alarmsEnabled) {
      await openDetails("#ops-alarm-tools");
      await page.locator("#alarm-runtime-root").getByLabel("工程 ID", {exact: true}).fill("default-project");
      await clickApi("#alarm-runtime-root button:text-is('查询告警')", "/api/v1/alarms/states", "GET");
      const before = (await until(readAlarm, value => value.record?.state.synchronized, "current alarm ready before history query")).record.state;
      const form = page.locator("#alarm-history-root");
      const started = Date.now();
      await form.getByLabel("历史点 ID", {exact: true}).fill("loop-point");
      await form.getByLabel("历史开始时间（UTC）", {exact: true}).fill(new Date(started - 3600000).toISOString().slice(0,19));
      await form.getByLabel("历史结束时间（UTC）", {exact: true}).fill(new Date(started + 60000).toISOString().slice(0,19));
      await form.getByLabel("历史时间依据", {exact: true}).selectOption("processed");
      await form.getByLabel("历史原修订 ID", {exact: true}).fill("loop-revision");
      await form.getByLabel("历史规则 ID", {exact: true}).fill("loop-alarm");
      await form.getByLabel("历史转换类型", {exact: true}).selectOption("acknowledged");
      const confirmed = await clickApi("#alarm-history-root button:text-is('查询历史告警')", "/api/v1/alarms/history", "GET");
      assert.equal(confirmed.events.length, 1, "old revision confirmation remains queryable after replacement");
      assert.equal(confirmed.events[0].transition.kind, "acknowledged");
      assert.equal(confirmed.events[0].transition.occurrenceId, acknowledgedOccurrence);
      assert.ok(confirmed.events[0].transition.operatorId);
      assert.equal(await page.locator("#alarm-history-rows tr").count(), 1);
      await form.getByLabel("历史时间依据", {exact: true}).selectOption("received");
      const inputTime = await clickApi("#alarm-history-root button:text-is('查询历史告警')", "/api/v1/alarms/history", "GET");
      assert.deepEqual(inputTime.events.map(row => row.transition.transitionId), confirmed.events.map(row => row.transition.transitionId));
      assert.equal(inputTime.filters.timeBasis, "received");
      await form.getByLabel("历史时间依据", {exact: true}).selectOption("processed");
      await form.getByLabel("历史转换类型", {exact: true}).selectOption({label: "全部"});
      const report = await clickApi("#alarm-history-root button:text-is('查询历史告警')", "/api/v1/alarms/history", "GET");
      assert.equal(report.schemaVersion, 1);
      assert.equal(report.ordering, "ordinal");
      assert.equal(report.projectId, "default-project");
      assert.equal(report.pointId, "loop-point");
      assert.ok(report.events.length >= 3);
      assert.ok(report.scannedCount >= report.events.length);
      const hasDeviceTime=process.env.POWERCOMMSCADA_LOOP_EVENTS === "1";
      // Type 1 has no source clock. Preserve explicit null rather than invent
      // source time from received time; type 30 still requires the device clock.
      assert.ok(report.events.every(row => row.rule.configRevision === "loop-revision" && row.rule.ruleId === "loop-alarm"
        && row.rule.pointId === "loop-point" && row.transition.point.pointId === "loop-point"
        && row.transition.configRevision === row.rule.configRevision && row.transition.processedTime
        && row.transition.point.receivedTime && (hasDeviceTime?row.transition.point.sourceTime:row.transition.point.sourceTime===null)), JSON.stringify(report.events.map(row=>({
          ruleRevision:row.rule.configRevision,ruleId:row.rule.ruleId,rulePoint:row.rule.pointId,
          transitionRevision:row.transition.configRevision,pointId:row.transition.point?.pointId,
          kind:row.transition.kind,processedTime:row.transition.processedTime,
          receivedTime:row.transition.point?.receivedTime,sourceTime:row.transition.point?.sourceTime}))));
      assert.ok(report.events.some(row => row.transition.kind === "activated"));
      assert.ok(report.events.some(row => row.transition.kind === "recovered"));
      assert.equal(await page.locator("#alarm-history-rows tr").count(), report.events.length);
      retainedAlarmHistoryQuery = new URLSearchParams({projectId: report.projectId, pointId: report.pointId,
        fromSeconds: report.filters.from.seconds, fromNanos: String(report.filters.from.nanos),
        throughSeconds: report.filters.through.seconds, throughNanos: String(report.filters.through.nanos),
        timeBasis: "processed", configRevision: "loop-revision", ruleId: "loop-alarm", limit: "100"}).toString();
      retainedAlarmHistoryIds = report.events.map(row => row.transition.transitionId);
      const paged = [];
      let after = "0";
      for (let count = 0; count < 20; ++count) {
        const query = new URLSearchParams(retainedAlarmHistoryQuery); query.set("limit", "1"); query.set("afterOrdinal", after);
        const response = await context.request.get(`${origin}/api/v1/alarms/history?${query}`);
        assert.equal(response.status(), 200);
        const page = await response.json();
        assert.ok(page.events.length <= 1);
        paged.push(...page.events.map(row => row.transition.transitionId));
        if (page.nextAfterOrdinal === null) break;
        assert.ok(BigInt(page.nextAfterOrdinal) > BigInt(after));
        assert.equal(page.nextAfterOrdinal, page.scannedThroughOrdinal);
        after = page.nextAfterOrdinal;
        assert.ok(count < 19, "bounded page traversal terminates");
      }
      assert.deepEqual(paged, retainedAlarmHistoryIds);
      const afterRead = (await readAlarm()).record.state;
      for (const key of ["active", "acknowledged", "occurrenceId", "acknowledgementId", "rowVersion"])
        assert.equal(afterRead[key], before[key], `retained history leaves current ${key} unchanged`);
      if (process.env.POWERCOMMSCADA_ALARM_HISTORY_ARTIFACT) {
        const artifact = process.env.POWERCOMMSCADA_ALARM_HISTORY_ARTIFACT;
        assert.ok(path.isAbsolute(artifact)); fs.mkdirSync(path.dirname(artifact), {recursive: true});
        fs.writeFileSync(artifact, JSON.stringify(report));
      }
      console.log("PASS: current display filters → retained original revision alarm history → explicit time basis, original rules and stable scan pagination → current acknowledgement unchanged");
      await openRuntimePointTable(page, pointName);
      await waitForRuntimePoint();
    }
    await control("forward-stop");
    await waitForStaleRuntimePoint();
    await control("scada-stop");
    await control("scada-start");
    const restored = await until(readPoint, value => value.status === 200,
      "new SCADA process restores database checkpoint");
    assert.equal(restored.availability, "stale", "database checkpoint is never current on restart");
    assert.equal(restored.point.value.value, false);
    assert.equal(restored.configRevision, "loop-revision-2");
    if (alarmsEnabled) {
      const stale = await readAlarm();
      assert.equal(stale.status, 200);
      assert.equal(stale.configRevision, "loop-revision-2");
      assert.equal(stale.record.state.synchronized, false, "persistent alarm checkpoint is stale until Forward resynchronizes");
      assert.equal(stale.record.state.indeterminate, true);
      console.log("PASS: inherited alarm rule across publication → process restart retains state but exposes stale synchronization");
    }

    await control("forward-start");
    await until(status, value => value.clients === 1, "Forward applied-snapshot restart");
    const forwardingBeforeRestart=forwardingEnabled?(await status()).forwardingReceived:0;
    await control("update", {value: true});
    if(forwardingEnabled)await forwarded(true,forwardingBeforeRestart);
    await waitForReauthorizedCurrentPoint();

    await until(() => readPoint("loop-point-2"), value => value.availability === "current"
      && value.configRevision === "loop-revision-2", "new binding survives both process restarts");
    if (retainedAlarmHistoryQuery) {
      const response = await context.request.get(`${origin}/api/v1/alarms/history?${retainedAlarmHistoryQuery}`);
      assert.equal(response.status(), 200);
      assert.deepEqual((await response.json()).events.map(row => row.transition.transitionId), retainedAlarmHistoryIds);
    }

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
      if (alarmsEnabled) {
        const response = await context.request.get(`${origin}/api/v1/alarms/recovery?projectId=default-project&pointId=loop-point&limit=100`);
        assert.equal(response.status(), 200);
        const evidence = await response.json();
        const ids = evidence.records.map(item => item.record.recordId);
        assert.equal(new Set(ids).size, ids.length, "restarts do not duplicate isolated alarm records");
        for (const id of recoveredEvidenceIds) assert.ok(ids.includes(id), "original revision reconstruction survives restarts");
        assert.ok(evidence.records.some(item => item.record.configRevision === "loop-revision"));
        console.log("PASS: isolated alarm reconstruction retains original revisions and stable records across publication and process restarts");
        const retained = await context.request.get(`${origin}/api/v1/alarms/anchors?projectId=default-project&pointId=loop-point&limit=100`);
        assert.equal(retained.status(), 200);
        const anchors = await retained.json();
        const anchorIds = anchors.anchors.map(item => item.anchor.anchorId);
        assert.equal(new Set(anchorIds).size, anchorIds.length);
        for (const id of retainedAnchorIds) assert.ok(anchorIds.includes(id));
        assert.ok(anchors.anchors.some(item => item.anchor.configRevision === "loop-revision"));
        console.log("PASS: recovery anchor evidence survives publication and both process restarts without restoring current execution authority");
        if (retainedReplayQuery) {
          const replay = await context.request.get(`${origin}/api/v2/alarms/anchor-replay?${retainedReplayQuery}`);
          assert.equal(replay.status(), 200);
          const report = await replay.json();
          assert.equal(report.installable, false);
          assert.deepEqual(report.transitions.map(item => item.recordId), retainedReplayIds);
          assert.deepEqual(report.rules.flatMap(rule => [rule.startCheckpoint.checkpointId, rule.endCheckpoint.checkpointId]), retainedReplayCheckpoints);
          console.log("PASS: original paired-anchor replay remains read-only and stable after both service restarts");
        }
      }
    }

    const otherTab = await context.newPage();
    await otherTab.goto(`${origin}/workspaces`);
    await otherTab.locator("#logout-button").click();
    await control("update", {value: false});
    await until(() => page.url(), url => new URL(url).pathname === "/login",
      "revocation affects existing subscription", 20000);
    assert.equal((await readPoint()).status, 401);
    const revokedHistoryQueries = [
      ["points", {pointId: "loop-point", limit: "1"}],
      ["events", {pointId: "loop-point", limit: "1"}],
      ["trends", {pointIds: "loop-point,loop-point-2", maxSamples: "2", sampling: "raw"}],
      ["trends", {pointIds: "loop-point,loop-point-2", maxSamples: "2", sampling: "preserveBreaks"}]
    ];
    for (const [route, fields] of revokedHistoryQueries) {
      const query = new URLSearchParams({projectId: "default-project", fromSeconds: "0", fromNanos: "0",
        throughSeconds: "2100000000", throughNanos: "0", ...fields});
      const denied = await context.request.get(`${origin}/api/v1/history/${route}?${query}`);
      assert.equal(denied.status(), 401, `revoked sessions cannot read history/${route}`);
      const body = await denied.json();
      assert.equal(body.code, "AUTH_SESSION_INVALID");
      for (const field of ["samples", "series", "nextAfter", "scannedCount"])
        assert.equal(field in body, false, "history authorization errors cannot disclose previous results");
    }
    console.log("PASS: revoked real session rejects point/event history and both trend modes without samples or cursors");
    if (process.env.POWERCOMMSCADA_LOOP_DIAGNOSTICS === "1")
      await require("./point_diagnostics_scenario.cjs").verifyRevoked({context, origin});
    if (alarmsEnabled)
      assert.equal((await context.cookies()).filter(cookie => cookie.name === "__Secure-PowerCommSCADA-Session").length, 0,
        "logout removes both old and current session cookie paths");
    if (retainedAlarmHistoryQuery) {
      const response = await context.request.get(`${origin}/api/v1/alarms/history?${retainedAlarmHistoryQuery}`);
      assert.equal(response.status(), 401, "revoked sessions cannot read retained alarm history");
    }
    if (alarmsEnabled && process.env.POWERCOMMSCADA_LOOP_EVENTS === "1") {
      const denied = await context.request.get(`${origin}/api/v1/alarms/recovery?projectId=default-project&pointId=loop-point`);
      assert.equal(denied.status(), 401, "revoked sessions cannot read isolated alarm history");
      const anchors = await context.request.get(`${origin}/api/v1/alarms/anchors?projectId=default-project&pointId=loop-point`);
      assert.equal(anchors.status(), 401, "revoked sessions cannot read recovery anchor point evidence");
      if (retainedReplayQuery) {
        const replay = await context.request.get(`${origin}/api/v2/alarms/anchor-replay?${retainedReplayQuery}`);
        assert.equal(replay.status(), 401, "revoked sessions cannot compute scoped anchor replay");
      }
    }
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
    if (forwardingEnabled)
      console.log("PASS: center forwarding page → real native UDP value/quality/source time → SCADA outage continues forwarding → inherited publication and process restart");
  } catch (error) {
    const scopeArtifacts = process.env.POWERCOMMSCADA_EQUIPMENT_SCOPE_ARTIFACT_DIR
      || process.env.POWERCOMMSCADA_PROJECT_TEMPLATE_ARTIFACT_DIR
      || process.env.POWERCOMMSCADA_CALCULATION_ARTIFACT_DIR
      || process.env.POWERCOMMSCADA_OBSERVATION_MONO_ARTIFACT_DIR
      || process.env.POWERCOMMSCADA_HISTORY_GOVERNANCE_ARTIFACT_DIR
      || (mixed && `${process.env.POWERCOMMSCADA_LOOP_RTDB_EVIDENCE}.diagnostics`);
    if(scopeArtifacts){
      fs.mkdirSync(scopeArtifacts,{recursive:true});
      // Preserve the complete local service diagnostics before the disposable
      // fixture removes them. Console tails alone can hide the first failure
      // behind a reconnect loop. Configuration, keys and tokens are excluded.
      for(const [field,name] of [['scadaLog','scada.log'],['forwardLog','forward.log'],['secondaryForwardLog','forward2.log']])
        if(info?.[field]&&fs.existsSync(info[field]))fs.copyFileSync(info[field],path.join(scopeArtifacts,name));
    }
    if (primaryPage && scopeArtifacts) {
      fs.mkdirSync(scopeArtifacts, {recursive: true});
      await primaryPage.screenshot({path: path.join(scopeArtifacts, "harness-failure.png")}).catch(() => {});
      const diagnostic = await primaryPage.evaluate(() => ({path: location.pathname,
        text: document.body.innerText.slice(0, 6000)})).catch(() => null);
      fs.writeFileSync(path.join(scopeArtifacts, "harness-failure.json"), JSON.stringify({error: error.message, stack: error.stack, diagnostic}, null, 2));
      console.error("Scope harness diagnostic: " + JSON.stringify(diagnostic));
    }
    console.error(fixtureLogs);
    if (info && fs.existsSync(info.scadaLog)) console.error(fs.readFileSync(info.scadaLog, "utf8").slice(-10000));
    if (info && fs.existsSync(info.forwardLog)) console.error(fs.readFileSync(info.forwardLog, "utf8").slice(-10000));
    if (info && fs.existsSync(info.secondaryForwardLog)) console.error(fs.readFileSync(info.secondaryForwardLog, "utf8").slice(-10000));
    throw error;
  } finally {
    if (mixed) {
      // Keep stage timings from successful runs too, before the private
      // fixture deletes its logs. Existing failure evidence stays untouched.
      try {
        const diagnosticDir = `${process.env.POWERCOMMSCADA_LOOP_RTDB_EVIDENCE}.diagnostics`;
        fs.mkdirSync(diagnosticDir, {recursive: true});
        for (const [field, name] of [['scadaLog', 'scada.log'], ['forwardLog', 'forward.log']]) {
          const destination = path.join(diagnosticDir, name);
          if (info?.[field] && fs.existsSync(info[field]) && !fs.existsSync(destination))
            fs.copyFileSync(info[field], destination);
        }
      } finally {
        await cleanupMixed();
        process.removeListener("SIGTERM", terminateMixed);
      }
    } else {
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
}
main().catch(error => { console.error(process.env.POWERCOMMSCADA_LOOP_COLLECTOR ? error.stack : error.message); process.exitCode = 1; });
