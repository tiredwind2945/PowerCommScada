"use strict";

const API = Object.freeze({
  login: "/api/v1/auth/login",
  me: "/api/v1/auth/me",
  logout: "/api/v1/auth/logout",
  password: "/api/v1/auth/password",
  projects: "/api/v1/projects",
  users: "/api/v1/iam/users",
  realtimeLatest: "/api/v1/realtime/points/latest",
  historyPoints: "/api/v1/history/points",
  historyEvents: "/api/v1/history/events",
  historyTrends: "/api/v1/history/trends",
  realtimeSubscribe: "/api/v1/realtime/points/subscribe",
  publicationTasks: "/api/v1/publication-tasks",
  activationTasks: "/api/v1/activation-tasks",
  publicationSource: "/api/v1/publication-sources",
  draftArtifacts: "/api/v1/draft-artifacts",
  draftRevisions: "/api/v1/draft-revisions",
  draftChannels: "/api/v1/draft-channels",
  draftChannelRevision: "/api/v1/draft-channels/revision",
  draftPoints: "/api/v1/draft-points",
  draftPointRevision: "/api/v1/draft-points/revision",
  publicationDispatch: "/api/v1/publication-tasks/dispatch",
  publicationReconcile: "/api/v1/publication-tasks/reconcile"
});

function emptyEngineering() {
  return { projects: [], projectCursor: null, selectedProjectId: "",
    users: [], userCursor: null, loaded: false,
    loadingProjects: false, loadingUsers: false, message: "",
    publication: null, publicationMessage: "", loadingPublication: false,
    dispatchingPublication: false, creatingPublication: false,
    publicationCreateMessage: "",
    publicationSource: null, loadingPublicationSource: false,
    draftArtifact: null, loadingDraftArtifact: false, savingDraftArtifact: false,
    draftArtifactMessage: "", draftArtifactSerial: 0,
    creatingDraft: false, draftCreateMessage: "", draftCreateSerial: 0,
    draftChannelVersion: null, draftChannelBusy: false,
    draftChannelMessage: "", draftChannelSerial: 0,
    draftPointVersion: null, draftPointBusy: false,
    draftPointMessage: "", draftPointSerial: 0,
    publicationLookupSerial: 0, publicationCreateSerial: 0,
    publicationSourceSerial: 0 };
}

const publicationStatusNames = Object.freeze({
  pending_authorization: "待授权", preparing: "准备中", prepared: "已准备",
  activating: "激活中", node_applied_pending_commit: "节点已应用，待确认",
  completed: "已完成", rejected: "已拒绝", failed: "失败",
  actual_unknown: "节点实际状态未知", expired: "已过期"
});

const state = { session: null, csrfToken: "", engineering: emptyEngineering(), epoch: 0,
  ops: { active: false, generation: 0, key: null, socket: null, retryTimer: null,
    retries: 0, last: null, confirmed: false,
    historyLoading: false, historySamples: [], historyMessage: "",
    historyRange: null, historyNextAfter: null, historyPage: 0,
    trendLoading: false, trendRows: [], trendSeries: [], trendRange: null,
    trendMessage: "" } };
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
  const selectedProject = data.projects.find(item =>
    item.projectId === data.selectedProjectId);
  const canCreate = selectedProject && ["active", "pending_activation"].includes(selectedProject.status);
  document.querySelector("#draft-create-button").disabled =
    !canCreate || data.creatingDraft;
  document.querySelector("#draft-find-button").disabled =
    !canCreate || data.creatingDraft;
  document.querySelector("#draft-create-message").textContent = data.draftCreateMessage;
  document.querySelector("#draft-channel-check").disabled =
    !canCreate || data.draftChannelBusy;
  document.querySelector("#draft-channel-create").disabled =
    !canCreate || !data.draftChannelVersion || data.draftChannelBusy;
  document.querySelector("#draft-channel-find").disabled =
    !canCreate || data.draftChannelBusy;
  document.querySelector("#draft-channel-message").textContent =
    data.draftChannelMessage;
  document.querySelector("#draft-point-check").disabled =
    !canCreate || data.draftPointBusy;
  document.querySelector("#draft-point-create").disabled =
    !canCreate || !data.draftPointVersion || data.draftPointBusy;
  document.querySelector("#draft-point-find").disabled =
    !canCreate || data.draftPointBusy;
  document.querySelector("#draft-point-message").textContent =
    data.draftPointMessage;
  document.querySelector("#draft-prepare-check").disabled =
    !canCreate || data.loadingDraftArtifact || data.savingDraftArtifact;
  document.querySelector("#draft-prepare-save").disabled =
    !canCreate || !data.draftArtifact || data.draftArtifact.artifactCurrent
    || data.savingDraftArtifact;
  document.querySelector("#draft-prepare-message").textContent = data.draftArtifactMessage;
  document.querySelector("#publication-source-button").disabled =
    !canCreate || data.loadingPublicationSource || data.creatingPublication;
  document.querySelector("#publication-create-button").disabled =
    !canCreate || !data.publicationSource || data.creatingPublication;
  document.querySelector("#publication-create-button").textContent =
    selectedProject?.status === "pending_activation" ? "创建待授权激活任务" : "创建待授权发布任务";
  document.querySelector("#publication-create-baseline").textContent =
    data.publicationSource
      ? data.publicationSource.activationRequired
        ? "首次激活：当前无已生效版本。"
        : `预期当前已发布版本：${data.publicationSource.expectedActualRevision}`
      : selectedProject?.status === "pending_activation"
        ? "该工程待启用；检查工件后创建独立激活任务。"
        : selectedProject && !canCreate
          ? "该工程当前不能发布。"
        : selectedProject ? "先检查草稿工件以读取当前版本。" : "请先选择工程";
  document.querySelector("#publication-create-message").textContent =
    data.publicationCreateMessage;
  document.querySelector("#publication-task-message").textContent =
    data.publicationMessage;
  const detail = document.querySelector("#publication-task-detail");
  detail.hidden = !data.publication;
  const dispatchButton = document.querySelector("#publication-dispatch-button");
  dispatchButton.hidden = !data.publication
    || !["pending_authorization", "actual_unknown"].includes(data.publication.status);
  dispatchButton.disabled = data.dispatchingPublication || data.loadingPublication;
  dispatchButton.textContent = data.dispatchingPublication ? "正在受理…"
    : data.publication?.status === "actual_unknown" ? "核查节点实际配置" : "派发此任务";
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
      data.publicationCreateMessage = "";
      data.publicationLookupSerial++;
      data.loadingPublication = false;
      data.publicationCreateSerial++;
      data.creatingPublication = false;
      data.publicationSourceSerial++;
      data.loadingPublicationSource = false;
      data.publicationSource = null;
      data.draftArtifactSerial++;
      data.draftArtifact = null;
      data.loadingDraftArtifact = false;
      data.savingDraftArtifact = false;
      data.draftArtifactMessage = "";
      data.draftCreateSerial++;
      data.creatingDraft = false;
      data.draftCreateMessage = "";
      data.draftChannelSerial++;
      data.draftChannelVersion = null;
      data.draftChannelBusy = false;
      data.draftChannelMessage = "";
      document.querySelector("#draft-channel-version").value = "";
      data.draftPointSerial++;
      data.draftPointVersion = null;
      data.draftPointBusy = false;
      data.draftPointMessage = "";
      document.querySelector("#draft-point-version").value = "";
      document.querySelector("#draft-prepare-revision-version").value = "";
      document.querySelector("#draft-prepare-artifact-version").value = "";
      document.querySelector("#publication-create-source-version").value = "";
      document.querySelector("#publication-create-artifact-version").value = "";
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
      ? "节点实际版本待核对，可执行只读核查；核查不会重新激活配置。"
      : payload.status === "completed"
        ? "发布已完成。"
        : "已读取任务的持久状态";
    if (payload.status === "completed") {
      clearPublicationSource();
      await loadProjects(false);
    }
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

function clearPublicationSource() {
  const data = state.engineering;
  data.publicationSourceSerial++;
  data.publicationSource = null;
  data.draftArtifactSerial++;
  data.draftArtifact = null;
  data.loadingDraftArtifact = false;
  data.savingDraftArtifact = false;
  data.draftArtifactMessage = "草稿或节点已更改，请重新读取草稿版本。";
  document.querySelector("#draft-prepare-revision-version").value = "";
  document.querySelector("#draft-prepare-artifact-version").value = "";
  data.loadingPublicationSource = false;
  data.publicationCreateMessage = "草稿或节点已更改，请重新检查工件。";
  document.querySelector("#publication-create-source-version").value = "";
  document.querySelector("#publication-create-artifact-version").value = "";
  renderEngineering();
}

async function createDraftRevision() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const selected = data.projects.find(item => item.projectId === projectId);
  if (!selected || data.creatingDraft) return;
  const revisionId = document.querySelector("#draft-create-id").value.trim();
  const changeNote = document.querySelector("#draft-create-note").value.trim();
  const expectedActiveRevisionId = selected.activeRevisionId ?? null;
  if (!pointIdPattern.test(revisionId) || changeNote.length > 500
      || !/^[1-9][0-9]*$/.test(selected.rowVersion)
      || (expectedActiveRevisionId !== null
          && !pointIdPattern.test(expectedActiveRevisionId))) {
    data.draftCreateMessage = "请核对修订 ID、变更说明和工程版本。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftCreateSerial;
  data.creatingDraft = true;
  data.draftCreateMessage = "正在创建工程草稿…";
  renderEngineering();
  try {
    const response = await fetch(API.draftRevisions, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json", "X-CSRF-Token": state.csrfToken},
      body: JSON.stringify({schemaVersion: "1", projectId, revisionId,
        expectedActiveRevisionId, expectedProjectRowVersion: selected.rowVersion,
        changeNote})
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftCreateSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftCreateMessage = response.status === 409
        ? "工程基线或版本已变化，请刷新工程目录后重新创建。"
        : publicError(payload, "创建结果未知，请按修订 ID 核验后再重试。");
      if (response.status === 409) void loadProjects(false);
      return;
    }
    if (response.status !== 201 || payload.schemaVersion !== "1"
        || payload.projectId !== projectId || payload.revisionId !== revisionId
        || payload.basedOnRevisionId !== expectedActiveRevisionId
        || payload.status !== "draft"
        || !/^[1-9][0-9]*$/.test(payload.rowVersion)
        || !/^[1-9][0-9]*$/.test(payload.revisionNumber))
      throw new Error("invalid draft creation response");
    document.querySelector("#publication-create-revision").value = revisionId;
    document.querySelector("#draft-channel-revision").value = revisionId;
    document.querySelector("#draft-channel-version").value = payload.rowVersion;
    data.draftChannelVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    document.querySelector("#draft-point-revision").value = revisionId;
    document.querySelector("#draft-point-version").value = payload.rowVersion;
    data.draftPointVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    clearPublicationSource();
    data.draftCreateMessage = `草稿 ${revisionId} 已创建；可继续录入配置。`;
    void loadProjects(false);
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftCreateSerial
        && projectId === data.selectedProjectId)
      data.draftCreateMessage = "创建结果未知，请按修订 ID 核验后再重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftCreateSerial
        && projectId === data.selectedProjectId) {
      data.creatingDraft = false;
      renderEngineering();
    }
  }
}

async function findDraftRevision() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-create-id").value.trim();
  if (!projectId || data.creatingDraft) return;
  if (!pointIdPattern.test(revisionId)) {
    data.draftCreateMessage = "请填写有效的草稿修订 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftCreateSerial;
  data.creatingDraft = true;
  data.draftCreateMessage = "正在核验草稿…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId});
    const response = await fetch(`${API.draftRevisions}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftCreateSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftCreateMessage = response.status === 404
        ? "未找到该工程的草稿修订；若刚提交结果未知，请稍后再核验。"
        : publicError(payload, "草稿核验失败，请重试。");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.status !== "draft"
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid draft revision");
    document.querySelector("#publication-create-revision").value = revisionId;
    document.querySelector("#draft-channel-revision").value = revisionId;
    document.querySelector("#draft-channel-version").value = payload.rowVersion;
    data.draftChannelVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    document.querySelector("#draft-point-revision").value = revisionId;
    document.querySelector("#draft-point-version").value = payload.rowVersion;
    data.draftPointVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    clearPublicationSource();
    data.draftCreateMessage = `草稿 ${revisionId} 已存在，当前版本 ${payload.rowVersion}。`;
    void loadProjects(false);
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftCreateSerial
        && projectId === data.selectedProjectId)
      data.draftCreateMessage = "草稿核验失败，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftCreateSerial
        && projectId === data.selectedProjectId) {
      data.creatingDraft = false;
      renderEngineering();
    }
  }
}

function invalidateDraftChannelVersion() {
  const data = state.engineering;
  data.draftChannelSerial++;
  data.draftChannelVersion = null;
  data.draftChannelBusy = false;
  data.draftChannelMessage = "草稿修订已更改，请重新读取版本。";
  document.querySelector("#draft-channel-version").value = "";
  renderEngineering();
}

async function checkDraftChannelRevision() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-channel-revision").value.trim();
  if (!projectId || data.draftChannelBusy) return;
  if (!pointIdPattern.test(revisionId)) {
    data.draftChannelMessage = "请填写有效的草稿修订 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftChannelSerial;
  data.draftChannelBusy = true;
  data.draftChannelVersion = null;
  document.querySelector("#draft-channel-version").value = "";
  data.draftChannelMessage = "正在读取草稿版本…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId});
    const response = await fetch(`${API.draftChannelRevision}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftChannelSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftChannelMessage = response.status === 403
        ? "没有编辑该工程草稿的权限。"
        : response.status === 404 ? "草稿修订不存在。"
          : publicError(payload, "草稿版本读取失败。");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.status !== "draft"
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid draft revision");
    data.draftChannelVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    document.querySelector("#draft-channel-version").value = payload.rowVersion;
    data.draftChannelMessage = "已读取当前草稿版本，可创建通道。";
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftChannelSerial)
      data.draftChannelMessage = "草稿版本读取失败，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftChannelSerial) {
      data.draftChannelBusy = false;
      renderEngineering();
    }
  }
}

async function createDraftChannel() {
  const data = state.engineering;
  const version = data.draftChannelVersion;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-channel-revision").value.trim();
  const channelId = document.querySelector("#draft-channel-id").value.trim();
  const nodeId = document.querySelector("#draft-channel-node").value.trim();
  if (!version || data.draftChannelBusy || version.projectId !== projectId
      || version.revisionId !== revisionId) return;
  const port = Number(document.querySelector("#draft-channel-port").value);
  const commonAddress = Number(document.querySelector("#draft-channel-common").value);
  const reconnectIntervalMs = Number(document.querySelector("#draft-channel-reconnect").value);
  const settings = {schemaVersion: 1, configType: "iec104Client",
    remoteAddress: document.querySelector("#draft-channel-remote").value.trim(),
    port, localAddress: document.querySelector("#draft-channel-local").value.trim(),
    commonAddress,
    stationTimeZone: document.querySelector("#draft-channel-timezone").value.trim(),
    autoReconnect: document.querySelector("#draft-channel-auto").checked,
    reconnectIntervalMs,
    automaticGeneralInterrogation: document.querySelector("#draft-channel-gi").checked};
  if (![channelId, nodeId].every(value => pointIdPattern.test(value))
      || !PowerCommCommunicationInputsV1.port(port)
      || !PowerCommCommunicationInputsV1.scadaCommonAddress(commonAddress)
      || !Number.isInteger(reconnectIntervalMs)
      || reconnectIntervalMs < 1 || reconnectIntervalMs > 3600000
      || !settings.remoteAddress || settings.remoteAddress.length > 128
      || settings.localAddress.length > 128 || settings.stationTimeZone.length > 128) {
    data.draftChannelMessage = "请核对通道 ID、节点和 IEC 104 参数。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftChannelSerial;
  data.draftChannelBusy = true;
  data.draftChannelMessage = "正在创建通道草稿…";
  renderEngineering();
  try {
    const response = await fetch(API.draftChannels, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json", "X-CSRF-Token": state.csrfToken},
      body: JSON.stringify({schemaVersion: "1", projectId, revisionId, channelId,
        nodeId, expectedRevisionRowVersion: version.rowVersion,
        enabled: document.querySelector("#draft-channel-enabled").checked,
        iec104Client: settings})
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftChannelSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftChannelVersion = null;
      document.querySelector("#draft-channel-version").value = "";
      data.draftChannelMessage = response.status === 409
        ? "草稿版本或通道 ID 已变化，请核验通道并重新读取草稿版本。"
        : publicError(payload, "创建结果未知，请按通道 ID 核验。");
      return;
    }
    if (response.status !== 201 || payload.schemaVersion !== "1"
        || payload.projectId !== projectId || payload.revisionId !== revisionId
        || payload.channelId !== channelId || payload.nodeId !== nodeId
        || payload.protocolId !== "iec104"
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid channel creation response");
    data.draftChannelVersion = null;
    document.querySelector("#draft-channel-version").value = "";
    data.draftPointVersion = null;
    document.querySelector("#draft-point-version").value = "";
    document.querySelector("#publication-create-revision").value = revisionId;
    document.querySelector("#publication-create-node").value = nodeId;
    clearPublicationSource();
    data.draftChannelMessage = `通道 ${channelId} 已保存；请重新读取草稿版本后继续配置。`;
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftChannelSerial
        && projectId === data.selectedProjectId) {
      data.draftChannelVersion = null;
      document.querySelector("#draft-channel-version").value = "";
      data.draftChannelMessage = "创建结果未知，请按通道 ID 核验。";
    }
  } finally {
    if (epoch === state.epoch && serial === data.draftChannelSerial
        && projectId === data.selectedProjectId) {
      data.draftChannelBusy = false;
      renderEngineering();
    }
  }
}

async function findDraftChannel() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-channel-revision").value.trim();
  const channelId = document.querySelector("#draft-channel-id").value.trim();
  if (!projectId || data.draftChannelBusy) return;
  if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(channelId)) {
    data.draftChannelMessage = "请填写有效的草稿修订 ID 和通道 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftChannelSerial;
  data.draftChannelBusy = true;
  data.draftChannelMessage = "正在核验通道…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId, channelId});
    const response = await fetch(`${API.draftChannels}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftChannelSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftChannelMessage = response.status === 404
        ? "未找到该工程修订中的通道；若刚提交结果未知，请稍后再核验。"
        : publicError(payload, "通道核验失败，请重试。");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.channelId !== channelId
        || payload.protocolId !== "iec104" || !payload.iec104Client
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid draft channel");
    data.draftChannelMessage = `通道 ${channelId} 已存在，当前行版本 ${payload.rowVersion}。`;
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftChannelSerial)
      data.draftChannelMessage = "通道核验失败，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftChannelSerial) {
      data.draftChannelBusy = false;
      renderEngineering();
    }
  }
}

function invalidateDraftPointVersion() {
  const data = state.engineering;
  data.draftPointSerial++;
  data.draftPointVersion = null;
  data.draftPointBusy = false;
  data.draftPointMessage = "草稿修订已更改，请重新读取版本。";
  document.querySelector("#draft-point-version").value = "";
  renderEngineering();
}

async function checkDraftPointRevision() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-point-revision").value.trim();
  if (!projectId || data.draftPointBusy) return;
  if (!pointIdPattern.test(revisionId)) {
    data.draftPointMessage = "请填写有效的草稿修订 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftPointSerial;
  data.draftPointBusy = true;
  data.draftPointVersion = null;
  document.querySelector("#draft-point-version").value = "";
  data.draftPointMessage = "正在读取草稿版本…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId});
    const response = await fetch(`${API.draftPointRevision}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftPointSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftPointMessage = response.status === 403
        ? "没有编辑该工程点位的权限。"
        : response.status === 404 ? "草稿修订不存在。"
          : publicError(payload, "草稿版本读取失败。");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.status !== "draft"
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid point revision");
    data.draftPointVersion = {projectId, revisionId, rowVersion: payload.rowVersion};
    document.querySelector("#draft-point-version").value = payload.rowVersion;
    data.draftPointMessage = "已读取当前草稿版本，可创建逻辑点。";
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftPointSerial)
      data.draftPointMessage = "草稿版本读取失败，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftPointSerial) {
      data.draftPointBusy = false;
      renderEngineering();
    }
  }
}

async function createDraftPoint() {
  const data = state.engineering;
  const version = data.draftPointVersion;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-point-revision").value.trim();
  if (!version || data.draftPointBusy || version.projectId !== projectId
      || version.revisionId !== revisionId) return;
  const pointId = document.querySelector("#draft-point-id").value.trim();
  const name = document.querySelector("#draft-point-name").value.trim();
  const type = document.querySelector("#draft-point-type").value;
  const unit = document.querySelector("#draft-point-unit").value.trim();
  const bindingId = document.querySelector("#draft-point-binding").value.trim();
  const channelId = document.querySelector("#draft-point-channel").value.trim();
  const ioa = Number(document.querySelector("#draft-point-ioa").value);
  const typeId = Number(document.querySelector("#draft-point-type-id").value);
  const allowed = {single_point: [1, 2, 30], double_point: [3, 4, 31],
    analog: [9, 10, 11, 12, 13, 14, 21, 34, 35, 36]};
  if (![pointId, bindingId, channelId].every(value => pointIdPattern.test(value))
      || !name || name.length > 200 || unit.length > 32
      || !PowerCommCommunicationInputsV1.informationObjectAddress(ioa)
      || !allowed[type]?.includes(typeId)) {
    data.draftPointMessage = "请核对逻辑点、来源通道、IOA 和 TypeId。";
    renderEngineering();
    return;
  }
  const historyPolicy = document.querySelector("#draft-point-history").checked
    ? {schemaVersion: 1, onValueChange: true, onQualityChange: true,
      periodicMillis: null, maximumGapMillis: null, floatDeadband: 0,
      inputSource: document.querySelector("#draft-point-history-source").value === "events"
        ? "events" : "realtime"}
    : null;
  const epoch = state.epoch;
  const serial = ++data.draftPointSerial;
  data.draftPointBusy = true;
  data.draftPointMessage = "正在创建逻辑点草稿…";
  renderEngineering();
  try {
    const response = await fetch(API.draftPoints, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json", "X-CSRF-Token": state.csrfToken},
      body: JSON.stringify({schemaVersion: "1", projectId, revisionId, pointId,
        type, name, unit, expectedRevisionRowVersion: version.rowVersion,
        iec104Inputs: [{bindingId, channelId, ioa, typeId,
          enabled: document.querySelector("#draft-point-enabled").checked}],
        historyPolicy})
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftPointSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftPointVersion = null;
      document.querySelector("#draft-point-version").value = "";
      data.draftPointMessage = response.status === 409
        ? "草稿版本或点位 ID 已变化，请核验点位并重新读取草稿版本。"
        : publicError(payload, "创建结果未知，请按点位 ID 核验。");
      return;
    }
    if (response.status !== 201 || payload.schemaVersion !== "1"
        || payload.projectId !== projectId || payload.revisionId !== revisionId
        || payload.pointId !== pointId || payload.type !== type
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid point creation response");
    data.draftPointVersion = null;
    document.querySelector("#draft-point-version").value = "";
    data.draftChannelVersion = null;
    document.querySelector("#draft-channel-version").value = "";
    document.querySelector("#publication-create-revision").value = revisionId;
    clearPublicationSource();
    data.draftPointMessage = `逻辑点 ${pointId} 已保存；请重新读取草稿版本后生成节点工件。`;
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftPointSerial
        && projectId === data.selectedProjectId) {
      data.draftPointVersion = null;
      document.querySelector("#draft-point-version").value = "";
      data.draftPointMessage = "创建结果未知，请按点位 ID 核验。";
    }
  } finally {
    if (epoch === state.epoch && serial === data.draftPointSerial
        && projectId === data.selectedProjectId) {
      data.draftPointBusy = false;
      renderEngineering();
    }
  }
}

async function findDraftPoint() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#draft-point-revision").value.trim();
  const pointId = document.querySelector("#draft-point-id").value.trim();
  if (!projectId || data.draftPointBusy) return;
  if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(pointId)) {
    data.draftPointMessage = "请填写有效的草稿修订 ID 和点位 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftPointSerial;
  data.draftPointBusy = true;
  data.draftPointMessage = "正在核验点位…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId, pointId});
    const response = await fetch(`${API.draftPoints}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftPointSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftPointMessage = response.status === 404
        ? "未找到该工程修订中的点位；若刚提交结果未知，请稍后再核验。"
        : publicError(payload, "点位核验失败，请重试。");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.pointId !== pointId
        || !Array.isArray(payload.iec104Inputs)
        || !/^[1-9][0-9]*$/.test(payload.rowVersion))
      throw new Error("invalid draft point");
    data.draftPointMessage = `逻辑点 ${pointId} 已存在，当前行版本 ${payload.rowVersion}。`;
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftPointSerial)
      data.draftPointMessage = "点位核验失败，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftPointSerial) {
      data.draftPointBusy = false;
      renderEngineering();
    }
  }
}

async function loadDraftArtifactVersions() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#publication-create-revision").value.trim();
  const nodeId = document.querySelector("#publication-create-node").value.trim();
  if (!projectId || data.loadingDraftArtifact) return;
  if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(nodeId)) {
    data.draftArtifactMessage = "请先填写有效的草稿修订 ID 和节点 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftArtifactSerial;
  data.loadingDraftArtifact = true;
  data.draftArtifact = null;
  document.querySelector("#draft-prepare-revision-version").value = "";
  document.querySelector("#draft-prepare-artifact-version").value = "";
  data.draftArtifactMessage = "正在读取草稿版本…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId, nodeId});
    const response = await fetch(`${API.draftArtifacts}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftArtifactSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftArtifactMessage = response.status === 403
        ? "没有编辑该工程草稿的权限。"
        : response.status === 404 ? "草稿修订不存在。"
          : publicError(payload, "草稿版本读取失败");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.nodeId !== nodeId
        || !/^[1-9][0-9]*$/.test(payload.revisionRowVersion)
        || !/^(0|[1-9][0-9]*)$/.test(payload.artifactRowVersion)
        || typeof payload.artifactCurrent !== "boolean")
      throw new Error("invalid draft artifact versions");
    data.draftArtifact = payload;
    document.querySelector("#draft-prepare-revision-version").value =
      payload.revisionRowVersion;
    document.querySelector("#draft-prepare-artifact-version").value =
      payload.artifactRowVersion;
    data.draftArtifactMessage = payload.artifactCurrent
      ? "节点工件已匹配当前草稿版本，可继续检查发布来源。"
      : "可按当前版本生成节点工件；保存时服务端会再次核对草稿。";
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftArtifactSerial)
      data.draftArtifactMessage = "无法读取草稿版本，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.draftArtifactSerial) {
      data.loadingDraftArtifact = false;
      renderEngineering();
    }
  }
}

async function saveDraftArtifact() {
  const data = state.engineering;
  const source = data.draftArtifact;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#publication-create-revision").value.trim();
  const nodeId = document.querySelector("#publication-create-node").value.trim();
  if (!source || data.savingDraftArtifact || source.projectId !== projectId
      || source.revisionId !== revisionId || source.nodeId !== nodeId) return;
  const epoch = state.epoch;
  const serial = ++data.draftArtifactSerial;
  data.savingDraftArtifact = true;
  data.draftArtifactMessage = "正在生成并保存节点工件…";
  renderEngineering();
  try {
    const response = await fetch(API.draftArtifacts, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json", "X-CSRF-Token": state.csrfToken},
      body: JSON.stringify({schemaVersion: "1", projectId, revisionId, nodeId,
        expectedRevisionRowVersion: source.revisionRowVersion,
        expectedArtifactRowVersion: source.artifactRowVersion})
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftArtifactSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftArtifact = null;
      document.querySelector("#draft-prepare-revision-version").value = "";
      document.querySelector("#draft-prepare-artifact-version").value = "";
      data.draftArtifactMessage = response.status === 409
        ? "草稿或工件版本已变化，请重新读取后再生成。"
        : publicError(payload, "工件生成失败，请重新读取版本确认结果");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.nodeId !== nodeId
        || payload.sourceRowVersion !== source.revisionRowVersion
        || !/^[1-9][0-9]*$/.test(payload.artifactRowVersion))
      throw new Error("invalid saved artifact");
    data.draftArtifact = {...source, artifactRowVersion: payload.artifactRowVersion,
      artifactCurrent: true};
    document.querySelector("#draft-prepare-artifact-version").value =
      payload.artifactRowVersion;
    data.draftArtifactMessage = "节点工件已保存，可检查发布来源并创建待授权任务。";
    data.publicationSource = null;
    data.publicationSourceSerial++;
    document.querySelector("#publication-create-source-version").value = "";
    document.querySelector("#publication-create-artifact-version").value = "";
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftArtifactSerial) {
      data.draftArtifact = null;
      document.querySelector("#draft-prepare-revision-version").value = "";
      document.querySelector("#draft-prepare-artifact-version").value = "";
      data.draftArtifactMessage = "保存结果未知，请重新读取草稿工件版本。";
    }
  } finally {
    if (epoch === state.epoch && serial === data.draftArtifactSerial) {
      data.savingDraftArtifact = false;
      renderEngineering();
    }
  }
}

async function loadPublicationSource() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#publication-create-revision").value.trim();
  const nodeId = document.querySelector("#publication-create-node").value.trim();
  if (!projectId || data.loadingPublicationSource) return;
  if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(nodeId)) {
    data.publicationCreateMessage = "请先输入有效的草稿修订 ID 和节点 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.publicationSourceSerial;
  data.publicationSource = null;
  data.loadingPublicationSource = true;
  data.publicationCreateMessage = "正在核对已保存工件…";
  renderEngineering();
  try {
    const params = new URLSearchParams({projectId, revisionId, nodeId});
    const response = await fetch(`${API.publicationSource}?${params}`, {
      credentials: "same-origin", cache: "no-store"
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.publicationSourceSerial
        || data.selectedProjectId !== projectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.publicationCreateMessage = response.status === 404
        ? "没有找到该节点的已保存工件。"
        : response.status === 409 ? "草稿、工件或工程基线已变化，请重新生成工件。"
          : publicError(payload, "读取发布来源失败");
      return;
    }
    if (payload.schemaVersion !== "1" || payload.projectId !== projectId
        || payload.revisionId !== revisionId || payload.nodeId !== nodeId
        || !/^[1-9][0-9]*$/.test(payload.sourceRowVersion)
        || !/^[1-9][0-9]*$/.test(payload.artifactRowVersion)
        || typeof payload.activationRequired !== "boolean"
        || (payload.activationRequired
          ? payload.expectedActualRevision !== null
          : !pointIdPattern.test(payload.expectedActualRevision)))
      throw new Error("invalid publication source");
    const project = data.projects.find(item => item.projectId === projectId);
    if (!project || payload.activationRequired !== (project.status === "pending_activation"))
      throw new Error("publication source does not match project state");
    data.publicationSource = payload;
    document.querySelector("#publication-create-source-version").value =
      payload.sourceRowVersion;
    document.querySelector("#publication-create-artifact-version").value =
      payload.artifactRowVersion;
    data.publicationCreateMessage = "工件可创建待授权任务；创建时服务端会再次核对版本。";
  } catch (_) {
    if (epoch === state.epoch && serial === data.publicationSourceSerial
        && data.selectedProjectId === projectId)
      data.publicationCreateMessage = "无法读取发布来源，请重试。";
  } finally {
    if (epoch === state.epoch && serial === data.publicationSourceSerial
        && data.selectedProjectId === projectId) {
      data.loadingPublicationSource = false;
      renderEngineering();
    }
  }
}

async function createPublicationTask() {
  const data = state.engineering;
  const project = data.projects.find(item =>
    item.projectId === data.selectedProjectId);
  if (!project || !["active", "pending_activation"].includes(project.status)
      || data.creatingPublication) return;
  const publicationId = document.querySelector("#publication-create-id").value.trim();
  const revisionId = document.querySelector("#publication-create-revision").value.trim();
  const nodeId = document.querySelector("#publication-create-node").value.trim();
  const source = data.publicationSource;
  const sourceRowVersion = source?.sourceRowVersion;
  const artifactRowVersion = source?.artifactRowVersion;
  if (![publicationId, revisionId, nodeId].every(value => pointIdPattern.test(value))
      || !source || source.projectId !== project.projectId
      || source.revisionId !== revisionId || source.nodeId !== nodeId
      || source.activationRequired !== (project.status === "pending_activation")) {
    data.publicationCreateMessage = "请核对 ID，并重新检查当前草稿工件。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const projectId = project.projectId;
  const serial = ++data.publicationCreateSerial;
  data.creatingPublication = true;
  data.publicationCreateMessage = "正在创建待授权任务…";
  renderEngineering();
  try {
    const response = await fetch(source.activationRequired
      ? API.activationTasks : API.publicationTasks, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: { "Content-Type": "application/json", "X-CSRF-Token": state.csrfToken },
      body: JSON.stringify({ schemaVersion: "1", publicationId, projectId,
        revisionId, nodeId, sourceRowVersion, artifactRowVersion,
        expectedActualRevision: source.expectedActualRevision })
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.publicationCreateSerial
        || data.selectedProjectId !== projectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.publicationCreateMessage = response.status === 409
        ? "草稿、工件或已发布版本已变化，请重新核对来源后再创建。"
        : publicError(payload, "创建失败，请按任务 ID 查询后再重试");
      data.publicationSource = null;
      return;
    }
    if (response.status !== 201 || payload.schemaVersion !== "1"
        || payload.projectId !== projectId
        || payload.publicationId !== publicationId
        || payload.revisionId !== revisionId || payload.nodeId !== nodeId
        || payload.status !== "pending_authorization")
      throw new Error("invalid publication creation response");
    data.publication = payload;
    data.publicationSource = null;
    data.publicationCreateMessage = source.activationRequired
      ? "激活任务已保存，尚未向节点派发。请核对任务状态后显式派发。"
      : "任务已保存，尚未向节点派发。请核对任务状态后显式派发。";
    document.querySelector("#publication-task-id").value = publicationId;
  } catch (_) {
    if (epoch === state.epoch && serial === data.publicationCreateSerial
        && data.selectedProjectId === projectId) {
      data.publicationSource = null;
      data.publicationCreateMessage = "创建结果未知，请按任务 ID 查询后再重试。";
    }
  } finally {
    if (epoch === state.epoch && serial === data.publicationCreateSerial
        && data.selectedProjectId === projectId) {
      data.creatingPublication = false;
      if (!data.publicationSource) {
        document.querySelector("#publication-create-source-version").value = "";
        document.querySelector("#publication-create-artifact-version").value = "";
      }
      renderEngineering();
    }
  }
}

async function dispatchPublicationTask() {
  const data = state.engineering;
  const task = data.publication;
  if (!task || !["pending_authorization", "actual_unknown"].includes(task.status)
      || data.dispatchingPublication || data.loadingPublication
      || task.projectId !== data.selectedProjectId) return;
  const epoch = state.epoch;
  data.dispatchingPublication = true;
  const reconcile = task.status === "actual_unknown";
  data.publicationMessage = reconcile ? "正在受理只读核查…" : "正在受理派发…";
  renderEngineering();
  try {
    const response = await fetch(reconcile ? API.publicationReconcile : API.publicationDispatch, {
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
    data.publicationMessage = reconcile ? "已受理核查；请查询持久状态确认结果"
      : "已受理派发；请查询持久状态确认结果";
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
  const container = document.querySelector("#ops-history-chart");
  container.replaceChildren();
  const model = historyPlotModel(samples);
  container.hidden = !model;
  document.querySelector("#ops-history-legend").hidden = !model;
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
  const container = document.querySelector("#ops-trend-chart");
  container.replaceChildren();
  const model = trendPlotModel(series, range);
  container.hidden = !model;
  document.querySelector("#ops-trend-legend").hidden = !model;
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
  const ops = state.ops;
  document.querySelector("#ops-history").hidden = !ops.active;
  document.querySelector("#ops-history-load").disabled = !ops.active || ops.historyLoading;
  document.querySelector("#ops-history-source").disabled = ops.historyLoading;
  const next = document.querySelector("#ops-history-next");
  next.hidden = !ops.active || !ops.historyNextAfter;
  next.disabled = ops.historyLoading;
  document.querySelector("#ops-history-message").textContent = ops.historyMessage;
  const body = document.querySelector("#ops-history-rows");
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
  const ops = state.ops;
  document.querySelector("#ops-trend").hidden = !ops.active;
  document.querySelector("#ops-trend-load").disabled = !ops.active || ops.trendLoading;
  document.querySelector("#ops-trend-sampling").disabled = !ops.active || ops.trendLoading;
  document.querySelector("#ops-trend-message").textContent = ops.trendMessage;
  const body = document.querySelector("#ops-trend-rows");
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
  const pointIds = document.querySelector("#ops-trend-points").value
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
  const hours = Number(document.querySelector("#ops-history-window").value);
  if (hours !== 1 && hours !== 24) return;
  const sampling = document.querySelector("#ops-trend-sampling").value;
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
    ops.historyInputSource = document.querySelector("#ops-history-source").value === "events"
      ? "events" : "realtime";
    const hours = Number(document.querySelector("#ops-history-window").value);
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
    if (opsIsActive(generation)) ops.historyMessage = "历史查询失败，请稍后重试。";
  } finally {
    if (opsIsActive(generation)) {
      ops.historyLoading = false;
      renderOpsHistory();
    }
  }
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
  document.querySelector("#ops-trend-points").value = key.pointId;
  renderOpsHistory();
  renderOpsTrend();
  opsMessage("正在读取最新状态…");
  void syncOpsPoint(state.ops.generation);
});

document.querySelector("#ops-history-load").addEventListener("click", () => {
  void loadOpsHistory();
});

document.querySelector("#ops-history-source").addEventListener("change", () => {
  state.ops.historyNextAfter = null;
  state.ops.historySamples = [];
  state.ops.historyMessage = "记录来源已切换，请查询历史。";
  renderOpsHistory();
});

document.querySelector("#ops-history-next").addEventListener("click", () => {
  void loadOpsHistory(true);
});

document.querySelector("#ops-trend-form").addEventListener("submit", event => {
  event.preventDefault();
  void loadOpsTrend();
});

document.querySelector("#project-select").addEventListener("change", event => {
  state.engineering.selectedProjectId = event.currentTarget.value;
  state.engineering.users = [];
  state.engineering.userCursor = null;
  state.engineering.publication = null;
  state.engineering.publicationMessage = "";
  state.engineering.publicationCreateMessage = "";
  state.engineering.publicationLookupSerial++;
  state.engineering.loadingPublication = false;
  state.engineering.publicationCreateSerial++;
  state.engineering.creatingPublication = false;
  state.engineering.publicationSourceSerial++;
  state.engineering.loadingPublicationSource = false;
  state.engineering.publicationSource = null;
  state.engineering.draftArtifactSerial++;
  state.engineering.draftArtifact = null;
  state.engineering.loadingDraftArtifact = false;
  state.engineering.savingDraftArtifact = false;
  state.engineering.draftArtifactMessage = "";
  state.engineering.draftCreateSerial++;
  state.engineering.creatingDraft = false;
  state.engineering.draftCreateMessage = "";
  state.engineering.draftChannelSerial++;
  state.engineering.draftChannelVersion = null;
  state.engineering.draftChannelBusy = false;
  state.engineering.draftChannelMessage = "";
  document.querySelector("#draft-channel-version").value = "";
  state.engineering.draftPointSerial++;
  state.engineering.draftPointVersion = null;
  state.engineering.draftPointBusy = false;
  state.engineering.draftPointMessage = "";
  document.querySelector("#draft-point-version").value = "";
  document.querySelector("#draft-prepare-revision-version").value = "";
  document.querySelector("#draft-prepare-artifact-version").value = "";
  document.querySelector("#publication-create-source-version").value = "";
  document.querySelector("#publication-create-artifact-version").value = "";
  renderEngineering();
  void loadUsers(false);
});
document.querySelector("#publication-task-form").addEventListener("submit", event => {
  event.preventDefault();
  void loadPublicationTask();
});
document.querySelector("#publication-create-form").addEventListener("submit", event => {
  event.preventDefault();
  void createPublicationTask();
});
document.querySelector("#draft-create-form").addEventListener("submit", event => {
  event.preventDefault();
  void createDraftRevision();
});
document.querySelector("#draft-find-button").addEventListener("click", () =>
  void findDraftRevision());
document.querySelector("#draft-channel-revision").addEventListener(
  "input", invalidateDraftChannelVersion);
document.querySelector("#draft-channel-check").addEventListener("click", () =>
  void checkDraftChannelRevision());
document.querySelector("#draft-channel-form").addEventListener("submit", event => {
  event.preventDefault();
  void createDraftChannel();
});
document.querySelector("#draft-channel-find").addEventListener("click", () =>
  void findDraftChannel());
document.querySelector("#draft-point-revision").addEventListener(
  "input", invalidateDraftPointVersion);
document.querySelector("#draft-point-check").addEventListener("click", () =>
  void checkDraftPointRevision());
document.querySelector("#draft-point-type").addEventListener("change", event => {
  document.querySelector("#draft-point-type-id").value =
    {single_point: "1", double_point: "3", analog: "13"}[event.currentTarget.value] || "1";
});
document.querySelector("#draft-point-form").addEventListener("submit", event => {
  event.preventDefault();
  void createDraftPoint();
});
document.querySelector("#draft-point-find").addEventListener("click", () =>
  void findDraftPoint());
document.querySelector("#publication-source-button").addEventListener("click", () =>
  void loadPublicationSource());
document.querySelector("#draft-prepare-check").addEventListener("click", () =>
  void loadDraftArtifactVersions());
document.querySelector("#draft-prepare-save").addEventListener("click", () =>
  void saveDraftArtifact());
document.querySelector("#publication-create-revision").addEventListener("input", clearPublicationSource);
document.querySelector("#publication-create-node").addEventListener("input", clearPublicationSource);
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
