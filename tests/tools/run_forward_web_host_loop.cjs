#!/usr/bin/env node
"use strict";

// Real browser against an owned Forward process and the shipped host build.
// No route interception, browser storage seeding, or injected application state.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const {spawn} = require("node:child_process");
const {createHash} = require("node:crypto");
const {setTimeout: delay} = require("node:timers/promises");

const root = path.resolve(__dirname, "../..");
function argument(name, fallback) {
  const at = process.argv.indexOf(name);
  assert.ok(at < 0 || process.argv[at + 1], `${name} requires a value`);
  return path.resolve(at < 0 ? fallback : process.argv[at + 1]);
}
const executable = argument("--executable", path.join(root, ".build/linux/server/forward/powercomm-forwarderd"));
const webRoot = argument("--web-root", path.join(root, ".build/linux/web/forward"));
const artifacts = argument("--artifacts", path.join(os.tmpdir(), `powercomm-forward-web-host-${Date.now()}`));
const sha256 = value => createHash("sha256").update(value).digest("hex");

async function until(read, accepts, description, timeout = 15000) {
  const end = Date.now() + timeout;
  do {
    const value = await read();
    if (accepts(value)) return value;
    await delay(100);
  } while (Date.now() < end);
  throw new Error(`Timed out: ${description}`);
}

async function main() {
  const {chromium} = require(require.resolve('playwright',{paths:[path.resolve(__dirname,'../e2e')]}));
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "powercomm-forward-web-host-process-"));
  const data = path.join(directory, "data");
  const snapshot = path.join(directory, "web");
  fs.mkdirSync(snapshot);
  fs.mkdirSync(artifacts, {recursive: true, mode: 0o700});
  const manifestBytes = fs.readFileSync(path.join(webRoot, "web-build.json"));
  const manifest = JSON.parse(manifestBytes);
  assert.equal(manifest.hostKind, "forwardLocal");
  assert.equal(manifest.webContractVersion, "1");
  for (const asset of manifest.assets) {
    assert.match(asset.url, /^\/(?:index\.html|assets\/[A-Za-z0-9._/-]+)$/);
    assert.ok(!asset.url.includes(".."));
    const bytes = fs.readFileSync(path.join(webRoot, asset.url.slice(1)));
    assert.equal(sha256(bytes), asset.sha256, "production asset digest");
    const destination = path.join(snapshot, asset.url.slice(1));
    fs.mkdirSync(path.dirname(destination), {recursive: true});
    fs.writeFileSync(destination, bytes);
  }
  fs.writeFileSync(path.join(snapshot, "web-build.json"), manifestBytes);
  const report = {schemaVersion: 1, manifestSha256: sha256(manifestBytes),
    hostKind: manifest.hostKind, assets: manifest.assets.length, checks: [], api: []};
  let service, browser, context, page, token = "", serviceOutput = "";
  const pageErrors = [];
  let exit;
  const checked = name => {report.checks.push(name); console.log(`PASS ${name}`);};
  try {
    service = spawn(executable, ["--management-port", "0", "--data-dir", data, "--web-root", snapshot],
      {cwd: root, stdio: ["ignore", "pipe", "pipe"]});
    exit = new Promise(resolve => {
      service.once("error", () => resolve("spawn-error"));
      service.once("exit", code => resolve(code));
    });
    for (const stream of [service.stdout, service.stderr]) stream.on("data", bytes => {
      serviceOutput = (serviceOutput + bytes.toString()).slice(-48000);
    });
    const port = await until(async () => {
      assert.equal(service.exitCode, null, "owned service remains running");
      return /Management listening on 127\.0\.0\.1 (\d+)/.exec(serviceOutput)?.[1];
    }, Boolean, "owned Forward startup");
    token = fs.readFileSync(path.join(data, "management.token"), "utf8").trim();
    assert.ok(token.length >= 32);
    const origin = `http://127.0.0.1:${port}`;
    const api = async pathname => {
      const response = await fetch(origin + pathname, {headers: {Authorization: `Bearer ${token}`},
        signal: AbortSignal.timeout(5000)});
      assert.equal(response.status, 200, pathname);
      const body = await response.json();
      return body.data ?? body;
    };
    const initial = await api("/api/v1/config");
    assert.equal(initial.activeRevision, null);
    assert.equal(initial.project.channels.length, 0);
    browser = await chromium.launch({headless: true,
      executablePath: process.env.POWERCOMMSCADA_TEST_BROWSER || undefined});
    context = await browser.newContext({viewport: {width: 1440, height: 1080}});
    page = await context.newPage();
    page.setDefaultTimeout(15000);
    page.on("pageerror", error => pageErrors.push(error.message));
    page.on("response", response => {
      const url = new URL(response.url());
      if (url.pathname.startsWith("/api/")) report.api.push({method: response.request().method(),
        path: url.pathname, status: response.status()});
    });
    const clickApi = async (button, pathname, method, statuses = [200]) => {
      const waiting = page.waitForResponse(response => new URL(response.url()).pathname === pathname
        && response.request().method() === method);
      void waiting.catch(() => {});
      await button.click();
      const response = await waiting;
      assert.ok(statuses.includes(response.status()), `${method} ${pathname} status=${response.status()}`);
      const body = await response.json();
      return body.data ?? body;
    };
    const login = async () => {
      await page.locator("#password").fill(token);
      await clickApi(page.locator("#login-button"), "/api/v1/web/context", "GET");
      await page.getByRole("navigation", {name: "采集转发导航"}).waitFor();
      assert.equal(new URL(page.url()).pathname, "/");
    };
    await page.goto(origin + "/configuration");
    await page.locator("#login-form").waitFor();
    assert.equal(new URL(page.url()).pathname, "/login", "deep link requires a token");
    assert.equal(await page.locator("#username").count(), 0, "Forward does not invent a SCADA account");
    await page.locator("#password").fill("invalid-forward-management-token");
    await clickApi(page.locator("#login-button"), "/api/v1/web/context", "GET", [401]);
    assert.equal(await page.locator("#password").inputValue(), "", "failed login clears input");
    await login();
    assert.equal(await page.locator("#workspace-list").count(), 0, "single workspace enters directly");
    checked("real-token-login-and-single-workspace");

    const navigation = page.getByRole("navigation", {name: "采集转发导航"});
    const routePaths = await navigation.getByRole("link").evaluateAll(links => links.map(link => link.getAttribute("href")));
    assert.deepEqual(routePaths, ["/", "/acquisition", "/points", "/forwarding", "/communication", "/logs", "/configuration"]);
    for (const forbidden of ["/ops", "/engineering", "/diagnostics", "/password", "/api/v1/projects", "/assets/not-in-manifest.js"]) {
      const response = await context.request.get(origin + forbidden,
        {headers: forbidden.startsWith("/api/") ? {Authorization: `Bearer ${token}`} : {}});
      assert.equal(response.status(), 404, `cropped route ${forbidden}`);
      assert.ok(!(await response.text()).includes("<html"), "unknown request does not return SPA document");
    }
    checked("server-and-navigation-route-cropping");

    await navigation.getByRole("link", {name: "配置管理", exact: true}).click();
    const editor = page.getByRole("textbox", {name: "工程 JSON 草稿", exact: true});
    await editor.waitFor();
    await page.getByRole("button", {name: "新增 IEC104 采集 Client", exact: true}).click();
    await page.locator("#channel-draft-id").fill("web-host-disabled-input");
    await page.locator("#channel-draft-name").fill("浏览器验收禁用采集通道");
    await page.locator("#channel-draft-enabled").uncheck();
    await page.locator("#channel-draft-config-remoteAddress").fill("127.0.0.1");
    await page.getByRole("button", {name: "写入工程编辑区", exact: true}).click();
    const edited = JSON.parse(await editor.inputValue());
    assert.equal(edited.channels[0].id, "web-host-disabled-input");
    assert.equal(edited.channels[0].enabled, false, "fixture never connects to field equipment");
    const beforeSave = await api("/api/v1/config");
    assert.equal(beforeSave.project.channels.length, 0, "editor does not mutate service draft");
    const saved = await clickApi(page.getByRole("button", {name: "保存草稿", exact: true}), "/api/v1/config/draft", "PUT");
    assert.notEqual(saved.draftRevision, initial.draftRevision);
    assert.equal(saved.activeRevision, null, "save does not activate");
    await until(() => api("/api/v1/config"), value => value.draftRevision === saved.draftRevision,
      "saved revision visible");
    await clickApi(page.getByRole("button", {name: "校验草稿", exact: true}), "/api/v1/config/validate", "POST");
    const validated = await api("/api/v1/config");
    assert.equal(validated.validatedRevision, saved.draftRevision);
    assert.equal(validated.activeRevision, null, "validation does not activate");
    checked("common-channel-form-save-and-validate-draft");
    await page.getByRole("button", {name: "应用草稿", exact: true}).click();
    const confirmation = page.getByRole("dialog", {name: "确认应用配置"});
    const applied = await clickApi(confirmation.getByRole("button", {name: "确认", exact: true}),
      "/api/v1/config/apply", "POST", [202]);
    assert.ok(applied.operationId);
    await until(() => api("/api/v1/config/status"), value => value.activeRevision === saved.draftRevision
      && value.state !== "applying", "actual application completes", 20000);
    report.activeRevision = saved.draftRevision;
    const actual = await api("/api/v1/config");
    assert.equal(actual.project.channels[0].enabled, false);
    await page.screenshot({path: path.join(artifacts, "forward-configuration-applied.png"), fullPage: true});
    checked("explicit-apply-and-observed-active-revision");

    await context.setOffline(true);
    await page.getByRole("button", {name: "刷新", exact: true}).click();
    await page.getByText("当前显示的是最近一次快照，操作已暂停。", {exact: true}).waitFor();
    assert.ok(await page.getByRole("button", {name: "校验草稿", exact: true}).isDisabled());
    assert.ok(await page.getByRole("button", {name: "应用草稿", exact: true}).isDisabled());
    await page.screenshot({path: path.join(artifacts, "forward-offline-stale.png"), fullPage: true});
    checked("offline-snapshot-marked-stale-and-writes-disabled");
    await context.setOffline(false);
    await page.getByRole("button", {name: "刷新", exact: true}).click();
    await until(() => page.getByRole("button", {name: "校验草稿", exact: true}).isEnabled(), Boolean,
      "online refresh restores action availability");
    checked("online-refresh-recovers-real-service-state");

    const stored = await page.evaluate(() => ({local: {...localStorage}, session: {...sessionStorage}}));
    assert.ok(!JSON.stringify(stored).includes(token), "token stays out of Web Storage");
    const cookies = await context.cookies();
    assert.ok(!JSON.stringify(cookies).includes(token), "token stays out of cookies");
    await page.reload();
    await page.locator("#login-form").waitFor();
    assert.equal(new URL(page.url()).pathname, "/login");
    assert.equal(await page.locator("#password").inputValue(), "");
    assert.equal(await page.locator("#logout-button").count(), 0);
    await page.screenshot({path: path.join(artifacts, "forward-reload-requires-token.png"), fullPage: true});
    await login();
    await page.locator("#logout-button").click();
    await page.locator("#login-form").waitFor();
    assert.equal(await page.locator("#password").inputValue(), "");
    checked("reload-and-disconnect-clear-memory-credentials");
    assert.deepEqual(pageErrors, [], "no uncaught browser errors");
    assert.ok(!report.api.some(item => /^\/api\/v1\/(?:auth|projects|engineering|control|realtime)(?:\/|$)/.test(item.path)),
      "Forward UI does not call SCADA business APIs");
    checked("no-scada-business-api-or-browser-runtime-errors");
    report.result = "passed";
  } catch (error) {
    report.result = "failed";
    report.error = String(error.message).replaceAll(token || "<no-token>", "<redacted>");
    if (page && !page.isClosed()) {
      await page.locator("#password").fill("").catch(() => {});
      await page.screenshot({path: path.join(artifacts, "failure.png"), fullPage: true}).catch(() => {});
    }
    throw new Error(report.error);
  } finally {
    if (browser) await browser.close().catch(() => {});
    if (service && service.exitCode === null) {
      service.kill("SIGTERM");
      const stopped = await Promise.race([exit, delay(20000, undefined, {ref: false}).then(() => "timeout")]);
      if (stopped === "timeout") {service.kill("SIGKILL"); await exit; report.cleanup = "forced-stop";}
      else report.serviceExitCode = stopped;
    }
    report.api = [...new Map(report.api.map(item => [JSON.stringify(item), item])).values()];
    fs.writeFileSync(path.join(artifacts, "report.json"), JSON.stringify(report, null, 2) + "\n", {mode: 0o600});
    fs.writeFileSync(path.join(artifacts, "service.log"), serviceOutput.replaceAll(token || "<no-token>", "<redacted>"), {mode: 0o600});
    fs.rmSync(directory, {recursive: true, force: true});
    console.log(`Report: ${path.join(artifacts, "report.json")}`);
  }
}
main().catch(error => {console.error(error.message); process.exitCode = 1;});
