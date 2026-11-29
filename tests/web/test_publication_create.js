"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const {controllerSource, initialController} = require("./scada_controller_harness.js");
const source = controllerSource();
const markup = fs.readFileSync(path.join(__dirname, "../../web/hosts/scada/workspace.html"), "utf8");
for (const id of ["draft-create-form", "draft-find-button",
  "acquisition-management-root",
  "engineering-nav-acquisition", "engineering-nav-forwarding",
  "engineering-nav-publication", "engineering-nav-users",
  "publication-create-form", "publication-source-button",
  "publication-create-button", "publication-create-revision", "publication-create-node",
  "draft-prepare-check", "draft-prepare-save"])
  assert.match(markup, new RegExp(`id="${id}"`));
const elements = new Map();
function element(selector) {
  if (!elements.has(selector)) {
    const listeners = new Map();
    elements.set(selector, {
      hidden: false, value: "", textContent: "", disabled: false, checked: false, children: [], dataset: {},
      insertBefore(child) {child.parentNode=this;},
      classList: {toggle() {}},
      addEventListener(type, fn) { listeners.set(type, fn); },
      trigger(type) { listeners.get(type)?.({preventDefault() {}, currentTarget: this}); },
      querySelector() { return element(`${selector} span`); },
      prepend(child) { child.parentNode = this; },
      replaceChildren() {}, append() {}, setAttribute() {}, removeAttribute() {}
    });
  }
  return elements.get(selector);
}

const project = {projectId: "project-1", name: "工程一", status: "active",
  activeRevisionId: "revision-current", rowVersion: "3"};
const session = {csrfToken: "csrf-token", user: {displayName: "工程师"},
  availableWorkspaces: [{id: "engineering", name: "工程配置", entryPath: "/engineering"}]};
const requests = [];
const draftRequests = [];
const revisionRequests = [];
const dispatchRequests = [];
const publicationLookups = [];
let dispatchFault = null;
let publicationLookupReply = null;
let publicationLookupStatus = 200;
let sourceLookups = 0;
let projectLookups = 0;
let deferRevision = false;
let releaseRevision;
let creationStatus = 201;
let completedRevision = "revision-after";
let channelContext;
let pointContext;
let bindingContext;
let acquisitionContext;
const window = {
  businessViews: {updateAcquisition(context) {acquisitionContext = context; channelContext = context.channel; pointContext = context.point; bindingContext = context.binding;}, reset() {}},
  location: {pathname: "/engineering", href: "http://127.0.0.1:8080/engineering"},
  history: {replaceState(_, __, location) { window.location.pathname = location; },
    pushState(_, __, location) { window.location.pathname = location; }},
  addEventListener() {}, setTimeout() {}
};
const context = vm.createContext({window, AbortController, AbortSignal,
  document: {querySelector: element, createElement: element}, URL, URLSearchParams,
  fetch: async (url, options = {}) => {
    if (url === "/api/v1/auth/me")
      return {ok: true, status: 200, json: async () => session};
    if (url.startsWith("/api/v1/projects?")) {
      ++projectLookups;
      return {ok: true, status: 200, json: async () =>
        ({schemaVersion: "1", projects: [project], nextAfterProjectId: null})};
    }
    if (url.startsWith("/api/v1/iam/users?"))
      return {ok: true, status: 200, json: async () =>
        ({schemaVersion: "1", projectId: project.projectId, users: [], nextAfterUserId: null})};
    if (url.startsWith("/api/v1/draft-revisions/list?"))
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: project.projectId, activeRevisionId: project.activeRevisionId,
        projectRowVersion: project.rowVersion, drafts: [], nextBeforeRevisionNumber: null})};
    if (url.startsWith("/api/v1/draft-artifacts?"))
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: "project-1", revisionId: "revision-draft", nodeId: "node-1",
        revisionRowVersion: "9007199254740993", artifactRowVersion: "0",
        artifactCurrent: false})};
    if (url === "/api/v1/draft-revisions" && options.method === "POST") {
      revisionRequests.push(options);
      const body = JSON.parse(options.body);
      project.rowVersion = String(Number(project.rowVersion) + 1);
      return {ok: true, status: 201, json: async () => ({schemaVersion: "1",
        projectId: body.projectId, revisionId: body.revisionId,
        basedOnRevisionId: body.expectedActiveRevisionId,
        revisionNumber: "2", rowVersion: "1", status: "draft"})};
    }
    if (url.startsWith("/api/v1/draft-revisions?")) {
      if (deferRevision) await new Promise(resolve => {releaseRevision = resolve;});
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        basedOnRevisionId: project.activeRevisionId, revisionNumber: "2",
        rowVersion: "1", status: "draft"})};
    }
    if (url === "/api/v1/draft-artifacts" && options.method === "POST") {
      draftRequests.push(options);
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: "project-1", revisionId: "revision-draft", nodeId: "node-1",
        sourceRowVersion: "9007199254740993", artifactRowVersion: "2"})};
    }
    if (url.startsWith("/api/v1/publication-sources?")) {
      sourceLookups++;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: "project-1", revisionId: "revision-draft", nodeId: "node-1",
        sourceRowVersion: "9007199254740993", artifactRowVersion: "2",
        expectedActualRevision: project.status === "pending_activation"
          ? null : "revision-current",
        activationRequired: project.status === "pending_activation"})};
    }
    if (["/api/v1/publication-tasks", "/api/v1/activation-tasks"].includes(url)
        && options.method === "POST") {
      requests.push({url, options});
      const body = JSON.parse(options.body);
      return creationStatus === 201
        ? {ok: true, status: 201, json: async () => ({schemaVersion: "1",
          projectId: body.projectId, publicationId: body.publicationId,
          revisionId: body.revisionId, nodeId: body.nodeId,
          status: "pending_authorization", updatedAt: "2026-09-25T00:00:00Z"})}
        : {ok: false, status: 409, json: async () => ({code: "PUBLICATION_SOURCE_CONFLICT"})};
    }
    if (["/api/v1/publication-tasks/dispatch", "/api/v1/publication-tasks/reconcile"].includes(url)
        && options.method === "POST") {
      dispatchRequests.push({url, options});
      if (dispatchFault === "network") throw TypeError("accepted request lost its reply");
      if (dispatchFault === "invalid202") return {ok: true, status: 202,
        json: async () => {throw Error("truncated reply");}};
      if (dispatchFault === 503) return {ok: false, status: 503,
        json: async () => ({code: "DISPATCH_RESULT_UNKNOWN"})};
      const body = JSON.parse(options.body);
      return {ok: true, status: 202, json: async () => ({schemaVersion: "1",
        projectId: body.projectId, publicationId: body.publicationId, accepted: true})};
    }
    if (url.startsWith("/api/v1/publication-tasks?")) {
      publicationLookups.push(new URL(url, "http://127.0.0.1:8080").searchParams);
      if (publicationLookupReply) return {ok: publicationLookupStatus === 200,
        status: publicationLookupStatus, json: async () => publicationLookupReply};
      project.status = "active";
      project.activeRevisionId = completedRevision;
      project.rowVersion = "6";
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: "project-1", publicationId: "activation-1",
        revisionId: completedRevision, nodeId: "node-1", status: "completed",
        updatedAt: "2026-09-26T00:00:00Z"})};
    }
    throw Error(`unexpected fetch: ${url}`);
  }
});
const tick = () => new Promise(resolve => setImmediate(resolve));

(async () => {
  context.controllerInitial = initialController({element, session, window, views:window.businessViews});
  vm.runInContext(source, context);
  context.controllerInitial.update = value => {context.nextControllerProps=value;vm.runInContext("update(nextControllerProps)",context);};
  await tick();
  await tick();
  assert.equal(element("#publication-source-button").disabled, false);
  assert.equal(element("#publication-create-button").disabled, true);
  // An active project opens the existing published overview by default.
  assert.equal(element("#engineering-setup-root").hidden, true);
  assert.equal(element("#engineering-layout").hidden, false);
  element("#engineering-start-edit").trigger("click");
  await tick();
  element("#engineering-nav-acquisition").trigger("click");
  assert.equal(element("#engineering-acquisition-view").hidden, false);
  element("#engineering-nav-forwarding").trigger("click");
  assert.equal(element("#engineering-acquisition-view").hidden, true);
  assert.equal(element("#engineering-forwarding-view").hidden, false);
  assert.equal(vm.runInContext("state.engineering.view", context), "forwarding");
  element("#engineering-nav-publication").trigger("click");
  assert.equal(element("#engineering-forwarding-view").hidden, true);
  assert.equal(element("#engineering-publication-view").hidden, false);
  acquisitionContext.onPendingChange(true);
  assert.equal(element("#project-select").disabled, true);
  assert.equal(element("#draft-create-button").disabled, true);
  assert.equal(element("#draft-find-button").disabled, true);
  // Holding unsaved fields must not disable the editor's own Save action.
  assert.equal(channelContext.editable, true);
  assert.equal(pointContext.editable, true);
  acquisitionContext.onPendingChange(false);
  assert.equal(element("#project-select").disabled, false);
  element("#draft-create-id").value = "revision-new";
  element("#draft-create-note").value = "增加采集点";
  element("#draft-create-form").trigger("submit");
  await tick();
  await tick();
  assert.equal(revisionRequests.length, 1);
  assert.deepEqual(JSON.parse(revisionRequests[0].body), {
    schemaVersion: "1", projectId: "project-1", revisionId: "revision-new",
    expectedActiveRevisionId: "revision-current",
    expectedProjectRowVersion: "3", changeNote: "增加采集点"
  });
  assert.equal(revisionRequests[0].headers["X-CSRF-Token"], "csrf-token");
  assert.equal(element("#publication-create-revision").value, "revision-new");
  element("#draft-find-button").trigger("click");
  await tick();
  assert.match(element("#draft-create-message").textContent, /已存在/);
  assert.equal(channelContext.projectId, "project-1");
  assert.equal(channelContext.revisionId, "revision-new");
  assert.equal(channelContext.csrfToken, "csrf-token");
  assert.equal(pointContext.projectId, "project-1");
  assert.equal(pointContext.revisionId, "revision-new");
  assert.equal(pointContext.csrfToken, "csrf-token");
  assert.equal(bindingContext.projectId, "project-1");
  assert.equal(bindingContext.revisionId, "revision-new");
  assert.equal(bindingContext.csrfToken, "csrf-token");
  element("#draft-create-id").value = "revision-delayed";
  deferRevision = true;
  element("#draft-find-button").trigger("click");
  assert.equal(pointContext.editable, false, "draft lookup must lock opening editors");
  // A pending editor notification from the previous React render may arrive late.
  acquisitionContext.onPendingChange(true);
  releaseRevision();
  await tick();
  assert.equal(channelContext.revisionId, "revision-new", "late draft lookup must preserve pending input");
  assert.match(element("#draft-create-message").textContent, /保存或取消当前编辑/);
  deferRevision = false;
  acquisitionContext.onPendingChange(false);
  element("#draft-create-id").value = "revision-new";
  const staleContext = pointContext;
  const refreshBeforeStale = pointContext.refreshVersion;
  vm.runInContext("state.epoch += 1", context);
  staleContext.onChanged("revision-new");
  assert.equal(vm.runInContext("state.engineering.pointRefreshVersion", context), refreshBeforeStale);
  vm.runInContext("state.epoch -= 1", context);
  const bindingRefresh = bindingContext.refreshVersion;
  const pointRefresh = pointContext.refreshVersion;
  channelContext.onChanged("revision-new");
  assert.equal(pointContext.refreshVersion, pointRefresh + 1);
  assert.equal(bindingContext.refreshVersion, bindingRefresh + 1);
  const channelRefresh = channelContext.refreshVersion;
  pointContext.onChanged("revision-new");
  assert.equal(channelContext.refreshVersion, channelRefresh + 1);
  assert.equal(bindingContext.refreshVersion, bindingRefresh + 2);
  const pointAfter = pointContext.refreshVersion;
  bindingContext.onChanged("revision-new");
  assert.equal(pointContext.refreshVersion, pointAfter + 1);
  assert.equal(channelContext.refreshVersion, channelRefresh + 2);
  assert.equal(element("#publication-create-source-version").value, "");
  assert.equal(element("#publication-create-artifact-version").value, "");
  element("#publication-create-id").value = "publication-1";
  element("#publication-create-revision").value = "revision-draft";
  element("#publication-create-node").value = "node-1";
  element("#draft-prepare-check").trigger("click");
  await tick();
  assert.equal(element("#draft-prepare-revision-version").value, "9007199254740993");
  assert.equal(element("#draft-prepare-save").disabled, false);
  element("#draft-prepare-save").trigger("click");
  await tick();
  assert.equal(draftRequests.length, 1);
  assert.equal(JSON.parse(draftRequests[0].body).expectedArtifactRowVersion, "0");
  assert.equal(draftRequests[0].headers["X-CSRF-Token"], "csrf-token");
  assert.match(element("#draft-prepare-message").textContent, /已保存/);
  assert.equal(element("#draft-prepare-save").disabled, true);
  element("#publication-source-button").trigger("click");
  await tick();
  assert.equal(sourceLookups, 1);
  assert.equal(element("#publication-create-source-version").value, "9007199254740993");
  assert.equal(element("#publication-create-artifact-version").value, "2");
  assert.equal(element("#publication-create-button").disabled, false);
  assert.match(element("#publication-create-baseline").textContent, /revision-current/);
  element("#publication-create-form").trigger("submit");
  await tick();
  assert.equal(requests.length, 1);
  assert.equal(requests[0].options.headers["X-CSRF-Token"], "csrf-token");
  assert.deepEqual(JSON.parse(requests[0].options.body), {
    schemaVersion: "1", publicationId: "publication-1", projectId: "project-1",
    revisionId: "revision-draft", nodeId: "node-1",
    sourceRowVersion: "9007199254740993", artifactRowVersion: "2",
    expectedActualRevision: "revision-current"
  });
  assert.equal(element("#publication-task-id").value, "publication-1");
  assert.equal(element("#publication-task-status").textContent, "待授权");
  assert.match(element("#publication-create-message").textContent, /尚未向节点派发/);

  creationStatus = 409;
  element("#publication-create-id").value = "publication-2";
  element("#publication-source-button").trigger("click");
  await tick();
  element("#publication-create-form").trigger("submit");
  await tick();
  assert.equal(requests.length, 2);
  assert.match(element("#publication-create-message").textContent, /已变化/);
  assert.equal(element("#publication-task-id").value, "publication-1");
  creationStatus = 201;
  project.status = "pending_activation";
  project.activeRevisionId = null;
  element("#publication-create-id").value = "activation-1";
  element("#publication-source-button").trigger("click");
  await tick();
  assert.equal(element("#publication-create-button").disabled, false);
  assert.match(element("#publication-create-baseline").textContent, /首次激活/);
  element("#publication-create-form").trigger("submit");
  await tick();
  assert.equal(requests[2].url, "/api/v1/activation-tasks");
  assert.equal(JSON.parse(requests[2].options.body).expectedActualRevision, null);
  assert.equal(Object.hasOwn(JSON.parse(requests[2].options.body), "activationRequired"), false);
  assert.match(element("#publication-create-message").textContent, /激活任务已保存/);
  element("#draft-create-id").value = "revision-first";
  element("#draft-create-form").trigger("submit");
  await tick();
  assert.equal(revisionRequests.length, 2);
  assert.equal(JSON.parse(revisionRequests[1].body).expectedActiveRevisionId, null);
  assert.equal(JSON.parse(revisionRequests[1].body).expectedProjectRowVersion, "4");
  const previousLookups = projectLookups;
  element("#publication-task-form").trigger("submit");
  await tick();
  assert.equal(projectLookups, previousLookups + 1);
  assert.equal(element("#publication-create-button").disabled, true);
  assert.equal(element("#publication-create-source-version").value, "");
  element("#draft-create-id").value = "revision-following";
  element("#draft-create-form").trigger("submit");
  await tick();
  assert.equal(JSON.parse(revisionRequests[2].body).expectedActiveRevisionId, "revision-after");
  assert.equal(JSON.parse(revisionRequests[2].body).expectedProjectRowVersion, "6");
  completedRevision = "revision-following";
  element("#publication-task-form").trigger("submit");
  await tick();
  assert.equal(channelContext.revisionId, "", "published revision must leave the draft editor");
  assert.equal(element("#engineering-draft-selector").open, false,
    "publication completion does not force the advanced draft popover open");
  assert.equal(element("#engineering-start-edit").hidden, false,
    "publication completion offers the regular editing entry");
  assert.match(element("#draft-create-message").textContent, /后续修改请.*创建新草稿/);
  element("#draft-create-id").value = "revision-pending";
  element("#draft-create-form").trigger("submit");
  await tick();
  acquisitionContext.onPendingChange(true);
  completedRevision = "revision-pending";
  element("#publication-task-form").trigger("submit");
  await tick();
  assert.equal(channelContext.revisionId, "revision-pending", "publication query must preserve pending fields");
  assert.equal(channelContext.editable, false);
  assert.match(acquisitionContext.editingNotice, /未提交的编辑已保留/);
  acquisitionContext.onPendingChange(false);
  assert.equal(channelContext.revisionId, "");

  // Advanced dispatch uses the same no-replay boundary even without a simple
  // prepared review. Queued events deliberately fire disabled controls here.
  for (const fault of ["network", "invalid202", 503, "accepted"]) {
    const originalTask = {schemaVersion: "1", projectId: "project-1",
      publicationId: `legacy-${fault}`, revisionId: "legacy-draft", nodeId: "node-1",
      expectedActualRevision: project.activeRevisionId, status: "pending_authorization",
      rowVersion: "1", createdAt: "2026-10-12T00:00:00Z", updatedAt: "2026-10-12T00:00:00Z"};
    context.legacyTaskSeed = originalTask;
    vm.runInContext("state.engineering.flow = emptyEngineering().flow; state.engineering.publicationInspection = {task:legacyTaskSeed, message:''}; renderEngineering()", context);
    dispatchFault = fault;
    const attempts = dispatchRequests.length;
    element("#publication-dispatch-button").trigger("click");
    await tick();
    assert.equal(dispatchRequests.length, attempts + 1);
    assert.deepEqual(JSON.parse(dispatchRequests.at(-1).options.body), {
      schemaVersion: "1", projectId: "project-1", publicationId: originalTask.publicationId, nodeId: "node-1"
    });
    assert.equal(vm.runInContext("state.engineering.flow.phase", context), "waiting");
    assert.equal(element("#publication-dispatch-button").disabled, true);
    assert.equal(element("#project-select").disabled, true);
    assert.equal(channelContext.editable, false);
    const creates = requests.length;
    element("#publication-dispatch-button").trigger("click");
    element("#publication-create-form").trigger("submit");
    element("#engineering-open-publication").trigger("click");
    element("#publication-flow-cancel").trigger("click");
    await tick();
    assert.equal(dispatchRequests.length, attempts + 1, "uncertain advanced dispatch cannot be repeated");
    assert.equal(requests.length, creates, "uncertain advanced dispatch cannot be replaced with a new task");
    assert.equal(vm.runInContext("state.engineering.flow.phase", context), "waiting", "returning to editing preserves the lock");

    publicationLookupStatus = 503;
    publicationLookupReply = {message: "暂时无法核验"};
    element("#publication-task-id").value = "unrelated-task";
    element("#publication-flow-prepare").trigger("click");
    await tick();
    assert.equal(publicationLookups.at(-1).get("publicationId"), originalTask.publicationId,
      "lookup uses the captured task rather than a newly typed ID");
    assert.equal(vm.runInContext("state.engineering.flow.phase", context), "waiting");
    assert.equal(dispatchRequests.length, attempts + 1);

    publicationLookupStatus = 200;
    publicationLookupReply = {...originalTask, nodeId: "other-node"};
    element("#publication-task-form").trigger("submit");
    await tick();
    assert.equal(vm.runInContext("state.engineering.flow.phase", context), "waiting", "wrong identity cannot release the lock");

    publicationLookupReply = {...originalTask};
    element("#publication-flow-prepare").trigger("click");
    await tick();
    assert.equal(vm.runInContext("state.engineering.flow.phase", context), "idle", "authoritative GET restores the editable view");
    assert.equal(element("#project-select").disabled, false);
    assert.equal(element("#publication-dispatch-button").disabled, true,
      "a verified pending task is not replayed through the old dispatch button");
    element("#publication-dispatch-button").trigger("click");
    await tick();
    assert.equal(dispatchRequests.length, attempts + 1);
  }
  publicationLookupReply = null;
  context.completedDraftChoices = [{revisionId: "choice-1", revisionNumber: "7", changeNote: "连接修改", updatedAtUtc: "2026-10-12T00:00:00Z"},
    {revisionId: "choice-2", revisionNumber: "6", changeNote: "点表修改", updatedAtUtc: "2026-10-12T00:00:00Z"}];
  vm.runInContext("state.engineering.channelRevisionId = ''; state.engineering.draftCandidates = completedDraftChoices; state.engineering.flow.phase = 'completed'; state.engineering.flow.message = '发布完成，节点已确认此版本。'; renderEngineering()", context);
  assert.match(element("#engineering-work-status").textContent, /请选择后继续编辑/);
  assert.match(element("#publication-flow-status").textContent, /发布完成/, "publication view retains the completed task message");
  console.log("publication create: OK");
})().catch(error => { console.error(error); process.exitCode = 1; });
