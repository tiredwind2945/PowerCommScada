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
  // Ephemeral credentials stay inside this disposable test process and its
  // children. Bootstrap follows the same mandatory password change as users.
  const bootstrapPassword = randomBytes(24).toString("base64url");
  const loginPassword = randomBytes(24).toString("base64url");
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
      env: {...process.env, POWERCOMMSCADA_LOOP_ORIGIN: origin,
        POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD: bootstrapPassword},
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
      // Keep a failed click's outstanding response wait from masking its error
      // with an unhandled rejection when cleanup closes the browser context.
      void waiting.catch(() => {});
      await page.locator(selector).click();
      const response = await waiting;
      const body = await response.json();
      assert.ok(statuses.includes(response.status()), `${path}: ${response.status()} ${JSON.stringify(body)}`);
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
      if (selector === "#ops-point-tools") await page.locator("#ops-tab-realtime").click();
      const details = page.locator(selector);
      if (await details.getAttribute("open") === null)
        await details.locator("summary").first().click();
    };
    const showPublication = async () => {
      await page.locator("#engineering-nav-publication").click();
      await openDetails("#publication-advanced");
    };
    const status = () => control("status");
    const forwardingEnabled=process.env.POWERCOMMSCADA_LOOP_FORWARDING === "1";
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

    await page.goto(`${origin}/login`);
    await page.locator("#password").fill(info.bootstrapPasswordConfigured ? bootstrapPassword : "admin123");
    const firstLogin = await clickApi("#login-button", "/api/v1/auth/login", "POST");
    let login=firstLogin;
    if(firstLogin.user.passwordChangeRequired) {
      assert.equal(firstLogin.availableWorkspaces.length,0);
      await page.locator("#current-password").fill(bootstrapPassword);
      await page.locator("#new-password").fill(loginPassword);
      await page.locator("#confirm-password").fill(loginPassword);
      await clickApi("#save-password-button", "/api/v1/auth/password", "POST");
      await page.locator("#password").fill(loginPassword);
      login=await clickApi("#login-button", "/api/v1/auth/login", "POST");
      assert.equal(login.user.passwordChangeRequired,false);
    }
    assert.equal(login.availableWorkspaces.length, 3);
    assert.ok((await context.cookies()).some(cookie => cookie.secure && cookie.httpOnly && cookie.sameSite === "Strict"));

    await page.locator('a[href="/engineering"]').click();
    await page.locator("#project-select").selectOption("default-project");
    await page.reload();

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
      "#draft-point-name": "模拟开关", "#draft-point-binding": "loop-binding",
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
    assert.equal((await readPoint()).status, 404);

    if (process.env.POWERCOMMSCADA_LOOP_EQUIPMENT === "1") {
      await require("./equipment_scenario.cjs").createDraft({page, context, origin, clickApi, until});
      assert.equal((await status()).clients, 0, "equipment draft must not start collection");
    }
    if(process.env.POWERCOMMSCADA_CONTROL_SIMULATION==="1")await require("./control_scenario.cjs").createDraft({page,context,origin,clickApi,until});
    if(forwardingEnabled){
      await require("./forwarding_scenario.cjs").createDraft({page,context,origin,clickApi,until,forwardingUdpPort:info.forwardingUdpPort});
      const dormant=await status();assert.equal(dormant.clients,0);assert.equal(dormant.forwardingReceived,0,"saving forwarding draft must not transmit");
    }
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.setViewportSize({width: 1600, height: 1200});
      await page.locator("#engineering-nav-screens").click();
      await page.getByRole("button", {name: "新建画面", exact: true}).click();
      const newScene = page.locator("form.sc-new");
      await newScene.getByLabel(/^画面 ID/).fill("loop-screen");
      await newScene.getByLabel("名称", {exact: true}).fill("10kV 主接线监控图");
      await newScene.getByRole("button", {name: "创建", exact: true}).click();
      assert.ok(await page.locator("#screen-management-root svg.sc-scene").isVisible());
      await page.locator('#screen-management-root [data-element-kind="breaker"]').first().click();
      await clickApi(".sc-properties button:has-text('读取点目录')", "/api/v1/screens/points", "GET");
      await page.getByLabel("绑定逻辑点", {exact: true}).selectOption(JSON.stringify(["loop-point", "loop-node"]));
      const storedScreen = await clickApi("button.sc-primary:has-text('保存草稿')", "/api/v1/screens/draft", "PUT");
      assert.equal(storedScreen.scene.screenId, "loop-screen");
      assert.equal(storedScreen.scene.elements.filter(element => element.binding).length, 1);
      assert.equal(await page.getByLabel("绑定逻辑点", {exact: true}).inputValue(), JSON.stringify(["loop-point", "loop-node"]), "saved binding remains selected while picker pages reload");
      assert.equal((await status()).clients, 0, "saving graphics must not start collection");
      const beforePublish = await context.request.get(`${origin}/api/v1/screens/published?projectId=default-project&screenId=loop-screen`);
      assert.equal(beforePublish.status(), 404, "draft is unavailable as running screen");
      await page.getByRole("button", {name: "只读预览", exact: true}).click();
      assert.ok(await page.locator(".sc-preview").isVisible());
      assert.equal(await page.locator(".sc-palette").getByRole("button", {name: "断路器", exact: true}).isDisabled(), true);
      await page.getByRole("button", {name: "返回编辑", exact: true}).click();
      const graphicsDir = process.env.POWERCOMMSCADA_SCREEN_ARTIFACT_DIR || "/tmp/powercommscada-screen-browser";
      fs.mkdirSync(graphicsDir, {recursive: true});
      await page.locator("#screen-management-root").screenshot({path: `${graphicsDir}/editor.png`});
      console.log("PASS: real browser scene template → point selector → MySQL draft save → isolated preview");
    }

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
    if(process.env.POWERCOMMSCADA_CONTROL_SIMULATION==="1")await require("./control_scenario.cjs").verifyPublished({page,context,origin,clickApi,until,control});
    if(forwardingEnabled){await require("./forwarding_scenario.cjs").verifyPublished({page,context,origin});await forwarded(true);}
    if (process.env.POWERCOMMSCADA_LOOP_EQUIPMENT === "1") {
      await require("./equipment_scenario.cjs").verifyPublished({page, context, origin, clickApi, until});
    }

    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.locator("#ops-tab-screen").click();
      await page.getByLabel("画面工程 ID", {exact: true}).fill("default-project");
      await clickApi('#screen-runtime-root [aria-label="读取已发布画面"]', "/api/v1/screens/published", "GET");
      const waitingScreen = page.waitForResponse(response => new URL(response.url()).pathname === "/api/v1/screens/published" && new URL(response.url()).searchParams.get("screenId") === "loop-screen");
      await page.getByLabel("已发布画面", {exact: true}).selectOption("loop-screen");
      assert.equal((await waitingScreen).status(), 200);
      await until(() => page.locator(".sc-runtime-metric").first().locator("strong").textContent(), value => value.replace(/\s/g, "") === "1/1", "screen live binding confirmation");
      const graphicsDir = process.env.POWERCOMMSCADA_SCREEN_ARTIFACT_DIR || "/tmp/powercommscada-screen-browser";
      await page.locator("#screen-runtime-root").screenshot({path: `${graphicsDir}/runtime.png`});
      await clickApi('#screen-runtime-root [aria-label="读取已发布画面"]', "/api/v1/screens/published", "GET");
      await until(() => page.getByLabel("已发布画面", {exact: true}).inputValue(), value => value === "loop-screen", "single published scene reauthorized and selected after refresh");
      await page.getByLabel("已发布画面", {exact: true}).selectOption("loop-screen");
      await until(() => page.locator(".sc-runtime-metric").first().locator("strong").textContent(), value => value.replace(/\s/g, "") === "1/1", "same scene selectable after list refresh");
      console.log("PASS: published graphics → authorized real HTTP/WS point state → shared SVG renderer");
    }
    if (await page.locator("#ops-point-tools").count()) await openDetails("#ops-point-tools");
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
    if (process.env.POWERCOMMSCADA_LOOP_SCREENS === "1") {
      await page.locator("#ops-tab-screen").click();
      await until(() => page.locator("#screen-runtime-root svg").textContent(), value => value.includes("分闸"), "breaker state follows real point update");
      await openDetails("#ops-point-tools");
      await page.locator("#ops-monitor-button").click();
      await textIs("#ops-availability", "当前");
    }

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
    await openDetails("#engineering-draft-selector");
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
    assert.equal((await readPoint()).configRevision, "loop-revision");
    assert.equal((await readPoint("loop-point-2")).status, 404);
    assert.equal((await status()).clients, 1, "editing must retain the old single collector");
    await control("update", {ioa: 1002, value: false});

    const monitor = await context.newPage();
    monitor.on("pageerror", error => pageErrors.push(error.message));
    await monitor.goto(`${origin}/ops`);
    await monitor.locator("#ops-point-tools summary").click();
    await monitor.locator("#ops-project-id").fill("default-project");
    await monitor.locator("#ops-node-id").fill("loop-node");
    await monitor.locator("#ops-point-id").fill("loop-point");
    await monitor.locator("#ops-monitor-button").click();
    await until(() => monitor.locator("#ops-availability").textContent(),
      value => value === "当前", "existing subscription before replacement");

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

    await showPublication();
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
      await showPublication();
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
    await openDetails("#ops-point-tools");
    await page.locator("#ops-project-id").fill("default-project");
    await page.locator("#ops-node-id").fill("loop-node");
    await page.locator("#ops-point-id").fill("loop-point");
    await page.locator("#ops-monitor-button").click();
    await textIs("#ops-revision", "loop-revision-2");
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
    const forwardingBeforeRestart=forwardingEnabled?(await status()).forwardingReceived:0;
    await control("update", {value: true});
    if(forwardingEnabled)await forwarded(true,forwardingBeforeRestart);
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
    if (forwardingEnabled)
      console.log("PASS: center forwarding page → real native UDP value/quality/source time → SCADA outage continues forwarding → inherited publication and process restart");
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
