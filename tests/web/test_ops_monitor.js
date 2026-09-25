"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const source = fs.readFileSync(path.join(__dirname, "../../web/shell/login.js"), "utf8");
const elements = new Map();
function element(selector) {
  if (!elements.has(selector)) {
    const listeners = new Map();
    elements.set(selector, {
      hidden: false, value: "", textContent: "", disabled: false,
      classList: { toggle() {} },
      addEventListener(type, fn) { listeners.set(type, fn); },
      trigger(type) { listeners.get(type)?.({ preventDefault() {}, currentTarget: this }); },
      querySelector() { return element(`${selector} span`); },
      replaceChildren() {}, append() {}, setAttribute() {}
    });
  }
  return elements.get(selector);
}

const pointState = {
  schemaVersion: 1, projectId: "project-1", nodeId: "node-1",
  instanceId: "instance-1", configRevision: "revision-1", streamId: "stream-1",
  sessionEpoch: "1", nextSequence: "2", availability: "current",
  point: { pointId: "point-1", bindingId: "binding-1", channelId: "channel-1",
    sourceGeneration: "1", value: {kind: "uint64", value: "18446744073709551615"},
    quality: {validity: "good", freshness: "fresh", test: false, substituted: false, raw: null},
    sourceTime: null, receivedTime: {seconds: "1760000000", nanos: 123456789} }
};
const session = {user: {displayName: "操作员"}, availableWorkspaces: [
  {id: "ops", name: "运行监控", entryPath: "/ops"}]};
let latestStatus = 200;
let fetchCount = 0;
const sockets = [];
const timers = new Map();
let nextTimer = 1;

class FakeWebSocket {
  constructor(url) { this.url = url; this.listeners = new Map(); this.closed = false; sockets.push(this); }
  addEventListener(type, fn) { this.listeners.set(type, fn); }
  emit(type, data) { this.listeners.get(type)?.({data}); }
  close() { if (!this.closed) { this.closed = true; this.emit("close"); } }
}

const window = {
  location: {pathname: "/ops", href: "http://127.0.0.1:8080/ops"},
  history: {replaceState(_, __, location) { window.location.pathname = location; },
    pushState(_, __, location) { window.location.pathname = location; }},
  addEventListener() {},
  setTimeout(fn) { const id = nextTimer++; timers.set(id, fn); return id; },
  clearTimeout(id) { timers.delete(id); }
};

const context = vm.createContext({
  window, document: {querySelector: element, createElement: element},
  URL, URLSearchParams, WebSocket: FakeWebSocket,
  fetch: async url => {
    if (url === "/api/v1/auth/me") return {ok: true, status: 200, json: async () => session};
    if (url.startsWith("/api/v1/realtime/points/latest?")) {
      fetchCount++;
      return latestStatus === 200
        ? {ok: true, status: 200, json: async () => pointState}
        : {ok: false, status: latestStatus, json: async () => ({code: "POINT_ACCESS_DENIED"})};
    }
    throw Error(`unexpected fetch: ${url}`);
  }
});
const tick = () => new Promise(resolve => setImmediate(resolve));

(async () => {
  vm.runInContext(source, context);
  await tick();
  assert.equal(element("#ops-panel").hidden, false);
  element("#ops-project-id").value = "project-1";
  element("#ops-node-id").value = "node-1";
  element("#ops-point-id").value = "point-1";
  element("#ops-point-form").trigger("submit");
  await tick();
  assert.equal(fetchCount, 1);
  assert.match(sockets[0].url, /^ws:\/\/127\.0\.0\.1:8080\/api\/v1\/realtime\/points\/subscribe\?/);
  assert.equal(element("#ops-availability").textContent, "待同步");
  sockets[0].emit("open");
  sockets[0].emit("message", JSON.stringify({schemaVersion: 1, messageType: "PointState", state: pointState}));
  assert.equal(element("#ops-availability").textContent, "当前");
  assert.equal(element("#ops-value").textContent, "18446744073709551615");
  assert.equal(element("#ops-source-time").textContent, "未提供");
  assert.equal(element("#ops-received-time").textContent, "1760000000.123456789 Unix 秒");

  sockets[0].emit("message", JSON.stringify({schemaVersion: 1, messageType: "ResyncRequired", reason: "slowClient"}));
  assert.equal(element("#ops-availability").textContent, "待同步");
  assert.equal(timers.size, 1);
  const retry = [...timers.values()][0];
  retry();
  await tick();
  assert.equal(fetchCount, 2);
  assert.equal(sockets.length, 2);
  sockets[1].emit("message", JSON.stringify({schemaVersion: 1, messageType: "PointUnavailable", reason: "notFound"}));
  assert.equal(element("#ops-reading").hidden, true);
  sockets[1].emit("message", JSON.stringify({schemaVersion: 1, messageType: "PointState", state: pointState}));
  assert.equal(element("#ops-availability").textContent, "当前");

  vm.runInContext('navigate("/workspaces")', context);
  assert.equal(sockets[1].closed, true);
  assert.equal(element("#ops-reading").hidden, true);

  vm.runInContext('navigate("/ops")', context);
  latestStatus = 403;
  element("#ops-point-form").trigger("submit");
  await tick();
  assert.equal(sockets.length, 2);
  assert.match(element("#ops-message").textContent, /没有此点的读取权限/);
  console.log("ops monitor: OK");
})().catch(error => { console.error(error); process.exitCode = 1; });
