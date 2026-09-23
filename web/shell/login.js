"use strict";

const API = Object.freeze({
  login: "/api/v1/auth/login",
  me: "/api/v1/auth/me",
  logout: "/api/v1/auth/logout",
  password: "/api/v1/auth/password",
  projects: "/api/v1/projects",
  users: "/api/v1/iam/users"
});

function emptyEngineering() {
  return { projects: [], projectCursor: null, selectedProjectId: "",
    users: [], userCursor: null, loaded: false,
    loadingProjects: false, loadingUsers: false, message: "" };
}

const state = { session: null, csrfToken: "", engineering: emptyEngineering(), epoch: 0 };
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
  state.session = payload;
  state.csrfToken = typeof payload.csrfToken === "string" ? payload.csrfToken : "";
  state.engineering = emptyEngineering();
  state.epoch += 1;
}

function expireSession() {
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
    if (!projects.some(item => item.projectId === data.selectedProjectId))
      data.selectedProjectId = projects.length ? projects[0].projectId : "";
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

function renderRoute() {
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
    document.querySelector("#workspace-placeholder").hidden = engineering;
    document.querySelector("#engineering-panel").hidden = !engineering;
    if (engineering) {
      renderEngineering();
      if (!state.engineering.loaded && !state.engineering.loadingProjects)
        void loadProjects(false);
    }
    return;
  }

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

document.querySelector("#project-select").addEventListener("change", event => {
  state.engineering.selectedProjectId = event.currentTarget.value;
  state.engineering.users = [];
  state.engineering.userCursor = null;
  renderEngineering();
  void loadUsers(false);
});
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
