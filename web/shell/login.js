"use strict";

const API = Object.freeze({
  login: "/api/v1/auth/login",
  me: "/api/v1/auth/me",
  logout: "/api/v1/auth/logout",
  password: "/api/v1/auth/password"
});

const state = { session: null, csrfToken: "" };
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
    state.session = null;
    state.csrfToken = "";
    navigate("/login", true);
  }
});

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
        state.session = null;
        state.csrfToken = "";
        navigate("/login", true);
      }
      return;
    }
    state.session = null;
    state.csrfToken = "";
    navigate("/login", true);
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
