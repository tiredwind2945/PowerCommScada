"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const source = fs.readFileSync(path.join(__dirname, "../../web/shared/communication-inputs/browser.js"), "utf8")
  + "\n" + fs.readFileSync(path.join(__dirname, "../../web/shell/login.js"), "utf8");
const markup = fs.readFileSync(path.join(__dirname, "../../web/shell/index.html"), "utf8");
const tick = () => new Promise(resolve => setImmediate(resolve));

class Element {
  constructor(tagName = "div") {
    this.tagName = tagName.toUpperCase();
    this.children = [];
    this.attributes = new Map();
    this.listeners = new Map();
    this.hidden = false;
    this.disabled = false;
    this.checked = false;
    this.value = "";
    this._text = "";
    this.classList = {toggle() {}};
  }
  set textContent(value) { this._text = String(value); this.children = []; }
  get textContent() { return this._text + this.children.map(child => child.textContent).join(""); }
  set innerHTML(_) { throw Error("Use DOM text nodes for workspace data"); }
  setAttribute(name, value) { this.attributes.set(name, String(value)); }
  getAttribute(name) { return this.attributes.get(name) ?? null; }
  append(...children) { this.children.push(...children); }
  replaceChildren(...children) { this._text = ""; this.children = [...children]; }
  querySelector(tagName) {
    const matching = this.children.find(child => child.tagName === tagName.toUpperCase());
    if (matching) return matching;
    const child = new Element(tagName);
    this.append(child);
    return child;
  }
  addEventListener(type, listener) { this.listeners.set(type, listener); }
  async trigger(type) {
    const event = {currentTarget: this, defaultPrevented: false,
      preventDefault() { this.defaultPrevented = true; }};
    await this.listeners.get(type)?.(event);
    return event;
  }
  focus() {}
}

async function harness({restored = null, pathname = "/login"} = {}) {
  const elements = new Map();
  const requests = [];
  const history = [];
  const timers = [];
  const listeners = new Map();
  let loginSession = restored;
  const element = selector => {
    if (!elements.has(selector)) {
      const tag = selector === "body" ? "body" : "div";
      const node = new Element(tag);
      if (selector.startsWith("#")) {
        const opening = markup.match(new RegExp(`<[^>]+id="${selector.slice(1)}"[^>]*>`));
        assert.ok(opening, `Missing shell element ${selector}`);
        node.hidden = /\shidden(?:\s|>)/.test(opening[0]);
      }
      elements.set(selector, node);
    }
    return elements.get(selector);
  };
  const window = {
    location: {pathname, href: `http://127.0.0.1:8080${pathname}?next=/engineering`},
    history: {
      replaceState(_, __, route) { window.location.pathname = route; history.push({type: "replace", route}); },
      pushState(_, __, route) { window.location.pathname = route; history.push({type: "push", route}); }
    },
    addEventListener(type, listener) { listeners.set(type, listener); },
    setTimeout(listener) { timers.push(listener); return timers.length; },
    clearTimeout() {},
    localStorage: {getItem() { return "/engineering"; }}
  };
  const context = vm.createContext({window, URL, URLSearchParams,
    document: {querySelector: element, createElement: tag => new Element(tag)},
    fetch: async (url, options = {}) => {
      requests.push({url, options});
      if (url === "/api/v1/auth/me") return {ok: Boolean(restored), status: restored ? 200 : 401,
        json: async () => restored || {code: "AUTHENTICATION_REQUIRED"}};
      if (url === "/api/v1/auth/login") return {ok: true, status: 200, json: async () => loginSession};
      if (url === "/api/v1/auth/logout") return {ok: true, status: 200, json: async () => ({})};
      if (url.startsWith("/api/v1/projects?")) return {ok: true, status: 200,
        json: async () => ({schemaVersion: "1", projects: [], nextAfterProjectId: null})};
      throw Error(`Unexpected home request: ${url}`);
    }
  });
  vm.runInContext(source, context);
  await tick();
  return {element, window, requests, history,
    evaluate(code) { return vm.runInContext(code, context); },
    async login(session, oldPath = null) {
      loginSession = session;
      if (oldPath) window.location.pathname = oldPath;
      element("#username").value = "test-user";
      element("#password").value = "isolated-test-password";
      await element("#login-form").trigger("submit");
      await tick();
      assert.equal(element("#login-button").disabled, false);
      assert.equal(element("#password").value, "");
    },
    async popstate(route) { window.location.pathname = route; listeners.get("popstate")?.(); await tick(); }
  };
}

const workspace = (id, name = id) => ({id, name, entryPath: `/${id}`});
const session = (items, user = {displayName: "调度员", username: "operator"}) =>
  ({csrfToken: "test-csrf", user, availableWorkspaces: items});

function assertEmptyHome(app) {
  assert.equal(app.window.location.pathname, "/workspaces");
  assert.equal(app.element("body").getAttribute("data-view"), "workspaces");
  assert.equal(app.element("#login-view").hidden, true);
  assert.equal(app.element("#shell-view").hidden, false);
  assert.equal(app.element("#empty-workspaces").hidden, false);
  assert.equal(app.element("#workspace-list").hidden, true);
  assert.equal(app.element("#workspace-list").children.length, 0);
  assert.equal(app.element("#workspace-list").getAttribute("data-count"), "0");
  assert.equal(app.element("#workspace-panel").hidden, true);
  assert.equal(app.element("#workspace-note").hidden, true);
  assert.equal(app.element("#home-context-status").textContent, "0 个工作区");
}

(async () => {
  // Every context is a fresh DOM and VM: no retained card or route can supply an
  // authorization decision to another session.
  const zero = await harness();
  await zero.login(session([]));
  assertEmptyHome(zero);
  const restoredZero = await harness({restored: session([]), pathname: "/engineering"});
  assertEmptyHome(restoredZero);

  for (const id of ["ops", "engineering", "diagnostics"]) {
    const only = workspace(id, `授权的${id}工作区`);
    const single = await harness();
    await single.login(session([only]), "/ops");
    assert.equal(single.window.location.pathname, only.entryPath);
    assert.equal(single.element("body").getAttribute("data-view"), "workspace");
    assert.equal(single.element("#workspace-title").textContent, only.name);
    assert.equal(single.element("#workspace-list").hidden, true);
    assert.equal(single.element("#workspace-panel").hidden, false);
    assert.equal(single.element("#home-context").hidden, true);
    await single.element("#back-to-workspaces").trigger("click");
    assert.equal(single.window.location.pathname, only.entryPath);
    await single.popstate("/workspaces");
    assert.equal(single.window.location.pathname, only.entryPath);
    const restoredSingle = await harness({restored: session([only]), pathname: "/workspaces"});
    assert.equal(restoredSingle.window.location.pathname, only.entryPath);
  }

  const granted = [workspace("ops", "值班运行"), workspace("engineering", "工程设置"), workspace("diagnostics", "通信排障")];
  const multiple = await harness();
  await multiple.login(session(granted), "/engineering");
  assert.equal(multiple.window.location.pathname, "/workspaces");
  assert.equal(multiple.element("body").getAttribute("data-view"), "workspaces");
  assert.equal(multiple.element("#workspace-list").hidden, false);
  assert.equal(multiple.element("#empty-workspaces").hidden, true);
  assert.equal(multiple.element("#workspace-note").hidden, false);
  assert.equal(multiple.element("#home-context").hidden, false);
  assert.equal(multiple.element("#home-context-status").textContent, "3 个工作区");
  assert.equal(multiple.element("#session-user-name").textContent, "调度员");
  assert.equal(multiple.element("#header-session").hidden, false);
  assert.equal(multiple.element("#workspace-list").getAttribute("data-count"), "3");
  assert.equal(multiple.element("#workspace-list").children.length, 3);
  assert.ok(multiple.requests.every(request => request.url.startsWith("/api/v1/auth/")));
  assert.equal(multiple.evaluate("state.engineering.selectedProjectId"), "");
  assert.equal(multiple.evaluate("state.engineering.projects.length"), 0);
  for (let index = 0; index < granted.length; ++index) {
    const card = multiple.element("#workspace-list").children[index];
    assert.equal(card.tagName, "A");
    assert.equal(card.href, granted[index].entryPath);
    assert.equal(card.className, "workspace-card");
    assert.equal(card.children[1].children[0].tagName, "H2");
    assert.equal(card.children[1].children[0].textContent, granted[index].name);
    assert.equal(card.children[2].children[0].textContent, `进入${granted[index].name}`);
    assert.equal(card.children[0].getAttribute("aria-hidden"), "true");
  }
  const diagnosticCard = multiple.element("#workspace-list").children[2];
  assert.equal((await diagnosticCard.trigger("click")).defaultPrevented, true);
  assert.equal(multiple.window.location.pathname, "/diagnostics");
  assert.equal(multiple.element("#workspace-title").textContent, "通信排障");
  await multiple.element("#back-to-workspaces").trigger("click");
  assert.equal(multiple.window.location.pathname, "/workspaces");
  assert.equal(multiple.element("#workspace-list").children.length, 3);
  await multiple.element("#logout-button").trigger("click");
  assert.equal(multiple.element("#header-session").hidden, true);
  // Logging in again starts at selection even with a previous authorized path.
  await multiple.login(session(granted), "/diagnostics");
  assert.equal(multiple.window.location.pathname, "/workspaces");
  await multiple.element("#logout-button").trigger("click");
  await multiple.login(session([]));
  assertEmptyHome(multiple);
  const restoredMultiple = await harness({restored: session(granted), pathname: "/login"});
  assert.equal(restoredMultiple.window.location.pathname, "/workspaces");

  const invalid = [null, {}, {id: "engineering", name: "未授权工程", entryPath: "https://example.invalid/engineering"},
    {id: "engineering", entryPath: "//example.invalid/engineering"},
    {id: "engineering", entryPath: "/engineering?override=true"},
    {id: "engineering", entryPath: "/engineering#settings"},
    {id: "engineering", entryPath: "/engineering/"},
    {id: "engineering", entryPath: "/unknown"},
    {id: "engineering", entryPath: "/password"},
    {id: "engineering", entryPath: 42}];
  const filtered = await harness({restored: session([workspace("ops", "<img src=x>运行"),
    ...invalid, workspace("diagnostics", "维护台")]), pathname: "/workspaces"});
  const cards = filtered.element("#workspace-list").children;
  assert.equal(cards.length, 2);
  assert.deepEqual(cards.map(card => card.href), ["/ops", "/diagnostics"]);
  assert.equal(cards[0].children[1].children[0].textContent, "<img src=x>运行");
  assert.equal(cards[0].children[1].children[0].children.length, 0);
  assert.equal(filtered.element("#workspace-note").hidden, true);
  assert.equal(filtered.element("#home-context-status").textContent, "2 个工作区");
  const noValidItems = await harness({restored: session(invalid), pathname: "/workspaces"});
  assertEmptyHome(noValidItems);
  const invalidCollection = await harness({restored: session({ops: workspace("ops")}), pathname: "/workspaces"});
  assertEmptyHome(invalidCollection);

  for (const [user, expected] of [[{displayName: "显示名称", username: "account"}, "显示名称"],
    [{displayName: "", username: "account"}, "account"], [{username: "username-only"}, "username-only"],
    [{}, "用户"], [undefined, "用户"]]) {
    const payload = session([workspace("ops"), workspace("diagnostics")], user);
    if (user === undefined) delete payload.user;
    const app = await harness({restored: payload, pathname: "/workspaces"});
    assert.equal(app.element("#session-user-name").textContent, expected);
    assert.equal(app.element("#home-context-status").textContent, "2 个工作区");
  }

  const homeMarkup = markup.slice(markup.indexOf('<div id="home-context"'), markup.indexOf('<div class="shell-topline"'));
  assert.match(homeMarkup, /当前系统/);
  assert.match(homeMarkup, /PowerCommSCADA/);
  assert.doesNotMatch(homeMarkup, /示例工程|默认工程|在线节点|运行正常|已连接/);
  assert.match(homeMarkup, /id="home-context-status"[^>]*><\/span>/);
  console.log("workspace home: OK (zero/single/multiple routing, dynamic cards, context and account)");
})().catch(error => { console.error(error); process.exitCode = 1; });
