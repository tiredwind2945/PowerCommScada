"use strict";
// Production SCADA + disposable loopback MySQL fixture only; no interception or state injection.
// All identity changes use the shipped forms and are confined to unique review accounts/roles.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {chromium} = require("playwright");
const target = new URL(process.argv[2] || "http://127.0.0.1:48125");
assert.ok(["http:", "https:"].includes(target.protocol) && ["127.0.0.1", "localhost"].includes(target.hostname)
  && !target.username && !target.password && !target.search && !target.hash, "Use an authorized disposable loopback service");
const origin = target.origin, output = path.resolve(process.argv[3] || "/tmp/powercommscada-identity-ui");
fs.mkdirSync(output, {recursive: true});
const suffix = Date.now().toString(36), username = "identity-review-" + suffix, roleName = "身份只读核验 " + suffix;
const initialPassword = "Temporary identity review phrase " + suffix;
const changedPassword = "Changed identity review phrase " + suffix;
const resetPassword = "Reset identity review phrase " + suffix;
const readOnlySmoke = process.argv[4] === "--read-only";
const adminPassword = process.env.IDENTITY_REVIEW_PASSWORD || "Admin-Identity-Password!2026";

async function main() {
  const browser = await chromium.launch({headless: true, executablePath: process.env.POWERCOMMSCADA_TEST_BROWSER || "/usr/bin/google-chrome"});
  const context = await browser.newContext({viewport: {width: 1440, height: 1080}, locale: "zh-CN", timezoneId: "Asia/Shanghai"});
  const page = await context.newPage(), errors = [], reads = [], writes = [], screenshots = [], bodies = new Map();
  const verified = {}, records = {username, roleName}; let stage = "login", allRetainedVerified = false;
  const track = targetPage => {
    targetPage.on("pageerror", error => errors.push(error.message));
    targetPage.on("request", request => {
      if (new URL(request.url()).pathname !== "/api/v1/iam/administration" || request.method() === "GET") return;
      const body = request.postDataJSON();
      // Never retain passwords, cookies, CSRF, or session tokens in evidence output.
      writes.push({operation: body.operation, projectId: body.projectId, targetUserId: body.targetUserId || "",
        entityId: body.user?.userId || body.role?.roleId || body.binding?.bindingId || body.system?.systemId || "", expectedRowVersion: body.expectedRowVersion || ""});
    });
    targetPage.on("response", async response => {
      const url = new URL(response.url()); if (url.pathname !== "/api/v1/iam/administration") return;
      if (response.request().method() === "GET") {reads.push({section: url.searchParams.get("section"), status: response.status()}); if (response.status() === 200) {try {bodies.set(url.searchParams.get("section"), await response.json());} catch (_) { /* A closing browser can cancel observation after the actual request finished. */ }}}
    });
  };
  track(page);
  const iam = page.locator("#identity-management-root");
  const shot = async (name, targetPage = page) => {const file = path.join(output, name + ".png"); await targetPage.screenshot({path: file}); screenshots.push(file);};
  const settle = async (panel = iam) => {
    await panel.locator(".pc-iam-message").first().waitFor({state: "visible"});
    await page.waitForFunction(selector => {const root = document.querySelector(selector), refresh = root?.querySelector(".pc-iam-heading button"); return root && refresh && !refresh.disabled && root.querySelector(".pc-iam-table-wrap tbody tr td") && /已读取 [0-9]+ 条/.test(root.textContent);}, panel === iam ? "#identity-management-root" : "#identity-audit-root");
    assert.equal(await panel.locator(".pc-iam-message.is-error").count(), 0, await panel.locator(".pc-iam-message").allTextContents());
  };
  const readResponse = (targetPage, section, match = () => true) => targetPage.waitForResponse(response => {const url = new URL(response.url()); return url.pathname === "/api/v1/iam/administration" && url.searchParams.get("section") === section && match(url);});
  const mutation = async (operation, action) => {
    const waiting = page.waitForResponse(response => new URL(response.url()).pathname === "/api/v1/iam/administration" && response.request().method() === "POST" && response.request().postDataJSON().operation === operation);
    await action(); const response = await waiting; assert.equal(response.status(), 200, operation + " returned " + response.status()); const body = await response.json();
    assert.equal(body.schemaVersion, 1); assert.equal(body.projectId, "default-project"); await page.waitForFunction(() => !document.querySelector("#identity-management-root .pc-iam-heading button")?.disabled);
    return body;
  };
  const section = async title => {
    const key = {"用户账号": "users", "角色权限": "roles", "角色与范围": "bindings", "系统主体": "systems", "审计查询": "audit"}[title];
    const wait = readResponse(page, key); await iam.getByRole("button", {name: title, exact: true}).click(); assert.equal((await wait).status(), 200); await settle();
  };
  const editor = () => iam.locator(".pc-iam-editor").last();
  const details = () => iam.locator(".pc-iam-user-details").last();
  const login = async (targetPage, name, password) => {
    await targetPage.goto(origin + "/login"); await targetPage.locator("#username").fill(name); await targetPage.locator("#password").fill(password);
    const wait = targetPage.waitForResponse(response => new URL(response.url()).pathname === "/api/v1/auth/login"); await targetPage.locator("#login-button").click(); assert.equal((await wait).status(), 200);
  };
  const openEngineering = async targetPage => {
    await targetPage.getByRole("link", {name: /工程配置/}).click(); await targetPage.locator("#project-select option[value='default-project']").waitFor({state: "attached"});
    await targetPage.locator("#project-select").selectOption("default-project"); await targetPage.locator("#engineering-other-settings summary").click(); await targetPage.locator("#engineering-nav-users").click();
  };
  const queryUser = async () => {
    if (await details().count()) await details().getByRole("button", {name: "关闭账号详情", exact: true}).click();
    if (!(await iam.getByRole("button", {name: "用户账号", exact: true}).getAttribute("aria-current"))) await section("用户账号");
    await iam.getByLabel("用户名或显示名称", {exact: true}).fill(username); const wait = readResponse(page, "users", url => url.searchParams.get("search") === username);
    await iam.getByRole("button", {name: "查询账号", exact: true}).click(); assert.equal((await wait).status(), 200); await settle();
    return iam.locator(".pc-iam-table-wrap tbody tr").filter({hasText: username});
  };
  let operatorContext;
  try {
    await login(page, "admin", adminPassword); await openEngineering(page); await settle();
    assert.equal(reads[0]?.section, "capabilities", "capability discovery precedes directory probes"); await iam.getByText("admin", {exact: true}).waitFor();
    assert.equal(await page.locator("#engineering-open-publication").isVisible(), false); await shot("users-desktop");
    if (readOnlySmoke) {
      stage = "label smoke";
      await section("角色权限"); await iam.getByRole("button", {name: "编辑", exact: true}).first().click();
      await editor().getByLabel("查找动作权限", {exact: true}).fill("设备");
      await editor().getByText("查看设备", {exact: true}).waitFor(); await editor().getByText("编辑设备", {exact: true}).waitFor(); await editor().getByText("查看设备", {exact: true}).scrollIntoViewIfNeeded(); await shot("role-equipment-labels-desktop");
      await editor().getByLabel("查找动作权限", {exact: true}).fill("工程结构"); await editor().getByText("编辑工程结构", {exact: true}).waitFor(); await shot("role-structure-labels-desktop");
      await editor().getByRole("button", {name: "取消编辑", exact: true}).click();
      await section("审计查询"); await iam.getByRole("combobox", {name: /^筛选时间时区/}).waitFor(); await iam.getByText("筛选时间按所选时区转换；记录时间与查询范围均以 UTC 显示。", {exact: true}).waitFor();
      const knownActions = await iam.locator("#pc-iam-audit-actions option").allTextContents();
      for (const label of ["初始化管理员", "恢复管理员资格", "保存设备目录", "确认告警", "告警激活", "告警恢复", "创建发布任务", "变更发布阶段", "确认发布生效", "恢复发布任务", "核查发布状态"]) assert.ok(knownActions.includes(label), label);
      await iam.getByLabel(/^动作/).fill("iam.role.create"); const auditWait = readResponse(page, "audit", url => url.searchParams.get("action") === "iam.role.create" && !url.searchParams.has("fromUtc")); await iam.getByRole("button", {name: "全部留存", exact: true}).click(); assert.equal((await auditWait).status(), 200); await settle();
      await iam.locator(".pc-iam-table-wrap tbody tr").first().locator("details > summary").filter({hasText: "变更摘要与关联上下文"}).click(); await iam.getByText("变更后角色名称", {exact: true}).first().waitFor(); await iam.getByText("变更后角色名称", {exact: true}).first().scrollIntoViewIfNeeded(); await shot("audit-context-summary-desktop");
      await page.setViewportSize({width: 390, height: 844}); await iam.getByRole("button", {name: "查询审计", exact: true}).scrollIntoViewIfNeeded(); await shot("audit-timezone-mobile-controls"); assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1));
      await section("用户账号"); await iam.getByRole("button", {name: "新建账号", exact: true}).click(); await editor().getByLabel("用户名", {exact: true}).scrollIntoViewIfNeeded(); await shot("create-user-mobile-form"); await editor().getByRole("button", {name: "取消编辑", exact: true}).click();
      const existingUsername = process.argv[5];
      if (existingUsername) {await iam.locator(".pc-iam-add-member summary").click(); await iam.getByLabel("精确用户名", {exact: true}).fill(existingUsername); const candidate = readResponse(page, "memberCandidate"); await iam.getByRole("button", {name: "核对已有账号", exact: true}).click(); const result = await (await candidate).json(); assert.equal(result.users.length, 1); assert.equal(result.users[0].username, existingUsername); await iam.getByRole("button", {name: "确认加入本工程", exact: true}).scrollIntoViewIfNeeded(); await shot("exact-member-read-mobile");}
      assert.deepEqual(errors, []); assert.deepEqual(writes, []); assert.ok(reads.every(value => value.status === 200));
      const result = {origin, browserVersion: browser.version(), result: "passed", readOnly: true, readonlyCoveredByMainFlow: true, equipmentAndStructureLabels: true, auditActionLabels: true, utcFilterHint: true, currentRoleSummary: true, exactMemberRead: !!existingUsername, mobileLayout: true, screenshots, administrationReads: reads.length, identityWrites: 0, runtimeErrors: errors};
      fs.writeFileSync(path.join(output, "label-smoke-result.json"), JSON.stringify(result, null, 2)); console.log(JSON.stringify(result)); await page.locator("#logout-button").click(); return;
    }
    stage = "role template"; await section("角色权限"); await iam.getByRole("button", {name: "新建角色", exact: true}).click();
    await editor().getByLabel("角色名称", {exact: true}).fill(roleName); assert.equal(await editor().getByLabel("角色名称", {exact: true}).getAttribute("maxlength"), "128");
    const dictionary = bodies.get("permissions"), template = dictionary.roleTemplates.find(value => value.permissions.includes("workspace.ops.enter") && value.permissions.includes("point.read") && !value.permissions.some(key => key.startsWith("control.") || key.startsWith("secret.") || key.endsWith(".manage")));
    assert.ok(template, "registered safe viewing template exists"); await editor().getByRole("combobox", {name: /^按模板开始/}).selectOption(template.templateId); await editor().getByRole("button", {name: "使用模板填写", exact: true}).click();
    for (const permission of ["workspace.engineering.enter", "iam.user.read", "iam.role.read", "iam.system.read", "iam.session.read", "audit.read"]) await editor().locator(".pc-iam-permission-row").filter({hasText: permission}).locator("input[type=checkbox]").first().check();
    await editor().getByLabel("查找动作权限", {exact: true}).fill("账号"); assert.ok(await editor().locator(".pc-iam-permission-row").count()); await editor().getByLabel("查找动作权限", {exact: true}).fill(""); await shot("role-template-desktop");
    const roleCreated = await mutation("createRole", () => editor().getByRole("button", {name: "保存变更", exact: true}).click()); records.roleId = roleCreated.roles[0].roleId; assert.deepEqual(roleCreated.roles[0].delegablePermissions, []); verified.roleTemplate = true;
    stage = "create user"; await section("用户账号"); await iam.getByRole("button", {name: "新建账号", exact: true}).click();
    await editor().getByLabel("用户名", {exact: true}).fill(username); await editor().getByLabel("显示名称", {exact: true}).fill("身份浏览器核验 " + suffix); await editor().getByLabel(/^初始口令（首次登录须修改）/).fill(initialPassword);
    assert.equal(await page.locator("#project-select").isDisabled(), true, "unfinished form locks project"); await shot("create-user-desktop");
    const userCreated = await mutation("createUser", () => editor().getByRole("button", {name: "保存变更", exact: true}).click()); records.userId = userCreated.users[0].userId; assert.equal(userCreated.users[0].passwordChangeRequired, true);
    assert.ok(await iam.locator(".pc-iam-enrollment").getByText(/每一步独立保存/).count()); verified.createUser = true;
    stage = "assignment continuation"; await iam.getByRole("button", {name: "继续分配角色与范围", exact: true}).click();
    await editor().getByRole("combobox", {name: /^角色/}).selectOption(records.roleId); assert.equal(await editor().getByRole("combobox", {name: /^用户账号/}).inputValue(), records.userId); assert.equal(await editor().getByRole("combobox", {name: /^用户账号/}).isDisabled(), true);
    await editor().getByRole("combobox", {name: /^数据范围/}).selectOption("station"); await editor().getByRole("button", {name: "高级：按范围标识核对", exact: true}).click(); await editor().getByLabel(/^已核验的范围标识/).fill("scope-" + "a".repeat(122)); assert.equal((await editor().getByLabel(/^已核验的范围标识/).inputValue()).length, 128); await shot("scope-128-form-desktop");
    await editor().getByRole("combobox", {name: /^数据范围/}).selectOption("project"); await shot("assign-user-desktop");
    const assigned = await mutation("createBinding", () => editor().getByRole("button", {name: "保存变更", exact: true}).click()); records.bindingId = assigned.bindings[0].bindingId; assert.equal(assigned.bindings[0].scopeId, "default-project"); verified.assignment = true;
    const preview = readResponse(page, "access"); await iam.getByRole("button", {name: "核验账号有效权限", exact: true}).click(); assert.equal((await preview).status(), 200);
    await details().getByText("首次改密待完成", {exact: true}).waitFor(); await shot("restricted-access-preview-desktop"); assert.equal(await details().getByText("当前有效", {exact: true}).count(), 0); verified.previewRestricted = true;
    await details().getByRole("button", {name: "关闭账号详情", exact: true}).click();
    stage = "first login and readonly UI";
    operatorContext = await browser.newContext({viewport: {width: 1440, height: 1080}, locale: "zh-CN", timezoneId: "Asia/Shanghai"}); const operator = await operatorContext.newPage(); track(operator);
    await login(operator, username, initialPassword); await operator.waitForURL("**/password"); await operator.goto(origin + "/engineering"); await operator.waitForURL("**/password");
    await operator.locator("#current-password").fill(initialPassword); await operator.locator("#new-password").fill(changedPassword); await operator.locator("#confirm-password").fill(changedPassword);
    const changed = operator.waitForResponse(response => new URL(response.url()).pathname === "/api/v1/auth/password"); await operator.locator("#password-form button[type=submit]").click(); assert.equal((await changed).status(), 200); await operator.waitForURL("**/login");
    await login(operator, username, changedPassword); await operator.waitForURL("**/workspaces"); await openEngineering(operator);
    const readerIam = operator.locator("#identity-management-root"); await readerIam.locator(".pc-iam-table-wrap").waitFor(); await operator.waitForFunction(() => !document.querySelector("#identity-management-root .pc-iam-heading button")?.disabled);
    assert.equal(await readerIam.getByRole("button", {name: /新建|全局停用|复制为新角色|^编辑$/}).count(), 0, "readonly capabilities hide write controls"); assert.equal(await readerIam.locator(".pc-iam-add-member").count(), 0); assert.equal(await readerIam.locator(".pc-iam-message.is-error").count(), 0); await shot("readonly-users-desktop", operator); verified.readonlyCapabilities = true;
    stage = "session revoke";
    let userRow = await queryUser(); await userRow.getByRole("button", {name: "账号详情", exact: true}).click(); const sessions = readResponse(page, "sessions"); await details().getByRole("button", {name: "登录会话", exact: true}).click(); assert.equal((await sessions).status(), 200);
    await details().getByRole("button", {name: "退出此会话", exact: true}).last().waitFor(); await shot("sessions-desktop"); const revoked = await mutation("revokeSession", () => details().getByRole("button", {name: "退出此会话", exact: true}).last().click()); assert.equal(revoked.sessions[0].userId, records.userId); assert.ok(revoked.sessions[0].revokedAt); await operator.goto(origin + "/engineering"); await operator.waitForURL("**/login"); verified.revokeSession = true;
    stage = "password reset"; userRow = await queryUser(); await userRow.getByRole("button", {name: "账号详情", exact: true}).click(); await details().getByRole("button", {name: "重置临时口令", exact: true}).click();
    await details().getByLabel("新的临时口令", {exact: true}).fill(resetPassword); await details().getByLabel("确认临时口令", {exact: true}).fill(resetPassword); await shot("reset-password-desktop");
    const reset = await mutation("resetPassword", () => details().getByRole("button", {name: "确认全局重置", exact: true}).click()); assert.equal(reset.users[0].userId, records.userId); assert.equal(reset.users[0].passwordChangeRequired, true); verified.resetPassword = true;
    stage = "remove project member"; userRow = await queryUser(); await userRow.getByRole("button", {name: "账号详情", exact: true}).click(); await details().getByRole("button", {name: "移出本工程", exact: true}).click(); await shot("remove-member-confirmation-desktop");
    const removed = await mutation("removeProjectMember", () => details().getByRole("button", {name: "确认移出本工程", exact: true}).click()); assert.equal(removed.users[0].enabled, true); await queryUser(); assert.equal(await iam.locator(".pc-iam-table-wrap tbody tr").filter({hasText: username}).count(), 0); verified.removeProjectMember = true;
    stage = "add existing member"; await iam.locator(".pc-iam-add-member summary").click(); await iam.getByLabel("精确用户名", {exact: true}).fill(username); const candidate = readResponse(page, "memberCandidate"); await iam.getByRole("button", {name: "核对已有账号", exact: true}).click(); const candidateBody = await (await candidate).json(); assert.equal(candidateBody.targetUserId, records.userId); await iam.getByRole("button", {name: "确认加入本工程", exact: true}).waitFor(); await shot("add-member-confirmation-desktop");
    const added = await mutation("addProjectMember", () => iam.getByRole("button", {name: "确认加入本工程", exact: true}).click()); assert.equal(added.users[0].userId, records.userId); assert.equal(added.users[0].enabled, true); verified.addProjectMember = true;
    userRow = await queryUser(); await userRow.getByRole("button", {name: "全局停用", exact: true}).click(); assert.equal(await editor().getByLabel("账号全局启用（影响全部工程）", {exact: true}).isChecked(), false); const disabled = await mutation("updateUser", () => editor().getByRole("button", {name: "保存变更", exact: true}).click()); assert.equal(disabled.users[0].enabled, false); verified.globalDisable = true;
    stage = "related audit and CSV"; userRow = await queryUser(); await userRow.getByRole("button", {name: "账号详情", exact: true}).click(); const related = readResponse(page, "audit", url => url.searchParams.get("relatedUserId") === records.userId); await details().getByRole("button", {name: "查看相关审计", exact: true}).click(); assert.equal((await related).status(), 200); await settle(); await iam.getByText(/不会按当前角色绑定反推历史影响/).waitFor();
    const retained = readResponse(page, "audit", url => !url.searchParams.has("fromUtc") && !url.searchParams.has("untilUtc")); await iam.getByRole("button", {name: "全部留存", exact: true}).click(); const retainedResponse = await retained; assert.equal(retainedResponse.status(), 200); const auditBody = await retainedResponse.json(); assert.ok(auditBody.audit.some(row => row.action === "iam.user.create")); assert.ok(auditBody.audit.some(row => row.action === "iam.binding.create")); assert.ok(auditBody.audit.some(row => row.action === "iam.session.revoke")); assert.ok(auditBody.audit.some(row => row.action === "iam.member.remove")); assert.ok(auditBody.audit.some(row => row.action === "iam.member.add")); assert.ok(auditBody.audit.every(row => row.moduleId && row.stableId && row.context.requestId)); await settle(); allRetainedVerified = true; await shot("related-audit-desktop");
    const downloadWait = page.waitForEvent("download"); await iam.getByRole("button", {name: "导出 CSV（最多 1000 条）", exact: true}).click(); const download = await downloadWait; const csvPath = path.join(output, "related-audit.csv"); await download.saveAs(csvPath); const csv = fs.readFileSync(csvPath, "utf8"); assert.match(csv, /稳定审计标识/); assert.match(csv, /iam.binding.create/); assert.match(csv, new RegExp(records.userId)); verified.auditContextAndExport = true;
    stage = "systems and responsive"; await section("系统主体"); await iam.getByRole("button", {name: "新建系统主体", exact: true}).click(); assert.ok(await editor().getByText(/初始状态：停用/).count()); assert.equal(await editor().getByLabel("对端身份说明", {exact: true}).getAttribute("maxlength"), "512"); await shot("create-system-desktop"); await editor().getByRole("button", {name: "取消编辑", exact: true}).click();
    await section("审计查询"); await page.setViewportSize({width: 390, height: 844}); await shot("audit-mobile"); await iam.getByRole("button", {name: "查询审计", exact: true}).scrollIntoViewIfNeeded(); await shot("audit-mobile-controls"); assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1), "body has no horizontal overflow");
    await section("用户账号"); await iam.getByRole("button", {name: "新建账号", exact: true}).click(); await shot("create-user-mobile"); await editor().getByRole("button", {name: "取消编辑", exact: true}).click(); await page.setViewportSize({width: 1440, height: 1080}); verified.mobileLayout = true;
    stage = "diagnostics audit"; await page.locator("#engineering-back-button").click(); await page.getByRole("link", {name: /调试维护/}).click(); const diagnostic = page.locator("#identity-audit-root"); await diagnostic.locator(".pc-iam-project-form select option[value='default-project']").waitFor({state: "attached"}); await diagnostic.locator(".pc-iam-project-form select").selectOption("default-project"); await settle(diagnostic); await shot("diagnostics-audit-desktop"); verified.diagnosticsAudit = true;
    assert.deepEqual(errors, []); assert.ok(reads.every(value => value.status === 200), JSON.stringify(reads)); assert.ok(writes.every(value => value.projectId === "default-project" && (!value.targetUserId || value.targetUserId === records.userId)), "writes remain confined to disposable target");
    const result = {origin, browserVersion: browser.version(), result: "passed", records, verified, screenshots, administrationReads: reads.length, readStatuses: reads, allRetainedVerified, runtimeErrors: errors, identityWrites: writes}; fs.writeFileSync(path.join(output, "result.json"), JSON.stringify(result, null, 2)); console.log(JSON.stringify(result)); await page.locator("#logout-button").click();
  } catch (error) {await shot("failure"); fs.writeFileSync(path.join(output, "failure.json"), JSON.stringify({origin, stage, message: error.message, records, reads, writes, errors}, null, 2)); throw new Error(stage + ": " + error.message);}
  finally {await operatorContext?.close(); await browser.close();}
}
main().catch(error => {console.error(error.message); process.exitCode = 1;});
