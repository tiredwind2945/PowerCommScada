"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const {controllerSource, initialController} = require("./scada_controller_harness.js");
const source = controllerSource();
const elements = new Map();
function element(selector) {
  if (!elements.has(selector)) {
    const listeners = new Map();
    elements.set(selector, {
      hidden: false, value: "", textContent: "", disabled: false, children: [],
      insertBefore(child) {child.parentNode=this;},
      classList: { toggle() {} },
      addEventListener(type, fn) { listeners.set(type, fn); },
      trigger(type) { listeners.get(type)?.({ preventDefault() {}, currentTarget: this }); },
      querySelector() { return element(`${selector} span`); },
      replaceChildren(...children) { this.children = children; },
      prepend(...children) {this.children.unshift(...children);for(const child of children)child.parentNode=this;},
      append(...children) { this.children.push(...children); }, setAttribute() {}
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
const session = {user: {userId: "operator-1", displayName: "操作员"}, csrfToken: "csrf-first-session", availableWorkspaces: [
  {id: "ops", name: "运行监控", entryPath: "/ops"}]};
let latestStatus = 200;
let fetchCount = 0;
let historyStatus = 200;
let historyFetchCount = 0;
let historyUrl = "";
let historyResponseHook = null;
let trendStatus = 200;
let trendFetchCount = 0;
let trendUrl = "";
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
  setTimeout(fn) { const id = nextTimer++; timers.set(id, () => {timers.delete(id); fn();}); return id; },
  clearTimeout(id) { timers.delete(id); }
};

const context = vm.createContext({
  AbortController, AbortSignal, window, addEventListener() {}, removeEventListener() {}, document: {querySelector: element, createElement: element,
    createElementNS: (_, name) => element(`svg:${name}`)},
  URL, URLSearchParams, WebSocket: FakeWebSocket,
  fetch: async url => {
    if (url === "/api/v1/auth/me") return {ok: true, status: 200, json: async () => session};
    if (url.startsWith("/api/v1/realtime/points/latest?")) {
      fetchCount++;
      return latestStatus === 200
        ? {ok: true, status: 200, json: async () => pointState}
        : {ok: false, status: latestStatus, json: async () => ({code: "POINT_ACCESS_DENIED"})};
    }
    if (url.startsWith("/api/v1/history/points?")) {
      historyUrl = url;
      historyFetchCount++;
      const params = new URL(url, "http://127.0.0.1").searchParams;
      const nextPage = params.has("afterSequence");
      const reply = historyStatus === 200
        ? {ok: true, status: 200, json: async () => ({schemaVersion: 1,
          projectId: "project-1", pointId: "point-1", truncated: !nextPage,
          from: {seconds: params.get("fromSeconds"), nanos: 0},
          through: {seconds: params.get("throughSeconds"), nanos: 0},
          nextAfter: nextPage ? null : {seconds: String(Number(params.get("fromSeconds")) + 1), nanos: 123456789,
            nodeId: "node-1", instanceId: "instance-1", streamId: "stream-1",
            sessionEpoch: "1", sequence: "1"},
          samples: [{nodeId: "node-1", streamId: "stream-1", sequence: nextPage ? "2" : "1",
            point: nextPage ? {...pointState.point, value: {kind: "float64", value: 1.25}}
              : pointState.point}]})}
        : {ok: false, status: historyStatus,
          json: async () => ({code: "HISTORY_ACCESS_DENIED"})};
      return historyResponseHook ? historyResponseHook(reply) : reply;
    }
    if (url.startsWith("/api/v1/history/events?")) {
      historyUrl = url; historyFetchCount++;
      const params = new URL(url, "http://127.0.0.1").searchParams;
      const second = params.has("afterSequence");
      const reply = historyStatus === 200
        ? {ok: true, status: 200, json: async () => ({schemaVersion: 1,
        projectId: "project-1", pointId: "point-1", truncated: !second,
        from: {seconds: params.get("fromSeconds"), nanos: 0},
        through: {seconds: params.get("throughSeconds"), nanos: 0},
        nextAfter: second ? null : {seconds: params.get("fromSeconds"), nanos: 0,
          nodeId: "node-1", streamId: "events-1", sequence: "1"},
        samples: [{projectId: "project-1", nodeId: "node-1", streamId: "events-1",
          event: {...pointState.point, eventKind: "pointTransition", eventId: "event-1",
            sequence: second ? "2" : "1", origin: "replay", effectiveConfigRevision: "old-revision"}}]})}
        : {ok: false, status: historyStatus,
          json: async () => ({code: "HISTORY_ACCESS_DENIED"})};
      return historyResponseHook ? historyResponseHook(reply) : reply;
    }
    if (url.startsWith("/api/v1/history/trends?")) {
      trendUrl = url;
      trendFetchCount++;
      const params = new URL(url, "http://127.0.0.1").searchParams;
      const pointIds = params.get("pointIds").split(",");
      return trendStatus === 200
        ? {ok: true, status: 200, json: async () => ({schemaVersion: 1,
          projectId: "project-1", requestedMaxSamples: 100,
          sampling: params.get("sampling") || "raw",
          limitPerPoint: Math.floor(100 / pointIds.length),
          from: {seconds: params.get("fromSeconds"), nanos: 0},
          through: {seconds: params.get("throughSeconds"), nanos: 0},
          series: pointIds.map((pointId, index) => ({pointId,
            truncated: !params.has("sampling") && index === 1,
            scannedCount: params.has("sampling") ? 20 : undefined,
            samples: [{nodeId: "node-1", streamId: "stream-1",
              sequence: "1", point: {...pointState.point, pointId,
                receivedTime: {seconds: String(Number(params.get("fromSeconds")) + 1), nanos: 0},
                value: index === 1 ? {kind: "float64", value: 1.25} : pointState.point.value}}]}))})}
        : {ok: false, status: trendStatus,
          json: async () => ({code: "HISTORY_ACCESS_DENIED"})};
    }
    throw Error(`unexpected fetch: ${url}`);
  }
});
const tick = () => new Promise(resolve => setImmediate(resolve));

(async () => {
  const dataContexts = [];
  const alarmContexts = [];
  context.controllerInitial = initialController({element, session, window, workspace:"ops",
    views:{updateDataBrowser(value){dataContexts.push(value);},
      updateAlarmRuntime(value){alarmContexts.push(value);}}});
  vm.runInContext(source, context);
  context.controllerInitial.update = value => {context.nextControllerProps=value;vm.runInContext("update(nextControllerProps)",context);};
  const alarmTools = element("#ops-alarm-tools");
  const assertAlarmContext = (visible, token, entry) => {
    assert.equal(alarmContexts.at(-1).visible, visible, `${entry} must update the alarm module visibility`);
    assert.equal(alarmContexts.at(-1).actorUserId, "operator-1", `${entry} must supply the authenticated actor for original recovery references`);
    assert.equal(alarmContexts.at(-1).csrfToken, token, `${entry} must supply the current session token`);
  };
  alarmTools.open = true;
  element("#ops-tab-alarms").trigger("click");
  assertAlarmContext(true, "csrf-first-session", "alarm route render");
  let alarmUpdates = alarmContexts.length;
  alarmTools.open = false;
  alarmTools.trigger("toggle");
  assert.equal(alarmContexts.length, alarmUpdates + 1);
  assertAlarmContext(false, "csrf-first-session", "alarm tools close toggle");
  alarmTools.open = true;
  alarmTools.trigger("toggle");
  assertAlarmContext(true, "csrf-first-session", "alarm tools open toggle");
  element("#ops-tab-history").trigger("click");
  assert.equal(dataContexts.at(-1).visible, true);
  assert.equal(dataContexts.at(-1).mode, "history");
  assert.equal(dataContexts.at(-1).actorUserId, "operator-1", "history tasks use the current authenticated actor for original-task storage");
  assert.equal(dataContexts.at(-1).csrfToken, "csrf-first-session");
  context.controllerInitial.session = {...session, csrfToken:"csrf-rotated-session"};
  context.controllerInitial.update(context.controllerInitial);
  assert.equal(dataContexts.at(-1).csrfToken, "csrf-rotated-session", "a host update must replace the token passed to the mounted history module");
  assertAlarmContext(false, "csrf-rotated-session", "session update while alarms are hidden");
  element("#ops-tab-alarms").trigger("click");
  assertAlarmContext(true, "csrf-rotated-session", "alarm route render after token rotation");
  alarmUpdates = alarmContexts.length;
  alarmTools.open = false;
  alarmTools.trigger("toggle");
  assert.equal(alarmContexts.length, alarmUpdates + 1);
  assertAlarmContext(false, "csrf-rotated-session", "alarm tools close after token rotation");
  alarmTools.open = true;
  alarmTools.trigger("toggle");
  assertAlarmContext(true, "csrf-rotated-session", "alarm tools open after token rotation");
  element("#ops-tab-history").trigger("click");
  // Exercise the real mutation client with the context emitted by the actual
  // host controller. A missing host field must fail before any SQL is involved.
  const {createRetentionTaskClient} = await import("../../web/features/data/retention-task-client.mjs");
  const target={kind:"history",projectId:"project-1",pointId:"point-1",nodeId:"",streamId:""};
  let mutation;
  const client=createRetentionTaskClient({...dataContexts.at(-1),projectId:"project-1"},async(url,options)=>{
    mutation={url,options,body:JSON.parse(options.body)};
    return {ok:true,status:200,json:async()=>({schemaVersion:1,operationId:"retention-host-command",
      result:{schemaVersion:1,recordType:"policy",recordId:"policy-1",target,rowVersion:"2",
        payload:{enabled:true,retentionDays:1,rowsPerSecond:100}}})};
  });
  await client.configure(target,"1",true,1,100,"retention-host-command");
  assert.equal(mutation.url,"/api/v1/history/retention/tasks");
  assert.equal(mutation.options.credentials,"same-origin");
  assert.equal(mutation.options.headers["X-CSRF-Token"],"csrf-rotated-session");
  assert.equal(mutation.body.operationId,"retention-host-command");
  assert.deepEqual(mutation.body.target,target);
  element("#ops-tab-realtime").trigger("click");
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
  element("#ops-history-window").value = "1";
  element("#ops-history-load").trigger("click");
  await tick();
  assert.equal(historyFetchCount, 1);
  assert.match(historyUrl, /projectId=project-1&pointId=point-1/);
  assert.match(element("#ops-history-message").textContent, /还有记录可继续读取/);
  assert.equal(element("#ops-history-next").hidden, false);
  assert.equal(element("#ops-history-chart").hidden, true);
  element("#ops-history-next").trigger("click");
  await tick();
  assert.equal(historyFetchCount, 2);
  assert.match(historyUrl, /afterSequence=1/);
  assert.match(element("#ops-history-message").textContent, /已到时间窗末尾/);
  assert.equal(element("#ops-history-next").hidden, true);
  assert.equal(element("#ops-history-chart").hidden, false);
  const plot = vm.runInContext("historyPlotModel", context)([
    {point: {value: {kind: "float64", value: -1.7e308},
      quality: {validity: "good", freshness: "fresh"},
      receivedTime: {seconds: "9007199254740993", nanos: 0}}},
    {point: {value: {kind: "float64", value: 1.7e308},
      quality: {validity: "bad", freshness: "fresh"},
      receivedTime: {seconds: "9007199254740994", nanos: 0}}},
    {point: {value: {kind: "uint64", value: "18446744073709551615"},
      receivedTime: {seconds: "9007199254740994", nanos: 0}}}
  ]);
  assert.equal(plot.points.length, 2);
  assert.equal(plot.points[0].x, 42);
  assert.equal(plot.points[1].x, 598);
  assert.equal(plot.points[1].tone, "bad");
  assert.ok(plot.points.every(item => Number.isFinite(item.y)));
  historyStatus = 403;
  element("#ops-history-load").trigger("click");
  await tick();
  assert.equal(historyFetchCount, 3);
  assert.match(element("#ops-history-message").textContent, /没有此点的历史读取权限/);

  historyStatus = 200;
  element("#ops-history-source").value = "events";
  element("#ops-history-source").trigger("change");
  assert.equal(element("#ops-history-next").hidden, true);
  element("#ops-history-load").trigger("click"); await tick();
  assert.match(historyUrl, /^\/api\/v1\/history\/events\?/);
  assert.match(element("#ops-history-message").textContent, /还有记录可继续读取/);
  element("#ops-history-next").trigger("click"); await tick();
  assert.match(historyUrl, /afterSequence=1/);
  assert.ok(!historyUrl.includes("afterInstanceId"));
  assert.ok(!historyUrl.includes("afterSessionEpoch"));
  assert.match(element("#ops-history-message").textContent, /已到时间窗末尾/);
  const eventView = vm.runInContext("state.ops.historySamples[0]", context);
  assert.equal(eventView.event.effectiveConfigRevision, "old-revision");
  assert.equal(eventView.event.origin, "replay");
  element("#ops-history-source").value = "realtime";
  element("#ops-history-source").trigger("change");

  element("#ops-trend-sampling").value = "raw";
  element("#ops-trend-points").value = "point-1,point-2";
  element("#ops-trend-form").trigger("submit");
  await tick();
  assert.equal(trendFetchCount, 1);
  assert.match(trendUrl, /pointIds=point-1%2Cpoint-2/);
  assert.match(element("#ops-trend-message").textContent, /point-2 尚有记录/);
  assert.equal(element("#ops-trend-chart").hidden, false);
  const trendPlot = vm.runInContext("trendPlotModel", context)([
    {pointId: "point-1", samples: [{point: {value: {kind: "float64", value: -1.7e308},
      quality: {validity: "good", freshness: "fresh"},
      receivedTime: {seconds: "9007199254740993", nanos: 0}}},
      {point: {value: {kind: "float64", value: 1.7e308},
        quality: {validity: "bad", freshness: "fresh"},
        receivedTime: {seconds: "9007199254740994", nanos: 0}}}]},
    {pointId: "point-2", samples: [{point: {value: {kind: "float64", value: 0.5},
      quality: {validity: "good", freshness: "fresh"},
      receivedTime: {seconds: "9007199254740993", nanos: 0}}},
      {point: {value: {kind: "uint64", value: "18446744073709551615"},
        receivedTime: {seconds: "9007199254740994", nanos: 0}}}]}
  ], {from: {seconds: "9007199254740993", nanos: 0},
    through: {seconds: "9007199254740995", nanos: 0}});
  assert.equal(trendPlot.plotted, 3);
  assert.equal(trendPlot.lanes[0].points[0].x, trendPlot.lanes[1].points[0].x);
  assert.ok(trendPlot.lanes[0].points[0].y < trendPlot.lanes[1].points[0].y);
  assert.equal(trendPlot.lanes[0].points[1].tone, "bad");
  assert.ok(trendPlot.lanes.flatMap(lane => lane.points).every(point =>
    Number.isFinite(point.x) && Number.isFinite(point.y)));
  element("#ops-trend-points").value = "point-1,point-1";
  element("#ops-trend-form").trigger("submit");
  await tick();
  assert.equal(trendFetchCount, 1);
  assert.match(element("#ops-trend-message").textContent, /不同的有效逻辑点/);
  assert.equal(element("#ops-trend-chart").hidden, true);
  trendStatus = 403;
  element("#ops-trend-points").value = "point-1,point-2";
  element("#ops-trend-form").trigger("submit");
  await tick();
  assert.equal(trendFetchCount, 2);
  assert.match(element("#ops-trend-message").textContent, /所有逻辑点的历史读取权限/);
  assert.equal(element("#ops-trend-chart").hidden, true);
  trendStatus = 200;
  element("#ops-trend-sampling").value = "preserveBreaks";
  element("#ops-trend-form").trigger("submit");
  await tick();
  assert.equal(trendFetchCount, 3);
  assert.match(trendUrl, /sampling=preserveBreaks/);
  assert.match(element("#ops-trend-message").textContent, /从 40 条原始样本选取 2 条/);
  assert.equal(element("#ops-trend-chart").hidden, false);
  trendStatus = 409;
  element("#ops-trend-form").trigger("submit");
  await tick();
  assert.equal(trendFetchCount, 4);
  assert.match(element("#ops-trend-message").textContent, /缩小时间窗或点集/);
  assert.equal(element("#ops-trend-chart").hidden, true);

  const originalValue = pointState.point.value;
  pointState.point.value = {kind: "float64", value: 3.75};
  for (const source of ["realtime", "events"]) {
    element("#ops-history-source").value = source;
    element("#ops-history-source").trigger("change");
    for (const failure of [403, 503, "network", "malformed"]) {
      historyStatus = 200;
      historyResponseHook = null;
      element("#ops-history-load").trigger("click");
      await tick();
      assert.equal(vm.runInContext("state.ops.historySamples.length", context), 1);
      assert.equal(element("#ops-history-rows").children.length, 1);
      assert.equal(element("#ops-history-next").hidden, false);
      assert.equal(element("#ops-history-chart").hidden, false);
      historyStatus = typeof failure === "number" ? failure : 200;
      if (failure === "network") historyResponseHook = () => {throw new Error("connection closed");};
      if (failure === "malformed") historyResponseHook = () => ({ok: true, status: 200, json: async () => {throw new Error("invalid JSON");}});
      const before = historyFetchCount;
      element("#ops-history-next").trigger("click");
      assert.equal(vm.runInContext("state.ops.historySamples.length", context), 0, `${source} ${failure}: clear the previous page while reading`);
      assert.equal(vm.runInContext("state.ops.historyNextAfter", context), null);
      assert.equal(element("#ops-history-rows").children.length, 0);
      assert.equal(element("#ops-history-next").hidden, true);
      assert.equal(element("#ops-history-chart").hidden, true);
      await tick();
      assert.equal(historyFetchCount, before + 1);
      assert.match(historyUrl, /afterSequence=1/);
      assert.equal(historyUrl.includes("/events?"), source === "events");
      assert.equal(vm.runInContext("state.ops.historySamples.length", context), 0, `${source} ${failure}: a failed page must not restore previous samples`);
      assert.equal(vm.runInContext("state.ops.historyNextAfter", context), null);
      assert.equal(element("#ops-history-rows").children.length, 0);
      assert.equal(element("#ops-history-next").hidden, true);
      assert.equal(element("#ops-history-chart").hidden, true);
      assert.equal(element("#ops-history-load").disabled, false);
      assert.match(element("#ops-history-message").textContent, failure === 403 ? /没有此点的历史读取权限/ : /历史查询/);
    }
  }
  pointState.point.value = originalValue;
  historyStatus = 200;
  historyResponseHook = null;
  element("#ops-history-source").value = "realtime";
  element("#ops-history-source").trigger("change");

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

  let releaseHistory;
  historyResponseHook = reply => new Promise(resolve => {releaseHistory = () => resolve(reply);});
  element("#ops-history-load").trigger("click");
  assert.equal(typeof releaseHistory, "function");
  assert.equal(vm.runInContext("state.ops.historyLoading", context), true);
  vm.runInContext('navigate("/workspaces")', context);
  releaseHistory();
  await tick();
  historyResponseHook = null;
  assert.equal(vm.runInContext("state.ops.historySamples.length", context), 0);
  assert.equal(vm.runInContext("state.ops.historyNextAfter", context), null);
  assert.equal(vm.runInContext("state.ops.historyLoading", context), false);
  assert.equal(element("#ops-history-rows").children.length, 0);
  assert.equal(element("#ops-history-chart").hidden, true);
  assert.equal(element("#ops-history-next").hidden, true);
  assert.equal(sockets[1].closed, true);
  assert.equal(element("#ops-reading").hidden, true);
  assert.equal(element("#ops-history").hidden, true);
  assert.equal(element("#ops-trend").hidden, true);

  vm.runInContext('navigate("/ops")', context);
  latestStatus = 403;
  element("#ops-point-form").trigger("submit");
  await tick();
  assert.equal(sockets.length, 2);
  assert.match(element("#ops-message").textContent, /没有此点的读取权限/);
  latestStatus = 200;
  element("#ops-point-form").trigger("submit"); await tick();
  assert.equal(sockets.length, 3);
  const previousRequests = fetchCount;
  context.controllerInitial.visible = false;
  context.controllerInitial.update(context.controllerInitial);
  assert.equal(sockets[2].closed, true, "hidden shared-shell pages dispose the current point subscription");
  assert.equal(vm.runInContext("state.ops.active", context), false);
  assert.equal(timers.size, 0, "hiding a workspace cancels retry and publication timers");
  context.controllerInitial.visible = true;
  context.controllerInitial.context = {...context.controllerInitial.context, modules: []};
  context.controllerInitial.update(context.controllerInitial);
  assert.equal(element("#workspace-panel").hidden, true, "unknown or absent capability assembly stays closed");
  assert.equal(element("#scada-capability-unavailable").hidden, false);
  assert.equal(fetchCount, previousRequests, "capability removal does not perform another point read");
  vm.runInContext("deactivate(); dispose()", context);
  context.controllerInitial.update(context.controllerInitial);
  assert.equal(fetchCount, previousRequests, "a disposed controller cannot resume requests");
  console.log("ops monitor: OK");
})().catch(error => { console.error(error); process.exitCode = 1; });
