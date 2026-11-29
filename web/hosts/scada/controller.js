import {businessModules} from '../../app/business-context.mjs';
import {supportsReports} from '../../features/reports/client.mjs';
import {runtimeEntry} from '../../features/project/runtime-entry.mjs';
import {centralRuntimeCapabilities, centralRuntimeDefault} from '../../features/project/central-runtime-navigation.mjs';
import {responseJson, publicError, pointIdPattern} from '../../shared/http/scada-http.mjs';
import {createRequestScope} from '../../shared/lifecycle/request-scope.mjs';
import {mountEngineeringWorkspace} from '../../workspaces/engineering/controller.js';
/** Native SCADA business controller hosted by the shared React AppShell.
 * Authentication, account forms, workspace selection and browser history are not owned here.
 */
export function mountScadaController({container, views, ...initial}) {
  // Move the existing navigation, not copies of its controls: the same event
  // handlers, pending-edit gates and capability state remain authoritative.
  const opsTabs = container.querySelector('.ops-tabs');
  const opsPanel = container.querySelector('#ops-panel');
  const centralRuntimeSlot = container.closest?.('.pc-workspace-layout')?.querySelector('#central-runtime-navigation');
  const realtimeNavigationGroup = centralRuntimeSlot?.querySelector('#realtime-navigation-group');
  const realtimeTabSlot = realtimeNavigationGroup?.querySelector('#realtime-navigation-tab-slot');
  let realtimeTabs;
  const unifiedNavigation = ['forward','auxiliary','central'].includes(initial.context?.business);
  const originalOpsTabOrder = opsTabs ? [...opsTabs.children] : [];
  const centralLabels = {realtime:'实时数据', screen:initial.context?.business==='central'?'接线图':'监控画面', history:'历史数据'};
  if (initial.context?.business === 'auxiliary') centralLabels.control = '控制记录与审批';
  const originalOpsTabLabels = new Map();
  if (unifiedNavigation && opsTabs && centralRuntimeSlot) {
    for (const view of Object.keys(centralRuntimeCapabilities)) {
      const tab = opsTabs.querySelector(`#ops-tab-${view}`);
      if (!tab) continue;
      if (centralLabels[view]) {
        originalOpsTabLabels.set(tab, tab.firstChild.nodeValue);
        tab.firstChild.nodeValue = centralLabels[view];
      }
      opsTabs.append(tab);
    }
    centralRuntimeSlot.append(opsTabs);
    opsTabs.setAttribute('aria-orientation', 'vertical');
    opsTabs.setAttribute('aria-label', '运行中心视图');
    if (realtimeTabSlot) {
      realtimeTabs = document.createElement('nav');
      realtimeTabs.className = 'ops-tabs';
      realtimeTabs.setAttribute('role', 'tablist');
      realtimeTabs.setAttribute('aria-orientation', 'vertical');
      realtimeTabs.setAttribute('aria-label', '实时数据视图');
      const realtimeTab = opsTabs.querySelector('#ops-tab-realtime');
      if (realtimeTab) realtimeTabs.append(realtimeTab);
      realtimeTabSlot.append(realtimeTabs);
    }
  }
  const centralExtraSlot = container.closest?.('.pc-workspace-layout')?.querySelector('#central-extra-navigation');
  let centralMoreRuntime;
  if (unifiedNavigation) {
    if (opsTabs && centralRuntimeSlot) {
      centralMoreRuntime = document.createElement('details');
      centralMoreRuntime.className = 'central-more-runtime';
      const summary = document.createElement('summary');
      summary.textContent = '更多运行功能';
      centralMoreRuntime.append(summary);
      const extraTabs = document.createElement('div');
      extraTabs.setAttribute('role', 'tablist');
      extraTabs.setAttribute('aria-label', '更多运行功能');
      for (const view of ['control','equipment']) {
        const tab = opsTabs.querySelector(`#ops-tab-${view}`);
        if (tab) extraTabs.append(tab);
      }
      centralMoreRuntime.append(extraTabs);
      (centralExtraSlot || opsTabs).append(centralMoreRuntime);
    }
  }
  const dom = {querySelector: selector => container.querySelector(selector) || opsTabs?.matches(selector) && opsTabs
    || opsTabs?.querySelector(selector) || realtimeTabs?.querySelector(selector) || centralMoreRuntime?.querySelector(selector)};
  function restoreOpsNavigation() {
    if (centralRuntimeSlot && opsTabs?.parentNode === centralRuntimeSlot && opsPanel) {
      opsPanel.insertBefore(opsTabs, opsPanel.querySelector('#ops-reports-pane'));
      opsTabs.removeAttribute('aria-orientation');
      opsTabs.setAttribute('aria-label', '运行监控视图');
      for (const [tab, label] of originalOpsTabLabels) tab.firstChild.nodeValue = label;
      for (const tab of originalOpsTabOrder) opsTabs.append(tab);
      realtimeTabs?.remove();
      centralMoreRuntime?.remove();
    }
  }
  let disposed = false;
  let cleaned = false;
  let currentPath = "/" + (initial.workspace || "ops");
  let callbacks = initial;
  let sessionIdentity;
  let sessionBusiness;
  let activeModules = new Set();
  const viewModules = {updateIdentityAudit:'identity',
    updateReports:'monitoring', updateEquipmentRuntime:'equipment', updateDataBrowser:'monitoring',
    updateAlarmRuntime:'alarms', updateScreenRuntime:'screens', updateControlRuntime:'control',
    updateWorkspaceAlarmReminder:'alarms'};
  const ui = new Proxy(views, {get(target, name) {
    const module = name==='updateScreenRuntime'&&callbacks.context?.business==='auxiliary'?'equipment':viewModules[name];
    if (module && !activeModules.has(module)) return () => {};
    return target[name];
  }});
  const requests = createRequestScope(() => {
    if (!disposed) callbacks.context?.onAuthorizationChanged?.();
  });
  const {fetch} = requests;
const API = Object.freeze({
  realtimeLatest: "/api/v1/realtime/points/latest",
  historyPoints: "/api/v1/history/points",
  historyEvents: "/api/v1/history/events",
  historyTrends: "/api/v1/history/trends",
  realtimeSubscribe: "/api/v1/realtime/points/subscribe",
});
const state = { session: null, csrfToken: "", epoch: 0,
  opsView: (initial.context?.business === 'central' ? centralRuntimeDefault(new Set(initial.context?.modules || [])) : runtimeEntry(initial.context?.business, new Set(Array.isArray(initial.context?.modules) ? initial.context.modules : []))?.view) || "screen", opsProjectId: "", opsAutoSelectScreen: false, opsOpenPoint: null, opsOpenNonce: 0, opsReturnReference: null,
  ops: { active: false, generation: 0, key: null, socket: null, retryTimer: null,
    retries: 0, last: null, confirmed: false,
    historyLoading: false, historySamples: [], historyMessage: "",
    historyRange: null, historyNextAfter: null, historyPage: 0,
    trendLoading: false, trendRows: [], trendSeries: [], trendRange: null,
    trendMessage: "" } };

const engineering = mountEngineeringWorkspace({
  container, views, unifiedNavigation, navigate, expireSession,
  host: {
    get context() { return callbacks.context; },
    get path() { return currentPath; },
    get modules() { return activeModules; },
    get session() { return state.session; },
    get csrfToken() { return state.csrfToken; },
    get epoch() { return state.epoch; },
    hasWorkspace: path => workspaces().some(workspace => workspace.entryPath === path),
    onAuxiliaryState: frame => callbacks.onAuxiliaryState?.(frame),
  },
  runtime: {
    get view() { return state.opsView; },
    get projectId() { return state.opsProjectId; },
    canOpenProject: () => Boolean(availableRuntimeEntry()),
    openProject: openProjectRuntime,
    returnToDevice: returnToAuxiliaryDevice,
    reference: value => ({...value, nonce:++state.opsOpenNonce}),
    onConfigurationReference: value => { state.opsRuntimeReference = value; },
    onReturnReference: value => { state.opsReturnReference = value; },
  },
});

function canNavigate(path, retry) {
  return disposed || engineering.canNavigate(path, retry);
}
function expireSession() {
  if (disposed) return;
  stopOpsMonitor(); ++state.epoch; state.session = null;
  engineering.suspend();
  ui.reset(); callbacks.onSessionExpired?.();
}
function workspaces() {
  return Array.isArray(callbacks.context?.workspaces) ? callbacks.context.workspaces : [];
}
function navigate(path, afterNavigate) {
  if (disposed || !canNavigate(path, () => navigate(path, afterNavigate))) return false;
  if (path === "/password") { callbacks.onPassword?.(); return true; }
  const leavingEngineering = currentPath === '/engineering' && path !== '/engineering';
  let committed = false;
  const complete = () => {
    if (committed) return;
    committed = true;
    if (leavingEngineering) engineering.leave();
    afterNavigate?.();
  };
  if (callbacks.onNavigate?.(path, complete) === false) return false;
  complete();
  return true;
}
function rememberRuntimeSelection() {
  const holder = callbacks.context?.runtimeSelection;
  if (!holder) return;
  holder.current = state.opsView === 'realtime' ? {
    actorUserId:state.session?.user?.userId, business:callbacks.context?.business,
    projectId:state.opsProjectId, publicationTarget:state.opsPublicationTarget || null,
  } : null;
}
function availableRuntimeEntry() {
  return workspaces().some(workspace=>workspace.entryPath==='/ops')
    ? runtimeEntry(callbacks.context?.business, activeModules) : null;
}
function openProjectRuntime(projectId, {realtime = false, overview = false, publicationTarget = null} = {}) {
  const entry=availableRuntimeEntry();
  if(!entry||!projectId)return;
  const view=realtime&&activeModules.has('monitoring')?'realtime':entry.view;
  state.opsProjectId=projectId;
  state.opsOpenPoint=null;state.opsReturnReference=null;state.opsRuntimeReference=null;state.opsPublicationTarget=publicationTarget;
  state.opsAutoSelectScreen=view==='screen';state.opsView=view;
  if(overview)state.opsRealtimeOverviewRequest=(state.opsRealtimeOverviewRequest||0)+1;
  if(realtime){state.opsRuntimeRefreshVersion=(state.opsRuntimeRefreshVersion||0)+1;state.opsRealtimeOverviewRequest=0;}
  void navigate('/ops', rememberRuntimeSelection);
}
function updateWorkspaceTheme() {
  const specialized = callbacks.context?.business === 'central' && currentPath === '/ops' && state.opsView === 'screen';
  container.toggleAttribute('data-central-specialized', specialized);
}

function stopOpsMonitor() {
  const ops = state.ops;
  ops.generation++;
  ops.active = false;
  ops.key = null;
  ops.last = null;
  ops.confirmed = false;
  ops.retries = 0;
  ops.historyLoading = false;
  ops.historySamples = [];
  ops.historyMessage = "";
  ops.historyRange = null;
  ops.historyNextAfter = null;
  ops.historyPage = 0;
  ops.trendLoading = false;
  ops.trendRows = [];
  ops.trendSeries = [];
  ops.trendRange = null;
  ops.trendMessage = "";
  if (ops.retryTimer !== null) window.clearTimeout(ops.retryTimer);
  ops.retryTimer = null;
  if (ops.socket) ops.socket.close();
  ops.socket = null;
  renderOpsReading();
  renderOpsHistory();
  renderOpsTrend();
  opsMessage("输入三个 ID 后开始监视。");
}

function opsIsActive(generation) {
  return state.ops.active && state.ops.generation === generation
    && currentPath === "/ops" && Boolean(state.session);
}

function pointValueLabel(value) {
  if (!value || typeof value.kind !== "string") return "—";
  switch (value.kind) {
    case "singlePoint": return value.value === true ? "true" : value.value === false ? "false" : "—";
    case "doublePoint": return ["on", "off", "intermediate", "indeterminate"].includes(value.value)
      ? value.value : "—";
    case "int64": case "uint64": case "text": case "enumeration":
      return String(value.kind === "enumeration" ? value.code : value.value ?? "—");
    case "float64": return typeof value.value === "number" ? String(value.value) : "—";
    case "decimal": return `${value.coefficient} × 10^${-value.scale}`;
    default: return "—";
  }
}

function pointTimeLabel(time) {
  if (!time || typeof time.seconds !== "string" || !Number.isInteger(time.nanos))
    return "未提供";
  const value = `${time.seconds}.${String(time.nanos).padStart(9, "0")} Unix 秒`;
  return time.precision ? `${value} · ${time.precision} · ${time.trust}` : value;
}

function historyQualityTone(quality) {
  return quality.validity === "good" && quality.freshness === "fresh"
      && !quality.test && !quality.substituted ? "good"
    : quality.validity === "bad" || quality.freshness === "stale" ? "bad" : "suspect";
}

function historyPlotModel(samples) {
  const candidates = [];
  for (const sample of samples) {
    const point = sample?.point;
    if (point?.value?.kind !== "float64" || !Number.isFinite(point.value.value)
        || typeof point.receivedTime?.seconds !== "string"
        || !/^-?(0|[1-9][0-9]*)$/.test(point.receivedTime.seconds)
        || !Number.isInteger(point.receivedTime.nanos)
        || point.receivedTime.nanos < 0 || point.receivedTime.nanos >= 1e9)
      continue;
    const time = BigInt(point.receivedTime.seconds) * 1000000000n
      + BigInt(point.receivedTime.nanos);
    const quality = point.quality || {};
    const tone = historyQualityTone(quality);
    candidates.push({time, value: point.value.value, tone,
      label: `${pointTimeLabel(point.receivedTime)} · ${point.value.value} · ${quality.validity || "unknown"}/${quality.freshness || "unknown"}`});
  }
  if (!candidates.length) return null;
  const minTime = candidates.reduce((value, item) => item.time < value ? item.time : value,
    candidates[0].time);
  const maxTime = candidates.reduce((value, item) => item.time > value ? item.time : value,
    candidates[0].time);
  const span = maxTime - minTime;
  // 当前 UI 只查询 1/24 小时；超出此边界的损坏响应不转换为不精确的 JS 数字。
  if (span > 86401000000000n) return null;
  const minValue = Math.min(...candidates.map(item => item.value));
  const maxValue = Math.max(...candidates.map(item => item.value));
  const scale = Math.max(Math.abs(minValue), Math.abs(maxValue), 1);
  const low = minValue / scale;
  const high = maxValue / scale;
  const rawSpan = maxValue - minValue;
  const valueSpan = high - low;
  return {minValue, maxValue, points: candidates.map(item => ({
    x: span === 0n ? 320 : 42 + Number(item.time - minTime) / Number(span) * 556,
    y: rawSpan === 0 ? 110 : 18 + (Number.isFinite(rawSpan)
      ? (maxValue - item.value) / rawSpan
      : (high - item.value / scale) / valueSpan) * 184,
    tone: item.tone, label: item.label
  }))};
}

function renderOpsHistoryChart(samples) {
  if (disposed) return;
  const container = dom.querySelector("#ops-history-chart");
  container.replaceChildren();
  const model = historyPlotModel(samples);
  container.hidden = !model;
  dom.querySelector("#ops-history-legend").hidden = !model;
  if (!model) return;
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.setAttribute("viewBox", "0 0 640 230");
  svg.setAttribute("role", "img");
  svg.setAttribute("aria-label", `浮点原始历史样本，共 ${model.points.length} 条；绿色为好质量，黄色为可疑，红色为坏质量或陈旧`);
  const axis = document.createElementNS(ns, "path");
  axis.setAttribute("d", "M 42 18 V 202 H 598");
  axis.setAttribute("fill", "none");
  axis.setAttribute("stroke", "#5d7778");
  svg.append(axis);
  for (const marker of model.points) {
    const circle = document.createElementNS(ns, "circle");
    circle.setAttribute("cx", String(marker.x));
    circle.setAttribute("cy", String(marker.y));
    circle.setAttribute("r", "4");
    circle.setAttribute("fill", marker.tone === "good" ? "#57e3b5"
      : marker.tone === "suspect" ? "#f0bd60" : "#ff8585");
    const title = document.createElementNS(ns, "title");
    title.textContent = marker.label;
    circle.append(title);
    svg.append(circle);
  }
  container.append(svg);
}

function trendPlotModel(series, range) {
  if (!range || !Array.isArray(series) || !series.length) return null;
  const from = BigInt(range.from.seconds) * 1000000000n + BigInt(range.from.nanos);
  const through = BigInt(range.through.seconds) * 1000000000n + BigInt(range.through.nanos);
  const span = through - from;
  if (span <= 0n || span > 86401000000000n) return null;
  let plotted = 0;
  const lanes = series.map((item, index) => {
    const candidates = [];
    for (const sample of item.samples) {
      const point = sample?.point;
      if (point?.value?.kind !== "float64" || !Number.isFinite(point.value.value)
          || typeof point.receivedTime?.seconds !== "string"
          || !/^-?(0|[1-9][0-9]*)$/.test(point.receivedTime.seconds)
          || !Number.isInteger(point.receivedTime.nanos)
          || point.receivedTime.nanos < 0 || point.receivedTime.nanos >= 1e9)
        continue;
      const time = BigInt(point.receivedTime.seconds) * 1000000000n
        + BigInt(point.receivedTime.nanos);
      if (time < from || time >= through) continue;
      candidates.push({time, value: point.value.value,
        tone: historyQualityTone(point.quality || {}),
        label: `${item.pointId} · ${pointTimeLabel(point.receivedTime)} · ${point.value.value} · ${point.quality?.validity || "unknown"}/${point.quality?.freshness || "unknown"}`});
    }
    plotted += candidates.length;
    const top = 18 + index * 112;
    if (!candidates.length) return {pointId: item.pointId, top, points: []};
    const minimum = Math.min(...candidates.map(candidate => candidate.value));
    const maximum = Math.max(...candidates.map(candidate => candidate.value));
    const rawSpan = maximum - minimum;
    const scale = Math.max(Math.abs(minimum), Math.abs(maximum), 1);
    const normalizedSpan = maximum / scale - minimum / scale;
    return {pointId: item.pointId, top, minimum, maximum,
      points: candidates.map(candidate => ({
        x: 42 + Number(candidate.time - from) / Number(span) * 556,
        y: rawSpan === 0 ? top + 57 : top + 26 + (Number.isFinite(rawSpan)
          ? (maximum - candidate.value) / rawSpan
          : (maximum / scale - candidate.value / scale) / normalizedSpan) * 62,
        tone: candidate.tone, label: candidate.label
      }))};
  });
  return plotted ? {height: 18 + lanes.length * 112, lanes, plotted} : null;
}

function renderOpsTrendChart(series, range) {
  if (disposed) return;
  const container = dom.querySelector("#ops-trend-chart");
  container.replaceChildren();
  const model = trendPlotModel(series, range);
  container.hidden = !model;
  dom.querySelector("#ops-trend-legend").hidden = !model;
  if (!model) return;
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.setAttribute("viewBox", `0 0 640 ${model.height}`);
  svg.setAttribute("role", "img");
  svg.setAttribute("aria-label", `${model.lanes.length} 个逻辑点，共 ${model.plotted} 条浮点原始样本；共用接收时间横轴，各点独立数值轴；颜色区分质量`);
  for (const lane of model.lanes) {
    const label = document.createElementNS(ns, "text");
    label.setAttribute("x", "42");
    label.setAttribute("y", String(lane.top + 12));
    label.setAttribute("fill", "#d8ebdf");
    label.setAttribute("font-size", "12");
    label.textContent = lane.points.length
      ? `${lane.pointId} · ${lane.minimum.toPrecision(4)} ～ ${lane.maximum.toPrecision(4)}`
      : `${lane.pointId} · 无浮点样本`;
    svg.append(label);
    const axis = document.createElementNS(ns, "path");
    axis.setAttribute("d", `M 42 ${lane.top + 24} V ${lane.top + 88} H 598`);
    axis.setAttribute("fill", "none");
    axis.setAttribute("stroke", "#5d7778");
    svg.append(axis);
    for (const marker of lane.points) {
      const circle = document.createElementNS(ns, "circle");
      circle.setAttribute("cx", String(marker.x));
      circle.setAttribute("cy", String(marker.y));
      circle.setAttribute("r", "4");
      circle.setAttribute("fill", marker.tone === "good" ? "#57e3b5"
        : marker.tone === "suspect" ? "#f0bd60" : "#ff8585");
      const title = document.createElementNS(ns, "title");
      title.textContent = marker.label;
      circle.append(title);
      svg.append(circle);
    }
  }
  for (const [x, anchor, time] of [[42, "start", range.from], [598, "end", range.through]]) {
    const tick = document.createElementNS(ns, "text");
    tick.setAttribute("x", String(x));
    tick.setAttribute("y", String(model.height - 5));
    tick.setAttribute("text-anchor", anchor);
    tick.setAttribute("fill", "#9fb9b6");
    tick.setAttribute("font-size", "10");
    tick.textContent = `${time.seconds} Unix 秒`;
    svg.append(tick);
  }
  container.append(svg);
}

function renderOpsHistory() {
  if (disposed) return;
  const ops = state.ops;
  dom.querySelector("#ops-history").hidden = !ops.active;
  dom.querySelector("#ops-history-load").disabled = !ops.active || ops.historyLoading;
  dom.querySelector("#ops-history-source").disabled = ops.historyLoading;
  const next = dom.querySelector("#ops-history-next");
  next.hidden = !ops.active || !ops.historyNextAfter;
  next.disabled = ops.historyLoading;
  dom.querySelector("#ops-history-message").textContent = ops.historyMessage;
  const body = dom.querySelector("#ops-history-rows");
  body.replaceChildren();
  for (const sample of ops.historySamples) {
    const row = document.createElement("tr");
    const quality = sample.point.quality;
    const cells = [pointTimeLabel(sample.point.receivedTime),
      pointValueLabel(sample.point.value),
      `${quality.validity} · ${quality.freshness}${quality.test ? " · 测试" : ""}${quality.substituted ? " · 替代" : ""}`,
      pointTimeLabel(sample.point.sourceTime),
      `${sample.nodeId} / ${sample.streamId} / ${sample.sequence}`
        + (sample.event ? ` · ${sample.event.eventId} · ${sample.event.origin} · ${sample.event.effectiveConfigRevision}` : "")];
    for (const value of cells) {
      const cell = document.createElement("td");
      cell.textContent = value;
      row.append(cell);
    }
    body.append(row);
  }
  renderOpsHistoryChart(ops.historySamples);
}

function renderOpsTrend() {
  if (disposed) return;
  const ops = state.ops;
  dom.querySelector("#ops-trend").hidden = !ops.active;
  dom.querySelector("#ops-trend-load").disabled = !ops.active || ops.trendLoading;
  dom.querySelector("#ops-trend-sampling").disabled = !ops.active || ops.trendLoading;
  dom.querySelector("#ops-trend-message").textContent = ops.trendMessage;
  const body = dom.querySelector("#ops-trend-rows");
  body.replaceChildren();
  for (const item of ops.trendRows) {
    const row = document.createElement("tr");
    const quality = item.sample.point.quality;
    for (const value of [item.pointId,
      pointTimeLabel(item.sample.point.receivedTime),
      pointValueLabel(item.sample.point.value),
      `${quality.validity} · ${quality.freshness}`,
      item.sample.nodeId]) {
      const cell = document.createElement("td");
      cell.textContent = value;
      row.append(cell);
    }
    body.append(row);
  }
  renderOpsTrendChart(ops.trendSeries, ops.trendRange);
}

async function loadOpsTrend() {
  const ops = state.ops;
  const generation = ops.generation;
  if (!opsIsActive(generation) || ops.trendLoading) return;
  const pointIds = dom.querySelector("#ops-trend-points").value
    .split(",").map(value => value.trim());
  if (pointIds.length < 1 || pointIds.length > 4
      || pointIds.some(value => !pointIdPattern.test(value))
      || new Set(pointIds).size !== pointIds.length) {
    ops.trendRows = [];
    ops.trendSeries = [];
    ops.trendRange = null;
    ops.trendMessage = "请输入 1～4 个不同的有效逻辑点 ID。";
    renderOpsTrend();
    return;
  }
  const hours = Number(dom.querySelector("#ops-history-window").value);
  if (hours !== 1 && hours !== 24) return;
  const sampling = dom.querySelector("#ops-trend-sampling").value;
  if (sampling !== "raw" && sampling !== "preserveBreaks") return;
  const now = Math.floor(Date.now() / 1000);
  const params = new URLSearchParams({projectId: ops.key.projectId,
    pointIds: pointIds.join(","), fromSeconds: String(now - hours * 3600),
    fromNanos: "0", throughSeconds: String(now + 1), throughNanos: "0",
    maxSamples: "100"});
  if (sampling === "preserveBreaks") params.set("sampling", sampling);
  ops.trendLoading = true;
  ops.trendRows = [];
  ops.trendSeries = [];
  ops.trendRange = null;
  ops.trendMessage = "正在读取点集历史…";
  renderOpsTrend();
  try {
    const response = await fetch(`${API.historyTrends}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (!opsIsActive(generation)) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      ops.trendMessage = response.status === 403
        ? "当前会话没有点集中所有逻辑点的历史读取权限。"
        : response.status === 409 || response.status === 422
          ? "关键样本超出有界扫描范围或返回预算，请缩小时间窗或点集。"
          : publicError(payload, "点集历史查询暂不可用，请稍后重试");
      return;
    }
    if (payload.schemaVersion !== 1 || payload.projectId !== ops.key.projectId
        || (payload.sampling || "raw") !== sampling
        || payload.requestedMaxSamples !== 100
        || payload.limitPerPoint !== Math.floor(100 / pointIds.length)
        || payload.from?.seconds !== params.get("fromSeconds")
        || payload.from?.nanos !== 0
        || payload.through?.seconds !== params.get("throughSeconds")
        || payload.through?.nanos !== 0
        || !Array.isArray(payload.series) || payload.series.length !== pointIds.length)
      throw new Error("invalid trend response");
    const rows = [];
    const truncated = [];
    let scanned = 0;
    for (let i = 0; i < pointIds.length; i++) {
      const series = payload.series[i];
      if (series?.pointId !== pointIds[i] || typeof series.truncated !== "boolean"
          || !Array.isArray(series.samples)
          || series.samples.length > payload.limitPerPoint
          || (sampling === "preserveBreaks" && (series.truncated
            || !Number.isInteger(series.scannedCount) || series.scannedCount < series.samples.length
            || series.scannedCount > 999))
          || series.samples.some(sample => sample?.point?.pointId !== pointIds[i]
            || !sample.point.value || !sample.point.quality
            || typeof sample.nodeId !== "string"))
        throw new Error("invalid trend series");
      if (series.truncated) truncated.push(series.pointId);
      if (sampling === "preserveBreaks") scanned += series.scannedCount;
      for (const sample of series.samples) rows.push({pointId: series.pointId, sample});
    }
    ops.trendRows = rows;
    ops.trendSeries = payload.series;
    ops.trendRange = {from: payload.from, through: payload.through};
    ops.trendMessage = sampling === "preserveBreaks"
      ? `从 ${scanned} 条原始样本选取 ${rows.length} 条，保留极值和变化边界。`
      : truncated.length
        ? `已读取 ${rows.length} 条；${truncated.join("、")} 尚有记录，请在单点历史继续查看。`
        : `已读取 ${rows.length} 条原始样本。`;
  } catch (_) {
    if (opsIsActive(generation)) ops.trendMessage = "点集历史查询失败，请稍后重试。";
  } finally {
    if (opsIsActive(generation)) {
      ops.trendLoading = false;
      renderOpsTrend();
    }
  }
}

async function loadOpsHistory(nextPage = false) {
  const ops = state.ops;
  const generation = ops.generation;
  if (!opsIsActive(generation) || ops.historyLoading) return;
  if (nextPage && (!ops.historyNextAfter || !ops.historyRange)) return;
  if (!nextPage) {
    ops.historyInputSource = dom.querySelector("#ops-history-source").value === "events"
      ? "events" : "realtime";
    const hours = Number(dom.querySelector("#ops-history-window").value);
    if (hours !== 1 && hours !== 24) return;
    const now = Math.floor(Date.now() / 1000);
    ops.historyRange = {fromSeconds: String(now - hours * 3600),
      fromNanos: "0", throughSeconds: String(now + 1), throughNanos: "0"};
    ops.historyNextAfter = null;
    ops.historyPage = 0;
    ops.historySamples = [];
  }
  const events = ops.historyInputSource === "events";
  const params = new URLSearchParams({projectId: ops.key.projectId,
    pointId: ops.key.pointId, ...ops.historyRange, limit: "100"});
  if (nextPage) {
    const cursor = ops.historyNextAfter;
    params.set("afterSeconds", cursor.seconds);
    params.set("afterNanos", String(cursor.nanos));
    params.set("afterNodeId", cursor.nodeId);
    if (!events) params.set("afterInstanceId", cursor.instanceId);
    params.set("afterStreamId", cursor.streamId);
    if (!events) params.set("afterSessionEpoch", cursor.sessionEpoch);
    params.set("afterSequence", cursor.sequence);
  }
  ops.historySamples = [];
  ops.historyNextAfter = null;
  ops.historyLoading = true;
  ops.historyMessage = "正在读取历史样本…";
  renderOpsHistory();
  try {
    const response = await fetch(`${events ? API.historyEvents : API.historyPoints}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (!opsIsActive(generation)) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      ops.historySamples = [];
      ops.historyNextAfter = null;
      ops.historyMessage = response.status === 403
        ? "当前会话没有此点的历史读取权限。"
        : publicError(payload, "历史查询暂不可用，请稍后重试");
      return;
    }
    if (events && Array.isArray(payload.samples)) {
      payload.samples = payload.samples.map(sample => ({...sample,
        point: sample.event, sequence: sample.event?.sequence}));
    }
    const nextAfter = payload.nextAfter ?? null;
    if (payload.schemaVersion !== 1 || payload.projectId !== ops.key.projectId
        || payload.pointId !== ops.key.pointId || !Array.isArray(payload.samples)
        || typeof payload.truncated !== "boolean" || payload.samples.length > 100
        || payload.from?.seconds !== params.get("fromSeconds")
        || payload.from?.nanos !== Number(params.get("fromNanos"))
        || payload.through?.seconds !== params.get("throughSeconds")
        || payload.through?.nanos !== Number(params.get("throughNanos"))
        || (payload.truncated && !payload.samples.length)
        || (!payload.truncated && nextAfter !== null)
        || (nextAfter && (typeof nextAfter.seconds !== "string"
          || !Number.isInteger(nextAfter.nanos)
          || typeof nextAfter.nodeId !== "string"
          || (!events && typeof nextAfter.instanceId !== "string")
          || typeof nextAfter.streamId !== "string"
          || (!events && typeof nextAfter.sessionEpoch !== "string")
          || typeof nextAfter.sequence !== "string"))
        || payload.samples.some(sample => !sample?.point
          || sample.point.pointId !== ops.key.pointId
          || !sample.point.value || !sample.point.quality
          || typeof sample.nodeId !== "string" || typeof sample.streamId !== "string"
          || typeof sample.sequence !== "string"
          || (events && (sample.event?.eventKind !== "pointTransition"
            || typeof sample.event.eventId !== "string"
            || typeof sample.event.effectiveConfigRevision !== "string"))))
      throw new Error("invalid history response");
    ops.historySamples = payload.samples;
    ops.historyNextAfter = nextAfter;
    ops.historyPage++;
    ops.historyMessage = payload.truncated
      ? nextAfter
        ? `第 ${ops.historyPage} 页，共 ${payload.samples.length} 条；还有记录可继续读取。`
        : `已显示 ${payload.samples.length} 条，时间窗内还有记录；请缩小范围。`
      : `第 ${ops.historyPage} 页，共 ${payload.samples.length} 条；已到时间窗末尾。`;
  } catch (_) {
    if (opsIsActive(generation)) {
      ops.historySamples = [];
      ops.historyNextAfter = null;
      ops.historyMessage = "历史查询失败，请稍后重试。";
    }
  } finally {
    if (opsIsActive(generation)) {
      ops.historyLoading = false;
      renderOpsHistory();
    }
  }
}

function renderOpsReading() {
  if (disposed) return;
  const ops = state.ops;
  const reading = dom.querySelector("#ops-reading");
  reading.hidden = !ops.last;
  if (!ops.last) return;
  const data = ops.last;
  const point = data.point;
  const current = ops.confirmed && data.availability === "current";
  const availability = dom.querySelector("#ops-availability");
  availability.textContent = current ? "当前" : data.availability === "stale" ? "陈旧" : "待同步";
  availability.classList.toggle("current", current);
  availability.classList.toggle("stale", !current);
  dom.querySelector("#ops-value").textContent = pointValueLabel(point.value);
  dom.querySelector("#ops-value-kind").textContent = point.value.kind;
  const quality = point.quality;
  const rawQuality = quality.raw && typeof quality.raw.protocol === "string"
    && typeof quality.raw.bits === "string" ? ` · ${quality.raw.protocol}:${quality.raw.bits}` : "";
  dom.querySelector("#ops-quality").textContent =
    `${quality.validity} · ${quality.freshness}${quality.test ? " · 测试" : ""}${quality.substituted ? " · 替代" : ""}${rawQuality}`;
  dom.querySelector("#ops-source-time").textContent = pointTimeLabel(point.sourceTime);
  dom.querySelector("#ops-received-time").textContent = pointTimeLabel(point.receivedTime);
  dom.querySelector("#ops-source-node").textContent = data.nodeId;
  dom.querySelector("#ops-revision").textContent = data.configRevision;
  dom.querySelector("#ops-sequence").textContent = `${data.streamId} / ${data.nextSequence}`;
}

function opsMessage(message) {
  if (disposed) return;
  dom.querySelector("#ops-message").textContent = message;
}

function validOpsState(data, key) {
  return data && data.schemaVersion === 1 && data.projectId === key.projectId
    && data.nodeId === key.nodeId && (data.availability === "current" || data.availability === "stale")
    && typeof data.configRevision === "string" && typeof data.streamId === "string"
    && typeof data.nextSequence === "string" && data.point
    && data.point.pointId === key.pointId && data.point.value
    && typeof data.point.value.kind === "string" && data.point.quality
    && typeof data.point.quality.validity === "string"
    && typeof data.point.quality.freshness === "string"
    && data.point.receivedTime && typeof data.point.receivedTime.seconds === "string"
    && Number.isInteger(data.point.receivedTime.nanos);
}

function scheduleOpsRetry(generation) {
  const ops = state.ops;
  if (!opsIsActive(generation) || ops.retryTimer !== null) return;
  ops.confirmed = false;
  renderOpsReading();
  const delay = Math.min(30000, 1000 * 2 ** Math.min(ops.retries++, 5));
  opsMessage(`连接中断，${Math.round(delay / 1000)} 秒后重新同步；旧值暂不可用。`);
  ops.retryTimer = window.setTimeout(() => {
    ops.retryTimer = null;
    void syncOpsPoint(generation);
  }, delay);
}

function subscribeOpsPoint(generation) {
  if (!opsIsActive(generation)) return;
  const ops = state.ops;
  const url = new URL(API.realtimeSubscribe, window.location.href);
  url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
  for (const [name, value] of Object.entries(ops.key)) url.searchParams.set(name, value);
  let socket;
  try { socket = new WebSocket(url.href); }
  catch (_) { scheduleOpsRetry(generation); return; }
  ops.socket = socket;
  socket.addEventListener("open", () => {
    if (!opsIsActive(generation) || ops.socket !== socket) return;
    ops.retries = 0;
    opsMessage("已连接，等待服务端确认实时状态…");
  });
  socket.addEventListener("message", event => {
    if (!opsIsActive(generation) || ops.socket !== socket) return;
    let message;
    try { message = JSON.parse(event.data); } catch (_) { socket.close(); return; }
    if (message.schemaVersion !== 1) { socket.close(); return; }
    if (message.messageType === "PointState") {
      const data = message.state;
      if (!validOpsState(data, ops.key)) { socket.close(); return; }
      ops.last = data;
      ops.confirmed = true;
      renderOpsReading();
      opsMessage(data.availability === "current" ? "正在接收实时状态。" : "来源当前不可用，显示陈旧值。");
    } else if (message.messageType === "PointUnavailable") {
      ops.last = null;
      ops.confirmed = false;
      renderOpsReading();
      opsMessage("暂无快照或点不存在，请核对 ID；订阅将继续等待数据。");
    } else if (message.messageType === "ResyncRequired") {
      ops.confirmed = false;
      renderOpsReading();
      socket.close();
    } else {
      socket.close();
    }
  });
  socket.addEventListener("close", () => {
    if (ops.socket === socket) ops.socket = null;
    scheduleOpsRetry(generation);
  });
  socket.addEventListener("error", () => {
    if (ops.socket === socket) socket.close();
  });
}

async function syncOpsPoint(generation) {
  if (!opsIsActive(generation)) return;
  const ops = state.ops;
  const params = new URLSearchParams(ops.key);
  try {
    const response = await fetch(`${API.realtimeLatest}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (!opsIsActive(generation)) return;
    if (response.status === 401) { expireSession(); return; }
    if (response.status === 403) {
      stopOpsMonitor();
      opsMessage("当前会话没有此点的读取权限。");
      return;
    }
    if (response.status === 404 && payload.code !== "POINT_NOT_FOUND") {
      stopOpsMonitor();
      opsMessage("实时查询服务尚未启用。");
      return;
    }
    if (response.ok && validOpsState(payload, ops.key)) {
      ops.last = payload;
      ops.confirmed = false;
      renderOpsReading();
    } else if (response.ok || response.status !== 404) {
      scheduleOpsRetry(generation);
      return;
    } else {
      ops.last = null;
      renderOpsReading();
    }
    opsMessage("正在建立实时订阅…");
    subscribeOpsPoint(generation);
  } catch (_) {
    scheduleOpsRetry(generation);
  }
}

function openOpsHistory(reference) {
  state.opsProjectId = reference.projectId;
  state.opsOpenPoint = {...reference, history: true, nonce: ++state.opsOpenNonce};
  state.opsView = "history";
  renderRoute();
}

function selectOpsProject(projectId) {
  if (state.opsProjectId === projectId) return;
  state.opsProjectId = projectId;
  state.opsOpenPoint = null;state.opsReturnReference=null;
  renderRoute();
}

function renderOpsViews() {
  if (disposed) return;
  const visible = currentPath === "/ops" && !!state.session;
  if (centralMoreRuntime && visible && ['control','equipment'].includes(state.opsView)) centralMoreRuntime.open = true;
  const screen = dom.querySelector("#ops-screen-pane");
  const equipment = dom.querySelector("#ops-equipment-pane");
  const data = dom.querySelector("#ops-data-pane");
  const alarms = dom.querySelector("#ops-alarm-tools");
  const advanced = dom.querySelector("#ops-point-tools");
  if (screen) screen.hidden = state.opsView !== "screen";
  if (equipment) equipment.hidden = state.opsView !== "equipment";
  const control=dom.querySelector("#ops-control-pane");if(control)control.hidden=state.opsView!=="control";
  if (data) {
    data.hidden = !["realtime", "history"].includes(state.opsView);
    data.setAttribute("aria-labelledby", `ops-tab-${state.opsView === "history" ? "history" : "realtime"}`);
  }
  if (alarms) alarms.hidden = state.opsView !== "alarms";
  if (advanced) advanced.hidden = true;
  if ((!visible || state.opsView !== "realtime") && state.ops.active) stopOpsMonitor();
  const reportPane=dom.querySelector('#ops-reports-pane');if(reportPane)reportPane.hidden=state.opsView!=='reports'||!supportsReports(callbacks.context?.business)||!activeModules.has('monitoring');
  dom.querySelector('#ops-tab-reports').hidden=!supportsReports(callbacks.context?.business)||!activeModules.has('monitoring');
  ui?.updateReports?.({business:callbacks.context?.business,epoch:state.epoch,visible:visible&&!reportPane?.hidden,projectId:state.opsProjectId,actorUserId:state.session?.user?.userId,csrfToken:state.csrfToken,onProjectChanged:selectOpsProject,onSessionExpired:expireSession});
  ui?.updateDataBrowser?.({onOpenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')?()=>navigate('/engineering'):undefined,business:callbacks.context?.business, localForward:!!callbacks.context?.localForward, epoch: state.epoch, visible: visible && !data?.hidden,
    refreshVersion:state.opsRuntimeRefreshVersion||0, publicationTarget:state.opsPublicationTarget,
    overviewRequest:state.opsRealtimeOverviewRequest||0,
    actorUserId:state.session?.user?.userId, csrfToken:state.csrfToken, canDiagnose:!callbacks.context?.localForward&&activeModules.has("pointDiagnostics"),
    patrolUdpSimulation: callbacks.context?.patrolUdpSimulation,
    mode: state.opsView === "history" ? "history" : "realtime", openPoint: state.opsOpenPoint,
    runtimeReference:state.opsRuntimeReference,onConfigureRuntime:workspaces().some(w=>w.entryPath==='/engineering')?engineering.openRuntimeEngineering:undefined,
    projectId: callbacks.context?.localForward?'local-project':state.opsProjectId,onReturn:reference=>returnToAuxiliaryDevice(reference), onProjectChanged: selectOpsProject, onSessionExpired: expireSession});
}


function returnToAuxiliaryDevice(reference=state.opsReturnReference){
  if(!reference?.projectId)return;
  state.opsProjectId=reference.projectId;state.opsReturnReference={...reference,nonce:++state.opsOpenNonce};state.opsView='screen';void navigate('/ops');
}
function renderRoute() {
  if (disposed) return;
  // Auxiliary history opens in the realtime point browser, preserving the exact reference.
  if (callbacks.context?.business === 'auxiliary' && state.opsView === 'history') state.opsView = 'realtime';
  updateWorkspaceTheme();
  if (currentPath === '/ops') rememberRuntimeSelection();
  engineering.reportAuxiliaryFrame();
  for (const view of ["screen", "realtime", "history", "alarms", "equipment", "control", "reports"])
    dom.querySelector(`#ops-tab-${view}`)?.setAttribute("aria-selected", String(currentPath === "/ops" && !!state.session && state.opsView === view));
  const workspaceAllowed = currentPath === '/engineering' ? activeModules.has('configuration')
    : currentPath === '/ops' ? ['monitoring','equipment','screens','alarms','history','control'].some(name=>activeModules.has(name))
      : currentPath === '/diagnostics' && activeModules.has('identity');
  engineering.updateVisibility(workspaceAllowed);
  dom.querySelector('#scada-capability-unavailable').hidden = workspaceAllowed;
  dom.querySelector('#workspace-panel').hidden = !workspaceAllowed;
  if (!workspaceAllowed) return;
  ui?.updateIdentityAudit?.({epoch: state.epoch, csrfToken: state.csrfToken, visible: false, onSessionExpired: expireSession});
  ui?.updatePointDiagnostics?.({business:callbacks.context?.business,localForward:!!callbacks.context?.localForward,onOpenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')?()=>navigate('/engineering'):undefined,epoch: state.epoch, maintenanceTab:unifiedNavigation ? undefined : callbacks.context?.maintenanceTab, onMaintenanceTabChanged:callbacks.context?.onMaintenanceTabChanged, csrfToken:state.csrfToken, projectId:state.opsProjectId || engineering.projectId, canAudit:activeModules.has("identity"), visible: currentPath === "/diagnostics" && !!state.session, onSessionExpired: expireSession});
  renderOpsViews();
  ui?.updateWorkspaceAlarmReminder?.({epoch:state.epoch,projectId:state.opsProjectId,
    visible:currentPath==='/ops'&&!!state.session,onSessionExpired:expireSession,
    settingsTarget:dom.querySelector('#ops-alarm-reminder-settings'), badgeTarget:dom.querySelector('#ops-alarm-reminder-status')});
  ui?.updateControlRuntime?.({business:callbacks.context?.business,epoch:state.epoch,visible:currentPath==="/ops"&&!!state.session&&state.opsView==="control",projectId:state.opsProjectId,
    recordsOnly:callbacks.context?.business==='auxiliary',actorUserId:state.session?.user?.userId,csrfToken:state.csrfToken,onProjectChanged:selectOpsProject,onSessionExpired:expireSession});
  if (callbacks.context?.business !== 'auxiliary') ui?.updateEquipmentRuntime?.({business:callbacks.context?.business,epoch: state.epoch, visible: currentPath === "/ops" && !!state.session && state.opsView === "equipment",
    projectId: state.opsProjectId, onProjectChanged: selectOpsProject, onSessionExpired: expireSession,
    onOpenPoint: reference => {state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference, nonce:++state.opsOpenNonce};state.opsView=reference.history?"history":"realtime";renderRoute();}});
  ui?.updateAlarmRuntime?.({business:callbacks.context?.business,workspaceReminder:true,onProjectChanged:selectOpsProject,onOpenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')?()=>navigate('/engineering'):undefined,epoch: state.epoch, actorUserId:state.session?.user?.userId, csrfToken: state.csrfToken, visible: currentPath === "/ops" && !!state.session && state.opsView === "alarms", projectId:state.opsProjectId, onSessionExpired: expireSession});
  ui?.updateScreenRuntime?.({onAppearance:callbacks.onAuxiliaryAppearance,business:callbacks.context?.business,embeddedShell:true,epoch: state.epoch, visible: currentPath === "/ops" && !!state.session && state.opsView === "screen", projectId: state.opsProjectId, autoSelectFirst:state.opsAutoSelectScreen, onProjectChanged: selectOpsProject, onSessionExpired: expireSession, onOpenHistory: openOpsHistory,
    onOpenScreenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')&&activeModules.has('configuration')&&activeModules.has('screens')?()=>engineering.selectEngineeringView('screens'):undefined,
    openReference:state.opsReturnReference,onOpenPoint: reference => {state.opsReturnReference=reference;state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference,nonce:++state.opsOpenNonce};state.opsView=reference.history?"history":"realtime";renderRoute();},
    onOpenAlarms: () => {state.opsView="alarms";renderRoute();},
    userName:state.session?.user?.displayName||state.session?.user?.username||'',actorUserId:state.session?.user?.userId,csrfToken:state.csrfToken,
    onOpenOpsView: view=>{if(["realtime","history","alarms","control","reports"].includes(view)){state.opsView=view;renderRoute();}},
    onOpenDiagnostics:activeModules.has('pointDiagnostics')?reference=>{if(!reference?.pointId)return;state.opsReturnReference=reference;state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference,diagnostics:true,history:false,nonce:++state.opsOpenNonce};state.opsView='realtime';renderRoute();}:undefined,
    onOpenWorkspaces:()=>void navigate('/workspaces'),onOpenPassword:()=>void navigate('/password'),onLogout:()=>callbacks.onLogout?.(),
    onOpenEngineering: workspaces().some(workspace=>workspace.entryPath==='/engineering') ? engineering.openAuxiliaryEngineering : undefined});
  if (currentPath !== "/ops" && state.ops.active) stopOpsMonitor();
  dom.querySelector("#diagnostics-panel").hidden = currentPath !== "/diagnostics";
  dom.querySelector("#ops-panel").hidden = currentPath !== "/ops";
  engineering.renderRoute();
}
for (const view of ["screen", "realtime", "history", "alarms", "equipment", "control", "reports"]) {
  const tab = dom.querySelector(`#ops-tab-${view}`);
  tab?.addEventListener("click", () => {
    if (tab.hidden) return;
    const select = () => {
      state.opsView = view; state.opsOpenPoint = null;
      if(view==='realtime')state.opsRealtimeOverviewRequest=(state.opsRealtimeOverviewRequest||0)+1;
      renderRoute();
    };
    if (currentPath === '/ops') select(); else navigate('/ops', select);
  });
  tab?.addEventListener("keydown", event => {
    const order = centralRuntimeSlot ? Object.keys(centralRuntimeCapabilities) : ["screen", "realtime", "history", "alarms", "control", "equipment", "reports"];
    const views = order.filter(id => !dom.querySelector(`#ops-tab-${id}`).hidden && (!centralMoreRuntime || centralMoreRuntime.open || !['control','equipment'].includes(id)));
    let next;
    if (event.key === "ArrowRight" || (centralRuntimeSlot && event.key === "ArrowDown")) next = views[(views.indexOf(view) + 1) % views.length];
    if (event.key === "ArrowLeft" || (centralRuntimeSlot && event.key === "ArrowUp")) next = views[(views.indexOf(view) + views.length - 1) % views.length];
    if (event.key === "Home") next = views[0];
    if (event.key === "End") next = views[views.length - 1];
    if (!next) return;
    event.preventDefault();
    const target = dom.querySelector(`#ops-tab-${next}`);
    target?.click();
    target?.focus();
  });
}
function openCentralRuntimeOverview() {
  if (disposed || callbacks.context?.business !== 'central') return;
  const view = centralRuntimeDefault(activeModules);
  if (!view) return;
  state.opsView = view; state.opsOpenPoint = null; state.opsAutoSelectScreen = view === 'screen';
  renderRoute();
}
globalThis.addEventListener('powercomm:central-runtime-overview', openCentralRuntimeOverview);
dom.querySelector("#ops-point-tools")?.addEventListener("toggle", () => {
  if (!dom.querySelector("#ops-point-tools")?.open && state.ops.active) stopOpsMonitor();
});
dom.querySelector("#ops-point-form").addEventListener("submit", event => {
  event.preventDefault();
  const key = {
    projectId: dom.querySelector("#ops-project-id").value.trim(),
    nodeId: dom.querySelector("#ops-node-id").value.trim(),
    pointId: dom.querySelector("#ops-point-id").value.trim()
  };
  if (!Object.values(key).every(value => pointIdPattern.test(value))) {
    opsMessage("ID 须以字母或数字开头，只能使用字母、数字、点、下划线、冒号和短横线，最长 64 字符。");
    return;
  }
  stopOpsMonitor();
  state.ops.active = true;
  state.ops.key = key;
  dom.querySelector("#ops-trend-points").value = key.pointId;
  renderOpsHistory();
  renderOpsTrend();
  opsMessage("正在读取最新状态…");
  void syncOpsPoint(state.ops.generation);
});

dom.querySelector("#ops-history-load").addEventListener("click", () => {
  void loadOpsHistory();
});

dom.querySelector("#ops-history-source").addEventListener("change", () => {
  state.ops.historyNextAfter = null;
  state.ops.historySamples = [];
  state.ops.historyMessage = "记录来源已切换，请查询历史。";
  renderOpsHistory();
});

dom.querySelector("#ops-history-next").addEventListener("click", () => {
  void loadOpsHistory(true);
});

dom.querySelector("#ops-trend-form").addEventListener("submit", event => {
  event.preventDefault();
  void loadOpsTrend();
});

  function update(next) {
    if (disposed) return;
    const identity = `${next.session?.user?.userId || ""}:${next.context?.requestGeneration ?? ""}`;
    const nextPath = next.visible === false ? "" : "/" + (next.workspace || "ops");
    const changedWorkspace = nextPath !== currentPath;
    callbacks = next;
    const nextModules = new Set(businessModules(Array.isArray(next.context?.modules) ? next.context.modules : [],next.context?.business));
    const changedModules = [...nextModules].sort().join(',') !== [...activeModules].sort().join(',');
    activeModules = nextModules;
    if (sessionIdentity !== identity || sessionBusiness !== next.context?.business) {
      stopOpsMonitor(); ui.reset();
      engineering.reset({startInSetup: nextPath === '/engineering' && ['forward', 'auxiliary', 'central'].includes(next.context?.business)
        && nextModules.has('configuration')});
      state.opsView = (next.context?.business === 'central' ? centralRuntimeDefault(nextModules) : runtimeEntry(next.context?.business, nextModules)?.view) || "screen";
      state.opsAutoSelectScreen = next.context?.business === 'central' && state.opsView === 'screen'; state.opsOpenPoint = null;
      state.opsProjectId = ""; state.opsReturnReference = null; ++state.epoch;
      const remembered = next.context?.runtimeSelection?.current;
      if (nextPath === '/ops' && nextModules.has('monitoring')
          && remembered?.actorUserId === next.session?.user?.userId
          && remembered.business === next.context?.business) {
        state.opsView = 'realtime'; state.opsProjectId = remembered.projectId || '';
        // This reference selects a channel only after the new workspace reads
        // its authorized published directory; it carries no data or grant.
        state.opsPublicationTarget = remembered.publicationTarget || null;
      }
      sessionIdentity = identity;
      sessionBusiness = next.context?.business;
    } else if (changedWorkspace || changedModules) {
      stopOpsMonitor(); ui.reset();
      ++state.epoch;
      engineering.suspend();
      requests.abort();
    }
    state.session = next.session;
    state.csrfToken = typeof next.session?.csrfToken === "string" ? next.session.csrfToken : "";
    currentPath = nextPath;
    engineering.applyNavigation(changedWorkspace);
    const auxiliary = callbacks.context?.business === 'auxiliary';
    const opsCapabilities = callbacks.context?.business==='central' ? centralRuntimeCapabilities : {screen:auxiliary?'equipment':'screens', realtime:'monitoring', history:'history', alarms:'alarms', control:'control', equipment:'equipment', ...(supportsReports(callbacks.context?.business)?{reports:'monitoring'}:{})};
    const availableOpsViews = Object.keys(opsCapabilities).filter(view => !(auxiliary && view === 'equipment') && activeModules.has(opsCapabilities[view]));
    if (!availableOpsViews.includes(state.opsView))
      state.opsView = (callbacks.context?.business === 'central' ? centralRuntimeDefault(activeModules) : runtimeEntry(callbacks.context?.business, activeModules)?.view)
        || availableOpsViews[0] || 'screen';
    for (const view of Object.keys(opsCapabilities))
      dom.querySelector(`#ops-tab-${view}`).hidden = (auxiliary && view === 'history') || !availableOpsViews.includes(view);
    if (realtimeNavigationGroup) realtimeNavigationGroup.hidden = !activeModules.has('monitoring');
    if (centralMoreRuntime) centralMoreRuntime.hidden = !availableOpsViews.includes('control') && !availableOpsViews.includes('equipment');
    dom.querySelector('.ops-tabs').hidden = availableOpsViews.length < (unifiedNavigation ? 1 : 2);
    if (unifiedNavigation && nextPath !== '/engineering') engineering.renderEngineeringView();
    renderRoute();
  }
  function deactivate() {
    if (disposed) return;
    disposed = true;
    ++state.epoch;
    engineering.deactivate();
    stopOpsMonitor();
    requests.abort();
    state.session = null;
    globalThis.removeEventListener('powercomm:central-runtime-overview', openCentralRuntimeOverview);
    restoreOpsNavigation();
  }
  function dispose() {
    if (cleaned) return;
    cleaned = true;
    deactivate();
    engineering.dispose();
    ui.dispose();
  }
  update(initial);
  return {update, canNavigate, deactivate, dispose, auxiliaryNavigate(action={}){
    if(disposed||callbacks.context?.business!=='auxiliary')return;
    if(action.workspace==='engineering'){
      engineering.handleNavigation(action);
    }else if(action.workspace==='ops'){
      if(!workspaces().some(workspace=>workspace.entryPath==='/ops'))return;
      if(!canNavigate('/ops'))return;
      if(action.view)state.opsView=action.view;
      if(currentPath==='/ops')renderRoute();else navigate('/ops');
    }else if(action.workspace==='diagnostics'&&workspaces().some(workspace=>workspace.entryPath==='/diagnostics'))navigate('/diagnostics');
  }};
}
