"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const source = fs.readFileSync(path.join(__dirname, "../../web/shared/communication-inputs/browser.js"), "utf8")
  + "\n" + fs.readFileSync(path.join(__dirname, "../../web/shell/login.js"), "utf8");
const markup = fs.readFileSync(path.join(__dirname, "../../web/shell/index.html"), "utf8");
for (const id of ["draft-create-form", "draft-find-button",
  "draft-channel-form", "draft-channel-check", "draft-channel-find",
  "draft-point-form", "draft-point-check", "draft-point-find",
  "publication-create-form", "publication-source-button",
  "publication-create-button", "publication-create-revision", "publication-create-node",
  "draft-prepare-check", "draft-prepare-save"])
  assert.match(markup, new RegExp(`id="${id}"`));
const elements = new Map();
function element(selector) {
  if (!elements.has(selector)) {
    const listeners = new Map();
    elements.set(selector, {
      hidden: false, value: "", textContent: "", disabled: false, checked: false,
      classList: {toggle() {}},
      addEventListener(type, fn) { listeners.set(type, fn); },
      trigger(type) { listeners.get(type)?.({preventDefault() {}, currentTarget: this}); },
      querySelector() { return element(`${selector} span`); },
      replaceChildren() {}, append() {}, setAttribute() {}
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
const channelRequests = [];
const pointRequests = [];
let sourceLookups = 0;
let projectLookups = 0;
let creationStatus = 201;
let channelRevisionVersion = "1";
const window = {
  location: {pathname: "/engineering", href: "http://127.0.0.1:8080/engineering"},
  history: {replaceState(_, __, location) { window.location.pathname = location; },
    pushState(_, __, location) { window.location.pathname = location; }},
  addEventListener() {}, setTimeout() {}
};
const context = vm.createContext({window,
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
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        basedOnRevisionId: project.activeRevisionId, revisionNumber: "2",
        rowVersion: "1", status: "draft"})};
    }
    if (url === "/api/v1/draft-channels" && options.method === "POST") {
      channelRequests.push(options);
      const body = JSON.parse(options.body);
      channelRevisionVersion = "2";
      return {ok: true, status: 201, json: async () => ({schemaVersion: "1",
        projectId: body.projectId, revisionId: body.revisionId,
        channelId: body.channelId, nodeId: body.nodeId,
        role: "acquisition", protocolId: "iec104", enabled: body.enabled,
        rowVersion: "1", iec104Client: body.iec104Client})};
    }
    if (url.startsWith("/api/v1/draft-channels/revision?")) {
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        basedOnRevisionId: project.activeRevisionId, revisionNumber: "2",
        rowVersion: channelRevisionVersion, status: "draft"})};
    }
    if (url.startsWith("/api/v1/draft-points/revision?")) {
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        basedOnRevisionId: project.activeRevisionId, revisionNumber: "2",
        rowVersion: channelRevisionVersion, status: "draft"})};
    }
    if (url === "/api/v1/draft-points" && options.method === "POST") {
      pointRequests.push(options);
      const body = JSON.parse(options.body);
      channelRevisionVersion = "3";
      return {ok: true, status: 201, json: async () => ({schemaVersion: "1",
        projectId: body.projectId, revisionId: body.revisionId,
        pointId: body.pointId, type: body.type, name: body.name, unit: body.unit,
        iec104Inputs: body.iec104Inputs, historyPolicy: body.historyPolicy,
        rowVersion: "1"})};
    }
    if (url.startsWith("/api/v1/draft-points?")) {
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        pointId: params.get("pointId"), type: "single_point", name: "温度",
        unit: "", iec104Inputs: [], historyPolicy: null, rowVersion: "1"})};
    }
    if (url.startsWith("/api/v1/draft-channels?")) {
      const params = new URL(url, "http://127.0.0.1:8080").searchParams;
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: params.get("projectId"), revisionId: params.get("revisionId"),
        channelId: params.get("channelId"), nodeId: "node-1",
        role: "acquisition", protocolId: "iec104", enabled: false,
        rowVersion: "1", iec104Client: {remoteAddress: "127.0.0.1"}})};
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
    if (url.startsWith("/api/v1/publication-tasks?")) {
      project.status = "active";
      project.activeRevisionId = "revision-after";
      project.rowVersion = "6";
      return {ok: true, status: 200, json: async () => ({schemaVersion: "1",
        projectId: "project-1", publicationId: "activation-1",
        revisionId: "revision-after", nodeId: "node-1", status: "completed",
        updatedAt: "2026-09-26T00:00:00Z"})};
    }
    throw Error(`unexpected fetch: ${url}`);
  }
});
const tick = () => new Promise(resolve => setImmediate(resolve));

(async () => {
  vm.runInContext(source, context);
  await tick();
  await tick();
  assert.equal(element("#publication-source-button").disabled, false);
  assert.equal(element("#publication-create-button").disabled, true);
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
  element("#draft-channel-id").value = "channel-new";
  element("#draft-channel-node").value = "node-1";
  element("#draft-channel-remote").value = "127.0.0.1";
  element("#draft-channel-port").value = "2404";
  element("#draft-channel-common").value = "1";
  element("#draft-channel-reconnect").value = "5000";
  element("#draft-channel-auto").checked = true;
  element("#draft-channel-gi").checked = true;
  element("#draft-channel-enabled").checked = false;
  element("#draft-channel-form").trigger("submit");
  await tick();
  assert.equal(channelRequests.length, 1);
  const channelBody = JSON.parse(channelRequests[0].body);
  assert.equal(channelBody.projectId, "project-1");
  assert.equal(channelBody.revisionId, "revision-new");
  assert.equal(channelBody.expectedRevisionRowVersion, "1");
  assert.equal(channelBody.iec104Client.configType, "iec104Client");
  assert.equal(channelBody.iec104Client.remoteAddress, "127.0.0.1");
  assert.equal(Object.hasOwn(channelBody, "approved"), false);
  assert.equal(channelRequests[0].headers["X-CSRF-Token"], "csrf-token");
  assert.match(element("#draft-channel-message").textContent, /已保存/);
  element("#draft-channel-check").trigger("click");
  await tick();
  assert.equal(element("#draft-channel-version").value, "2");
  element("#draft-channel-find").trigger("click");
  await tick();
  assert.match(element("#draft-channel-message").textContent, /已存在/);
  element("#draft-point-check").trigger("click");
  await tick();
  assert.equal(element("#draft-point-version").value, "2");
  element("#draft-point-id").value = "point-new";
  element("#draft-point-name").value = "开关状态";
  element("#draft-point-type").value = "single_point";
  element("#draft-point-unit").value = "";
  element("#draft-point-binding").value = "binding-1";
  element("#draft-point-channel").value = "channel-new";
  element("#draft-point-ioa").value = "1";
  element("#draft-point-type-id").value = "1";
  element("#draft-point-enabled").checked = true;
  element("#draft-point-history").checked = true;
  element("#draft-point-form").trigger("submit");
  await tick();
  assert.equal(pointRequests.length, 1);
  const pointBody = JSON.parse(pointRequests[0].body);
  assert.equal(pointBody.expectedRevisionRowVersion, "2");
  assert.equal(pointBody.iec104Inputs[0].channelId, "channel-new");
  assert.equal(pointBody.historyPolicy.onValueChange, true);
  assert.equal(pointBody.historyPolicy.inputSource, "realtime");
  assert.equal(Object.hasOwn(pointBody, "approved"), false);
  assert.equal(pointRequests[0].headers["X-CSRF-Token"], "csrf-token");
  assert.match(element("#draft-point-message").textContent, /已保存/);
  element("#draft-point-find").trigger("click");
  await tick();
  assert.match(element("#draft-point-message").textContent, /已存在/);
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
  console.log("publication create: OK");
})().catch(error => { console.error(error); process.exitCode = 1; });
