"use strict";

const API = Object.freeze({
  login: "/api/v1/auth/login",
  me: "/api/v1/auth/me",
  logout: "/api/v1/auth/logout",
  password: "/api/v1/auth/password",
  projects: "/api/v1/projects",
  users: "/api/v1/iam/users",
  realtimeLatest: "/api/v1/realtime/points/latest",
  realtimeSubscribe: "/api/v1/realtime/points/subscribe",
  publicationTasks: "/api/v1/publication-tasks",
  publicationDispatch: "/api/v1/publication-tasks/dispatch"
});

function emptyEngineering() {
  return { projects: [], projectCursor: null, selectedProjectId: "",
    users: [], userCursor: null, loaded: false,
    loadingProjects: false, loadingUsers: false, message: "",
    publication: null, publicationMessage: "", loadingPublication: false,
    dispatchingPublication: false,
    publicationLookupSerial: 0 };
}

const publicationStatusNames = Object.freeze({
  pending_authorization: "待授权", preparing: "准备中", prepared: "已准备",
  activating: "激活中", node_applied_pending_commit: "节点已应用，待确认",
  completed: "已完成", rejected: "已拒绝", failed: "失败",
  actual_unknown: "节点实际状态未知", expired: "已过期"
});

const state = { session: null, csrfToken: "", engineering: emptyEngineering(), epoch: 0,
  ops: { active: false, generation: 0, key: null, socket: null, retryTimer: null,
    retries: 0, last: null, confirmed: false } };
const loginView = document.querySelector("#login-view");
const shellView = document.querySelector("#shell-view");
const loginForm = document.querySelector("#login-form");
const loginButton = document.querySelector("#login-button");
const loginMessage = document.querySelector("#login-message");
const usernameInput = document.querySelector("#username");
const passwordInput = document.querySelector("#password");
const workspaceList = document.querySelector("#workspace-list");
const emptyWorkspaces = document.querySelector("#empty-workspaces");
const workspacePanel = document.querySelector("#workspace-panel");
const passwordPanel = document.querySelector("#password-panel");
const passwordForm = document.querySelector("#password-form");

function setMessage(message, success = false) {
  loginMessage.textContent = message;
  loginMessage.classList.toggle("success", success);
}

function setLoading(loading) {
  loginButton.disabled = loading;
  loginButton.querySelector("span").textContent = loading ? "正在验证…" : "进入系统";
}

async function responseJson(response) {
  try { return await response.json(); } catch (_) { return {}; }
}

function publicError(payload, fallback) {
  if (payload && typeof payload.message === "string" && payload.message.length > 0)
    return payload.message;
  return fallback;
}

async function restoreSession() {
  try {
    const response = await fetch(API.me, { credentials: "same-origin", cache: "no-store" });
    if (!response.ok) return false;
    acceptSession(await responseJson(response));
    return true;
  } catch (_) {
    return false;
  }
}

function acceptSession(payload) {
  stopOpsMonitor();
  state.session = payload;
  state.csrfToken = typeof payload.csrfToken === "string" ? payload.csrfToken : "";
  state.engineering = emptyEngineering();
  state.epoch += 1;
}

function expireSession() {
  stopOpsMonitor();
  state.session = null;
  state.csrfToken = "";
  state.engineering = emptyEngineering();
  state.epoch += 1;
  navigate("/login", true);
}

function internalWorkspacePath(path) {
  return typeof path === "string" && /^\/(ops|engineering|diagnostics)$/.test(path);
}

function navigate(path, replace = false) {
  if (!internalWorkspacePath(path) && path !== "/login" && path !== "/workspaces" && path !== "/password")
    path = "/workspaces";
  window.history[replace ? "replaceState" : "pushState"]({}, "", path);
  renderRoute();
}

function workspaces() {
  const items = state.session && Array.isArray(state.session.availableWorkspaces)
    ? state.session.availableWorkspaces : [];
  return items.filter(item => item && internalWorkspacePath(item.entryPath));
}

function routeAfterLogin() {
  const items = workspaces();
  if (items.length === 1) navigate(items[0].entryPath, true);
  else navigate("/workspaces", true);
}

function showLogin() {
  loginView.hidden = false;
  shellView.hidden = true;
  passwordInput.value = "";
  window.setTimeout(() => passwordInput.focus(), 0);
}

function workspaceDescription(id) {
  return {
    ops: "实时画面、告警、SOE 与趋势",
    engineering: "工程草稿、点表、规则与发布",
    diagnostics: "系统健康、链路与受控诊断"
  }[id] || "进入授权工作区";
}

function renderWorkspaceCards(items) {
  workspaceList.replaceChildren();
  items.forEach((workspace, index) => {
    const link = document.createElement("a");
    link.className = "workspace-card";
    link.href = workspace.entryPath;
    link.addEventListener("click", event => {
      event.preventDefault();
      navigate(workspace.entryPath);
    });

    const number = document.createElement("span");
    number.className = "number";
    number.textContent = String(index + 1).padStart(2, "0");
    const copy = document.createElement("div");
    const title = document.createElement("h2");
    title.textContent = workspace.name;
    const description = document.createElement("p");
    description.textContent = workspaceDescription(workspace.id);
    const arrow = document.createElement("b");
    arrow.textContent = "→";
    arrow.setAttribute("aria-hidden", "true");
    copy.append(title, description);
    link.append(number, copy, arrow);
    workspaceList.append(link);
  });
}

function renderEngineering() {
  const data = state.engineering;
  const select = document.querySelector("#project-select");
  select.replaceChildren();
  for (const project of data.projects) {
    const option = document.createElement("option");
    option.value = project.projectId;
    option.textContent = `${project.name} (${project.projectId})`;
    select.append(option);
  }
  select.value = data.selectedProjectId;
  select.disabled = data.projects.length === 0 || data.loadingProjects;
  document.querySelector("#project-directory-message").textContent = data.message;
  const moreProjects = document.querySelector("#load-more-projects");
  moreProjects.hidden = !data.projectCursor && (data.loaded || data.loadingProjects);
  moreProjects.disabled = data.loadingProjects;
  moreProjects.textContent = data.projectCursor ? "加载更多工程" : "重试加载工程";

  const rows = document.querySelector("#project-users");
  rows.replaceChildren();
  for (const user of data.users) {
    const row = document.createElement("tr");
    for (const value of [user.username, user.displayName,
      user.enabled ? "启用" : "停用", user.userId]) {
      const cell = document.createElement("td");
      cell.textContent = value || "—";
      row.append(cell);
    }
    rows.append(row);
  }
  if (!data.users.length) {
    const row = document.createElement("tr");
    const cell = document.createElement("td");
    cell.colSpan = 4;
    cell.className = "muted";
    cell.textContent = data.loadingUsers ? "正在读取用户…"
      : data.selectedProjectId ? "当前没有可显示的用户" : "请先选择工程";
    row.append(cell);
    rows.append(row);
  }
  document.querySelector("#reload-project-users").disabled =
    !data.selectedProjectId || data.loadingUsers;
  const moreUsers = document.querySelector("#load-more-users");
  moreUsers.hidden = !data.userCursor;
  moreUsers.disabled = data.loadingUsers;
  document.querySelector("#publication-task-button").disabled =
    !data.selectedProjectId || data.loadingPublication;
  document.querySelector("#publication-task-message").textContent =
    data.publicationMessage;
  const detail = document.querySelector("#publication-task-detail");
  detail.hidden = !data.publication;
  const dispatchButton = document.querySelector("#publication-dispatch-button");
  dispatchButton.hidden = !data.publication
    || data.publication.status !== "pending_authorization";
  dispatchButton.disabled = data.dispatchingPublication || data.loadingPublication;
  dispatchButton.textContent = data.dispatchingPublication ? "正在受理…" : "派发此任务";
  if (data.publication) {
    document.querySelector("#publication-task-status").textContent =
      publicationStatusNames[data.publication.status] || data.publication.status;
    document.querySelector("#publication-task-revision").textContent =
      data.publication.revisionId;
    document.querySelector("#publication-task-node").textContent =
      data.publication.nodeId;
    document.querySelector("#publication-task-updated").textContent =
      data.publication.updatedAt;
  }
}

async function loadProjects(append = false) {
  const data = state.engineering;
  if (data.loadingProjects) return;
  const epoch = state.epoch;
  data.loadingProjects = true;
  data.message = "正在读取授权工程…";
  renderEngineering();
  try {
    const params = new URLSearchParams({ limit: "20" });
    if (append && data.projectCursor)
      params.set("afterProjectId", data.projectCursor);
    const response = await fetch(`${API.projects}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.loaded = response.status === 403;
      data.message = publicError(payload, "工程目录读取失败，请重试");
      return;
    }
    if (payload.schemaVersion !== "1" || !Array.isArray(payload.projects))
      throw new Error("invalid project directory");
    const known = new Set(append ? data.projects.map(item => item.projectId) : []);
    const projects = append ? data.projects.slice() : [];
    for (const project of payload.projects) {
      if (project && typeof project.projectId === "string"
          && typeof project.name === "string" && !known.has(project.projectId)) {
        projects.push(project);
        known.add(project.projectId);
      }
    }
    data.projects = projects;
    data.projectCursor = typeof payload.nextAfterProjectId === "string"
      ? payload.nextAfterProjectId : null;
    data.loaded = true;
    if (!projects.some(item => item.projectId === data.selectedProjectId)) {
      data.selectedProjectId = projects.length ? projects[0].projectId : "";
      data.publication = null;
      data.publicationMessage = "";
      data.publicationLookupSerial++;
      data.loadingPublication = false;
    }
    data.message = projects.length ? "" : "当前没有可读取的工程";
    if (data.selectedProjectId && !append) void loadUsers(false);
  } catch (_) {
    if (epoch === state.epoch) data.message = "无法连接工程目录，请重试";
  } finally {
    if (epoch === state.epoch) {
      data.loadingProjects = false;
      renderEngineering();
    }
  }
}

async function loadUsers(append = false) {
  const data = state.engineering;
  if (data.loadingUsers || !data.selectedProjectId) return;
  const epoch = state.epoch;
  const projectId = data.selectedProjectId;
  data.loadingUsers = true;
  if (!append) { data.users = []; data.userCursor = null; }
  data.message = "正在读取工程用户…";
  renderEngineering();
  try {
    const params = new URLSearchParams({ projectId, limit: "20" });
    if (append && data.userCursor)
      params.set("afterUserId", data.userCursor);
    const response = await fetch(`${API.users}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.message = response.status === 403 ? "没有读取此工程用户的权限"
        : publicError(payload, "用户目录读取失败，请重试");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || !Array.isArray(payload.users)) throw new Error("invalid user directory");
    data.users = append ? data.users.concat(payload.users) : payload.users;
    data.userCursor = typeof payload.nextAfterUserId === "string"
      ? payload.nextAfterUserId : null;
    data.message = data.users.length ? "" : "此工程当前没有可显示的用户";
  } catch (_) {
    if (epoch === state.epoch && projectId === data.selectedProjectId)
      data.message = "无法连接用户目录，请重试";
  } finally {
    if (epoch === state.epoch) {
      data.loadingUsers = false;
      renderEngineering();
      if (projectId !== data.selectedProjectId) void loadUsers(false);
    }
  }
}

async function loadPublicationTask() {
  const data = state.engineering;
  const publicationId = document.querySelector("#publication-task-id").value.trim();
  const projectId = data.selectedProjectId;
  if (!projectId || data.loadingPublication) return;
  if (!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(publicationId)) {
    data.publication = null;
    data.publicationMessage = "请输入有效的任务 ID";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.publicationLookupSerial;
  data.loadingPublication = true;
  data.publication = null;
  data.publicationMessage = "正在读取发布任务…";
  renderEngineering();
  try {
    const params = new URLSearchParams({ projectId, publicationId });
    const response = await fetch(`${API.publicationTasks}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.publicationLookupSerial) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.publicationMessage = response.status === 403
        ? "没有查询此工程发布任务的权限"
        : response.status === 404 ? "此工程中没有该发布任务"
          : publicError(payload, "发布任务读取失败，请重试");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.publicationId !== publicationId
        || typeof payload.status !== "string"
        || typeof payload.revisionId !== "string"
        || typeof payload.nodeId !== "string"
        || typeof payload.updatedAt !== "string")
      throw new Error("invalid publication task");
    data.publication = payload;
    data.publicationMessage = payload.status === "actual_unknown"
      ? "节点实际版本需要核对；请勿根据此状态重发激活命令。"
      : "已读取任务的持久状态";
  } catch (_) {
    if (epoch === state.epoch && serial === data.publicationLookupSerial)
      data.publicationMessage = "无法连接发布任务服务，请重试";
  } finally {
    if (epoch === state.epoch && serial === data.publicationLookupSerial) {
      data.loadingPublication = false;
      renderEngineering();
    }
  }
}

async function dispatchPublicationTask() {
  const data = state.engineering;
  const task = data.publication;
  if (!task || task.status !== "pending_authorization"
      || data.dispatchingPublication || data.loadingPublication
      || task.projectId !== data.selectedProjectId) return;
  const epoch = state.epoch;
  data.dispatchingPublication = true;
  data.publicationMessage = "正在受理派发…";
  renderEngineering();
  try {
    const response = await fetch(API.publicationDispatch, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: { "Content-Type": "application/json", "X-CSRF-Token": state.csrfToken },
      body: JSON.stringify({ schemaVersion: "1", projectId: task.projectId,
        publicationId: task.publicationId, nodeId: task.nodeId })
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || data.selectedProjectId !== task.projectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.publicationMessage = publicError(payload, "派发受理失败，请刷新任务状态");
      return;
    }
    if (response.status !== 202 || payload.accepted !== true
        || payload.projectId !== task.projectId
        || payload.publicationId !== task.publicationId)
      throw new Error("invalid dispatch response");
    data.publicationMessage = "已受理派发；请查询持久状态确认结果";
    data.publication = null;
  } catch (_) {
    if (epoch === state.epoch)
      data.publicationMessage = "无法连接派发服务，请查询任务状态";
  } finally {
    if (epoch === state.epoch) {
      data.dispatchingPublication = false;
      renderEngineering();
    }
  }
}

const pointIdPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;

function stopOpsMonitor() {
  const ops = state.ops;
  ops.generation++;
  ops.active = false;
  ops.key = null;
  ops.last = null;
  ops.confirmed = false;
  ops.retries = 0;
  if (ops.retryTimer !== null) window.clearTimeout(ops.retryTimer);
  ops.retryTimer = null;
  if (ops.socket) ops.socket.close();
  ops.socket = null;
  renderOpsReading();
  opsMessage("输入三个 ID 后开始监视。");
}

function opsIsActive(generation) {
  return state.ops.active && state.ops.generation === generation
    && window.location.pathname === "/ops" && Boolean(state.session);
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

function renderOpsReading() {
  const ops = state.ops;
  const reading = document.querySelector("#ops-reading");
  reading.hidden = !ops.last;
  if (!ops.last) return;
  const data = ops.last;
  const point = data.point;
  const current = ops.confirmed && data.availability === "current";
  const availability = document.querySelector("#ops-availability");
  availability.textContent = current ? "当前" : data.availability === "stale" ? "陈旧" : "待同步";
  availability.classList.toggle("current", current);
  availability.classList.toggle("stale", !current);
  document.querySelector("#ops-value").textContent = pointValueLabel(point.value);
  document.querySelector("#ops-value-kind").textContent = point.value.kind;
  const quality = point.quality;
  const rawQuality = quality.raw && typeof quality.raw.protocol === "string"
    && typeof quality.raw.bits === "string" ? ` · ${quality.raw.protocol}:${quality.raw.bits}` : "";
  document.querySelector("#ops-quality").textContent =
    `${quality.validity} · ${quality.freshness}${quality.test ? " · 测试" : ""}${quality.substituted ? " · 替代" : ""}${rawQuality}`;
  document.querySelector("#ops-source-time").textContent = pointTimeLabel(point.sourceTime);
  document.querySelector("#ops-received-time").textContent = pointTimeLabel(point.receivedTime);
  document.querySelector("#ops-source-node").textContent = data.nodeId;
  document.querySelector("#ops-revision").textContent = data.configRevision;
  document.querySelector("#ops-sequence").textContent = `${data.streamId} / ${data.nextSequence}`;
}

function opsMessage(message) {
  document.querySelector("#ops-message").textContent = message;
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

function renderRoute() {
  if (window.location.pathname !== "/ops" && state.ops.active) stopOpsMonitor();
  if (!state.session) {
    if (window.location.pathname !== "/login")
      window.history.replaceState({}, "", "/login");
    showLogin();
    return;
  }

  loginView.hidden = true;
  shellView.hidden = false;
  passwordPanel.hidden = window.location.pathname !== "/password";
  const user = state.session.user || {};
  document.querySelector("#welcome-copy").textContent =
    `${user.displayName || user.username || "用户"}，请选择本次工作的入口。`;

  const items = workspaces();
  if (window.location.pathname === "/password") {
    workspaceList.hidden = true;
    emptyWorkspaces.hidden = true;
    workspacePanel.hidden = true;
    document.querySelector("#shell-title").textContent = "账户安全";
    return;
  }
  const active = items.find(item => item.entryPath === window.location.pathname);
  if (active) {
    workspaceList.hidden = true;
    emptyWorkspaces.hidden = true;
    workspacePanel.hidden = false;
    document.querySelector("#shell-title").textContent = "工作区";
    document.querySelector("#workspace-code").textContent = active.id.toUpperCase();
    document.querySelector("#workspace-title").textContent = active.name;
    const engineering = active.id === "engineering";
    const ops = active.id === "ops";
    document.querySelector("#workspace-placeholder").hidden = engineering || ops;
    document.querySelector("#ops-panel").hidden = !ops;
    document.querySelector("#engineering-panel").hidden = !engineering;
    if (engineering) {
      renderEngineering();
      if (!state.engineering.loaded && !state.engineering.loadingProjects)
        void loadProjects(false);
    }
    return;
  }

  if (state.ops.active) stopOpsMonitor();
  if (window.location.pathname !== "/workspaces")
    window.history.replaceState({}, "", "/workspaces");
  workspacePanel.hidden = true;
  document.querySelector("#shell-title").textContent = "选择工作区";
  workspaceList.hidden = items.length === 0;
  emptyWorkspaces.hidden = items.length !== 0;
  renderWorkspaceCards(items);
}

loginForm.addEventListener("submit", async event => {
  event.preventDefault();
  const username = usernameInput.value.trim();
  const password = passwordInput.value;
  if (!username || !password) {
    setMessage("请输入用户名和密码");
    return;
  }

  setLoading(true);
  setMessage("");
  try {
    const response = await fetch(API.login, {
      method: "POST",
      credentials: "same-origin",
      cache: "no-store",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ schemaVersion: "1", username, password })
    });
    const payload = await responseJson(response);
    passwordInput.value = "";
    if (!response.ok) {
      setMessage(publicError(payload, "登录失败，请稍后重试"));
      return;
    }
    acceptSession(payload);
    setMessage("身份验证成功", true);
    routeAfterLogin();
  } catch (_) {
    setMessage("无法连接认证服务，请确认服务端已启动");
  } finally {
    setLoading(false);
  }
});

document.querySelector("#toggle-password").addEventListener("click", event => {
  const revealing = passwordInput.type === "password";
  passwordInput.type = revealing ? "text" : "password";
  event.currentTarget.textContent = revealing ? "隐藏" : "显示";
  event.currentTarget.setAttribute("aria-label", revealing ? "隐藏密码" : "显示密码");
});

document.querySelector("#logout-button").addEventListener("click", async () => {
  stopOpsMonitor();
  try {
    await fetch(API.logout, {
      method: "POST",
      credentials: "same-origin",
      cache: "no-store",
      headers: state.csrfToken ? { "X-CSRF-Token": state.csrfToken } : {}
    });
  } finally {
    expireSession();
  }
});

document.querySelector("#ops-point-form").addEventListener("submit", event => {
  event.preventDefault();
  const key = {
    projectId: document.querySelector("#ops-project-id").value.trim(),
    nodeId: document.querySelector("#ops-node-id").value.trim(),
    pointId: document.querySelector("#ops-point-id").value.trim()
  };
  if (!Object.values(key).every(value => pointIdPattern.test(value))) {
    opsMessage("ID 须以字母或数字开头，只能使用字母、数字、点、下划线、冒号和短横线，最长 64 字符。");
    return;
  }
  stopOpsMonitor();
  state.ops.active = true;
  state.ops.key = key;
  opsMessage("正在读取最新状态…");
  void syncOpsPoint(state.ops.generation);
});

document.querySelector("#project-select").addEventListener("change", event => {
  state.engineering.selectedProjectId = event.currentTarget.value;
  state.engineering.users = [];
  state.engineering.userCursor = null;
  state.engineering.publication = null;
  state.engineering.publicationMessage = "";
  state.engineering.publicationLookupSerial++;
  state.engineering.loadingPublication = false;
  renderEngineering();
  void loadUsers(false);
});
document.querySelector("#publication-task-form").addEventListener("submit", event => {
  event.preventDefault();
  void loadPublicationTask();
});
document.querySelector("#publication-dispatch-button").addEventListener("click", () =>
  void dispatchPublicationTask());
document.querySelector("#load-more-projects").addEventListener("click", () =>
  void loadProjects(Boolean(state.engineering.projectCursor)));
document.querySelector("#reload-project-users").addEventListener("click", () =>
  void loadUsers(false));
document.querySelector("#load-more-users").addEventListener("click", () =>
  void loadUsers(true));

document.querySelector("#back-to-workspaces").addEventListener("click", () => navigate("/workspaces"));
document.querySelector("#back-from-password").addEventListener("click", () => navigate("/workspaces"));
document.querySelector("#change-password-button").addEventListener("click", () => navigate("/password"));
passwordForm.addEventListener("submit", async event => {
  event.preventDefault();
  const current = document.querySelector("#current-password");
  const next = document.querySelector("#new-password");
  const confirm = document.querySelector("#confirm-password");
  const message = document.querySelector("#password-message");
  const button = document.querySelector("#save-password-button");
  if (next.value !== confirm.value) {
    message.textContent = "两次输入的新密码不一致";
    return;
  }
  if (next.value.length < 12 || next.value === current.value) {
    message.textContent = "新密码至少需要 12 个字符，且不能与旧密码相同";
    return;
  }
  button.disabled = true;
  message.textContent = "";
  try {
    const response = await fetch(API.password, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: { "Content-Type": "application/json", "X-CSRF-Token": state.csrfToken },
      body: JSON.stringify({ schemaVersion: "1", currentPassword: current.value, newPassword: next.value })
    });
    current.value = "";
    next.value = "";
    confirm.value = "";
    const payload = await responseJson(response);
    if (!response.ok) {
      message.textContent = publicError(payload, "修改失败，请稍后重试");
      if (response.status === 401) {
        expireSession();
      }
      return;
    }
    expireSession();
    setMessage("密码已修改，请用新密码重新登录", true);
  } catch (_) {
    message.textContent = "无法连接服务端，请稍后重试";
  } finally {
    button.disabled = false;
  }
});
window.addEventListener("popstate", renderRoute);

(async function boot() {
  const restored = await restoreSession();
  if (restored) {
    if (window.location.pathname === "/login") routeAfterLogin();
    else renderRoute();
  } else {
    renderRoute();
  }
})();
