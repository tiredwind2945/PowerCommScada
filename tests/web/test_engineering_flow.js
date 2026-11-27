"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const {pathToFileURL} = require("node:url");

const markup = fs.readFileSync(path.join(__dirname, "../../web/hosts/scada/workspace.html"), "utf8");
const {controllerSource, initialController} = require("./scada_controller_harness.js");
const source = controllerSource();
const clone = value => JSON.parse(JSON.stringify(value));
const tick = () => new Promise(resolve => setImmediate(resolve));
const flush = async () => {for (let count = 0; count < 10; ++count) await tick();};
const deferred = () => {let resolve; const promise = new Promise(done => {resolve = done;}); return {promise, resolve};};

class Element {
  constructor(tag = "div") {
    this.tagName = tag.toUpperCase(); this.children = []; this.attributes = new Map(); this.listeners = new Map();
    this.hidden = false; this.disabled = false; this.checked = false; this.open = false; this.value = ""; this._text = ""; this.dataset = {};
    this.classList = {toggle() {}, add() {}, remove() {}};
  }
  set textContent(value) {this._text = String(value); this.children = [];}
  get textContent() {return this._text + this.children.map(child => typeof child === "string" ? child : child.textContent).join("");}
  set innerHTML(_) {throw Error("Engineering workflow must render untrusted data with DOM text nodes");}
  setAttribute(name, value) {this.attributes.set(name, String(value));}
  getAttribute(name) {return this.attributes.get(name) ?? null;}
  removeAttribute(name) {this.attributes.delete(name);}
  append(...children) {this.children.push(...children); for (const child of children) if (typeof child === "object") child.parentNode=this;}
  prepend(...children) {this.children.unshift(...children); for (const child of children) if (typeof child === "object") child.parentNode=this;}
  before(child) {if(this.parentNode)this.parentNode.insertBefore(child,this);}
  after(child) {if(this.parentNode)this.parentNode.append(child);}
  insertBefore(child, before) {const index=this.children.indexOf(before); if(index<0)this.append(child);else{this.children.splice(index,0,child);child.parentNode=this;}}
  replaceChildren(...children) {this._text = ""; this.children = [...children];}
  querySelector(tag) {let child = this.children.find(node => node.tagName === tag.toUpperCase()); if (!child) {child = new Element(tag); this.append(child);} return child;}
  addEventListener(type, callback) {this.listeners.set(type, callback);}
  trigger(type) {if (!this.disabled) this.listeners.get(type)?.({preventDefault() {}, currentTarget: this});}
  // A queued event can reach a handler after the control has become disabled.
  fire(type) {this.listeners.get(type)?.({preventDefault() {}, currentTarget: this});}
  dispatchEvent(event) {this.listeners.get(event.type)?.({preventDefault(){},currentTarget:this});}
  focus() {}
  scrollIntoView() {}
}

function savedDraft(revisionId, revisionNumber = "2") {
  return {schemaVersion: "1", projectId: "project-1", revisionId, basedOnRevisionId: "live-1",
    revisionNumber, rowVersion: "9007199254740993", status: "draft", changeNote: "配置修改",
    updatedAtUtc: "2026-10-12T02:00:00.000Z"};
}

function pendingTask(publicationId, revisionId) {
  return {schemaVersion: "1", projectId: "project-1", publicationId, revisionId, nodeId: "node-1",
    expectedActualRevision: "live-1", status: "pending_authorization", updatedAt: "2026-10-12T02:01:00.000Z"};
}

async function harness(createEngineeringWorkflow, {drafts = [], createStatus = 201,
  deferArtifact = false, taskStatuses = ["activating", "completed"], dispatchStatus = 202,
  taskCreateStatus = 201, taskQueryFailures = 0, seededTasks = [], unsettledTask = null, artifactUnsettled = false,
  restoredTask = null, restoredStatuses = ["pending_authorization"], deferRestoration = false,
  deferDraftCreation = false, autoStartEditing = true,
  channels = [{channelId: "channel-1", nodeId: "node-1", protocolId: "iec104", enabled: true}]} = {}) {
  const elements = new Map(), requests = [], timers = new Map(), tasks = new Map();
  const draftsById = new Map(drafts.map(draft => [draft.revisionId, clone(draft)]));
  const project = {projectId: "project-1", name: "工程一", status: "active", activeRevisionId: "live-1", rowVersion: "9007199254740993"};
  const otherProject = {projectId: "project-2", name: "工程二", status: "active", activeRevisionId: "live-other", rowVersion: "1"};
  const artifactWait = deferred();
  const restorationWait = deferred(), draftCreationWait = deferred();
  const sessionStorage = new Map();
  for (const task of seededTasks) tasks.set(task.publicationId, clone(task));
  if (unsettledTask) tasks.set(unsettledTask.publicationId, clone(unsettledTask));
  if (restoredTask) {
    tasks.set(restoredTask.publicationId, clone(restoredTask));
    sessionStorage.set("powercomm-publication:engineer-1:project-1", JSON.stringify({
      publicationId: restoredTask.publicationId, revisionId: restoredTask.revisionId, nodeId: restoredTask.nodeId,
      dispatchAttempted: restoredTask.dispatchAttempted === true}));
  }
  let acquisitionContext, setupContext, nextTimer = 1, nextUuid = 1, queryIndex = 0, restoreIndex = 0;
  const element = selector => {
    if (selector.includes(" ") && selector.startsWith("#")) {const [parent, child] = selector.split(" ");return element(parent).querySelector(child);}
    if (!elements.has(selector)) {
      const node = new Element(selector === "body" ? "body" : "div");
      if (selector.startsWith("#")) {
        const opening = markup.match(new RegExp(`<[^>]+id="${selector.slice(1)}"[^>]*>`));
        assert.ok(opening, `Missing workflow DOM element ${selector}`);
        node.hidden = /\shidden(?:\s|>)/.test(opening[0]);
        node.disabled = /\sdisabled(?:\s|>)/.test(opening[0]);
      }
      elements.set(selector, node);
    }
    return elements.get(selector);
  };
  const response = (status, body) => {const payload = clone(body); return {ok: status >= 200 && status < 300, status, json: async () => clone(payload)};};
  const fetchImpl = async (url, options = {}) => {
    const parsed = new URL(url, "http://127.0.0.1:8080"), route = parsed.pathname, query = parsed.searchParams;
    const body = options.body ? JSON.parse(options.body) : null;
    requests.push({url, route, query, options, body});
    if (route === "/api/v1/auth/me") return response(200, {csrfToken: "test-csrf", user: {displayName: "工程师", ...(restoredTask ? {userId: "engineer-1"} : {})},
      availableWorkspaces: [{id: "engineering", name: "工程配置", entryPath: "/engineering"}]});
    if (route === "/api/v1/projects") return response(200, {schemaVersion: "1", projects: [project, otherProject], nextAfterProjectId: null});
    if (route === "/api/v1/iam/users") return response(200, {schemaVersion: "1", projectId: query.get("projectId"), users: [], nextAfterUserId: null});
    if (route === "/api/v1/draft-revisions/list") {
      assert.equal(query.get("projectId"), "project-1");
      return response(200, {schemaVersion: "1", projectId: project.projectId, activeRevisionId: project.activeRevisionId,
        projectRowVersion: project.rowVersion,
        drafts: [...draftsById.values()].filter(draft => draft.basedOnRevisionId === project.activeRevisionId)
          .sort((left, right) => BigInt(left.revisionNumber) > BigInt(right.revisionNumber) ? -1 : 1), nextBeforeRevisionNumber: null});
    }
    if (route === "/api/v1/draft-revisions" && options.method === "POST") {
      assert.equal(body.expectedActiveRevisionId, project.activeRevisionId);
      assert.equal(body.expectedProjectRowVersion, project.rowVersion, "creation keeps the full decimal CAS baseline");
      const draft = {...savedDraft(body.revisionId), basedOnRevisionId: project.activeRevisionId, rowVersion: "1"};
      draftsById.set(draft.revisionId, draft); project.rowVersion = String(BigInt(project.rowVersion) + 1n);
      if (deferDraftCreation) await draftCreationWait.promise;
      return createStatus === 201 ? response(201, draft) : response(createStatus, {code: "DRAFT_RESULT_UNKNOWN"});
    }
    if (route === "/api/v1/draft-revisions") {
      const draft = draftsById.get(query.get("revisionId"));
      return draft ? response(200, draft) : response(404, {code: "DRAFT_NOT_FOUND"});
    }
    const revisionId = body?.revisionId || query.get("revisionId");
    const nodeId = body?.nodeId || query.get("nodeId") || "node-1";
    const draft = draftsById.get(revisionId);
    if (route === "/api/v1/draft-channels/list") return response(200, {schemaVersion: "1", projectId: project.projectId,
      revisionId, revisionRowVersion: draft.rowVersion, nextAfterChannelId: null,
      channels});
    if (route === "/api/v1/draft-artifacts" && options.method !== "POST") {
      if (deferArtifact) await artifactWait.promise;
      return response(200, {schemaVersion: "1", projectId: project.projectId, revisionId, nodeId,
        revisionRowVersion: draft.rowVersion, artifactRowVersion: "0", artifactCurrent: false});
    }
    if (route === "/api/v1/draft-artifacts" && artifactUnsettled && unsettledTask)
      return response(409, {code:"NODE_ARTIFACT_PUBLICATION_UNSETTLED", relatedPublicationId:unsettledTask.publicationId});
    if (route === "/api/v1/draft-artifacts") return response(201, {schemaVersion: "1", projectId: project.projectId,
      revisionId, nodeId: body.nodeId, sourceRowVersion: body.expectedRevisionRowVersion, artifactRowVersion: "2"});
    if (route === "/api/v1/publication-sources") return response(200, {schemaVersion: "1", projectId: project.projectId,
      revisionId, nodeId, sourceRowVersion: draft.rowVersion, artifactRowVersion: "2",
      expectedActualRevision: project.activeRevisionId, activationRequired: false});
    if (["/api/v1/publication-tasks", "/api/v1/activation-tasks"].includes(route) && options.method === "POST") {
      if (unsettledTask) return response(409, {code:"PUBLICATION_UNSETTLED_TASK", relatedPublicationId:unsettledTask.publicationId});
      const task = {...body, status: "pending_authorization", updatedAt: "2026-10-12T02:01:00.000Z"};
      tasks.set(task.publicationId, task);
      return taskCreateStatus === 201 ? response(201, task) : response(taskCreateStatus, {code: "PUBLICATION_RESULT_UNKNOWN"});
    }
    if (route === "/api/v1/publication-tasks/dispatch") return dispatchStatus === 202
      ? response(202, {schemaVersion: "1", projectId: project.projectId, accepted: true, publicationId: body.publicationId})
      : response(dispatchStatus, {code: "PUBLICATION_RESULT_UNKNOWN"});
    if (route === "/api/v1/publication-tasks/reconcile") return response(202, {schemaVersion: "1", projectId: project.projectId,
      accepted: true, publicationId: body.publicationId});
    if (route === "/api/v1/publication-tasks") {
      const task = tasks.get(query.get("publicationId")); assert.ok(task, "query addresses an existing generated task");
      if (unsettledTask?.publicationId === task.publicationId) {
        if (taskQueryFailures-- > 0) return response(503, {code:"PUBLICATION_STATUS_UNAVAILABLE"});
        return response(200, task);
      }
      if (restoredTask?.publicationId === task.publicationId) {
        const index = restoreIndex++;
        const status = restoredStatuses[Math.min(index, restoredStatuses.length - 1)];
        if (deferRestoration) await restorationWait.promise;
        if (status === "completed" && !deferRestoration) {
          project.activeRevisionId = task.revisionId; project.rowVersion = String(BigInt(project.rowVersion) + 1n);
        }
        return response(200, {...task, status, updatedAt: "2026-10-12T02:02:00.000Z"});
      }
      if (taskQueryFailures-- > 0) return response(503, {code: "PUBLICATION_STATUS_UNAVAILABLE"});
      const status = taskStatuses[Math.min(queryIndex++, taskStatuses.length - 1)];
      if (status === "completed") {project.activeRevisionId = task.revisionId; project.rowVersion = String(BigInt(project.rowVersion) + 1n);}
      return response(200, {...task, status, updatedAt: "2026-10-12T02:02:00.000Z"});
    }
    throw Error(`Unexpected workflow request ${options.method || "GET"} ${url}`);
  };
  const window = {
    requestAnimationFrame(callback) {callback();},
    businessViews: {createEngineeringWorkflow, reset() {}, updateAcquisition(context) {acquisitionContext = context;}, updateProjectSetup(context) {setupContext = context;}},
    location: {pathname: "/engineering", href: "http://127.0.0.1:8080/engineering"},
    history: {replaceState(_, __, route) {window.location.pathname = route;}, pushState(_, __, route) {window.location.pathname = route;}},
    crypto: {randomUUID() {return `00000000-0000-4000-8000-${String(nextUuid++).padStart(12, "0")}`;}},
    sessionStorage: {getItem(key) {return sessionStorage.get(key) ?? null;}, setItem(key, value) {sessionStorage.set(key, value);}, removeItem(key) {sessionStorage.delete(key);}},
    addEventListener() {},
    setTimeout(callback, milliseconds) {const id = nextTimer++; timers.set(id, {callback, milliseconds}); return id;},
    clearTimeout(id) {timers.delete(id);}
  };
  const context = vm.createContext({window, URL, URLSearchParams, AbortController, AbortSignal, structuredClone,Event,queueMicrotask,
    addEventListener() {}, removeEventListener() {},
    crypto: window.crypto, fetch: fetchImpl, setTimeout: window.setTimeout, clearTimeout: window.clearTimeout,
    document: {querySelector: element, createElement: tag => new Element(tag), createTextNode: text => String(text)}});
  const session = {csrfToken:"test-csrf", user:{displayName:"工程师", ...(restoredTask?{userId:"engineer-1"}:{})}, availableWorkspaces:[{id:"engineering",name:"工程配置",entryPath:"/engineering"}]};
  context.controllerInitial = initialController({element, session, window, views:window.businessViews});
  vm.runInContext(source, context); await flush();
  context.controllerInitial.update = value => {context.nextControllerProps=value;vm.runInContext("update(nextControllerProps)",context);};
  // Publication tests arrange an explicit editing action; initial browsing does not adopt a draft.
  if (autoStartEditing && drafts.length === 1) {element('#engineering-start-edit').trigger('click');await flush();}
  return {element, requests, project, window, timers, releaseArtifact: artifactWait.resolve,
    releaseRestoration: restorationWait.resolve, releaseDraftCreation: draftCreationWait.resolve,
    get acquisition() {return acquisitionContext;}, get setup() {return setupContext;}, evaluate(code) {return vm.runInContext(code, context);},
    writes(route) {return requests.filter(request => request.route === route && request.options.method === "POST");},
    async click(selector) {element(selector).trigger("click"); await flush();},
    async poll() {const scheduled = [...timers.entries()].find(([, timer]) => timer.milliseconds > 0); assert.ok(scheduled, "nonterminal task schedules another status query"); timers.delete(scheduled[0]); scheduled[1].callback(); await flush();}
  };
}

module.exports = {harness, savedDraft, flush};
if (require.main === module) (async () => {
  const {createEngineeringWorkflow} = await import(pathToFileURL(path.join(__dirname, "../../web/features/project/workflow.mjs")));
  const moduleGuard = await harness(createEngineeringWorkflow, {drafts: [savedDraft('navigation-draft')]});
  await moduleGuard.click('#engineering-nav-forwarding');
  assert.equal(moduleGuard.evaluate('state.engineering.view'), 'forwarding');
  moduleGuard.evaluate("engineeringPendingChanged(true, 'forwarding')");
  moduleGuard.element('#engineering-nav-acquisition').fire('click'); await flush();
  assert.equal(moduleGuard.evaluate('state.engineering.view'), 'forwarding', 'pending forwarding receipt retains its original editor');
  moduleGuard.evaluate("engineeringPendingChanged(false, 'forwarding')");
  await moduleGuard.click('#engineering-nav-acquisition');
  assert.equal(moduleGuard.evaluate('state.engineering.view'), 'acquisition');
  moduleGuard.evaluate("engineeringPendingChanged(true, 'forwarding')");
  await moduleGuard.click('#engineering-nav-forwarding');
  assert.equal(moduleGuard.evaluate('state.engineering.view'), 'forwarding', 'sole restored operation owner remains reachable');
  moduleGuard.evaluate("engineeringPendingChanged(false, 'forwarding')");
  await moduleGuard.click('#engineering-nav-acquisition');
  moduleGuard.evaluate("activeModules.delete('screens');renderEngineering()");
  moduleGuard.element('#engineering-nav-screens').fire('click'); await flush();
  assert.equal(moduleGuard.evaluate('state.engineering.view'), 'acquisition', 'hidden unavailable module rejects queued navigation');
  const single = await harness(createEngineeringWorkflow, {drafts: [savedDraft("existing-draft")], autoStartEditing: false});
  assert.ok(single.requests.some(request => request.route === "/api/v1/draft-revisions/list"));
  assert.equal(single.evaluate('state.engineering.view'), 'overview');
  assert.equal(single.acquisition.channel.revisionId, '');
  assert.equal(single.acquisition.channel.editable, false);
  assert.equal(single.requests.some(request => request.route === '/api/v1/draft-revisions'), false);
  assert.equal(single.writes('/api/v1/draft-revisions').length, 0);
  assert.equal(single.element('#engineering-nav-publication').hidden, false, 'published browsing retains the original publication query entry after a workspace reload');
  single.element('#engineering-nav-forwarding').fire('click'); await flush();
  assert.equal(single.evaluate('state.engineering.view'), 'overview', 'published browsing rejects queued hidden draft-module navigation');
  await single.click('#engineering-nav-publication');
  assert.equal(single.evaluate('state.engineering.browsingPublished'), true);
  assert.equal(single.element('#engineering-publication-view').hidden, false);
  assert.equal(single.element('#publication-flow-panel').hidden, true, 'without an original simple task the draft preparation flow stays closed');
  assert.equal(single.acquisition.channel.editable, false);
  assert.equal(single.writes('/api/v1/draft-revisions').length, 0, 'querying original publication status cannot mint an editing draft');
  assert.equal(single.requests.some(request=>['/api/v1/publication-sources','/api/v1/publication-tasks','/api/v1/activation-tasks','/api/v1/publication-tasks/dispatch'].includes(request.route)), false, 'opening the status entry neither prepares nor dispatches a publication');
  await single.click('#engineering-nav-acquisition');
  assert.equal(single.evaluate('state.engineering.browsingPublished'), true);
  assert.equal(single.acquisition.channel.editable, false);
  await single.click('#engineering-start-edit');
  assert.ok(single.requests.some(request => request.route === "/api/v1/draft-revisions" && request.query.get("revisionId") === "existing-draft"));
  assert.equal(single.acquisition.channel.revisionId, "existing-draft");
  assert.equal(single.writes("/api/v1/draft-revisions").length, 0, "sole existing draft is adopted without replacement");
  single.acquisition.onPendingChange(true);
  const pendingView = single.evaluate('state.engineering.view');
  for (const id of ['forwarding', 'alarms', 'equipment', 'screens', 'publication', 'users', 'setup']) {
    assert.equal(single.element(`#engineering-nav-${id}`).disabled, true, `pending acquisition locks ${id}`);
    single.element(`#engineering-nav-${id}`).fire('click'); await flush();
    assert.equal(single.evaluate('state.engineering.view'), pendingView, `queued ${id} event cannot unload unsaved editor`);
  }

  assert.equal(single.element("#project-select").disabled, true);
  await single.click('#engineering-nav-overview');
  assert.equal(single.evaluate('state.engineering.browsingPublished'), false, 'unsaved fields cannot be abandoned by switching to read-only browsing');
  single.element("#project-select").value = "project-2";
  single.element("#project-select").trigger("change"); await flush();
  assert.equal(single.evaluate("state.engineering.selectedProjectId"), "project-1", "pending editing preserves project scope");
  single.evaluate("engineeringPendingChanged(true, 'screens')");
  single.acquisition.onPendingChange(false);
  assert.equal(single.evaluate("state.engineering.pendingEdits"), true, "saving acquisition keeps unsaved screen locked");
  assert.equal(single.element("#project-select").disabled, true);
  single.evaluate("engineeringPendingChanged(false, 'screens')");
  assert.equal(single.evaluate("state.engineering.pendingEdits"), false, "only all editors saved/canceled releases scope");
  await single.click('#engineering-nav-overview');
  assert.equal(single.evaluate('state.engineering.browsingPublished'), true);
  assert.equal(single.acquisition.channel.editable, false);
  assert.equal(single.acquisition.channel.revisionId, 'existing-draft', 'returning to published browsing retains the saved draft');
  await single.click('#engineering-start-edit');
  assert.equal(single.acquisition.channel.editable, true);
  assert.equal(single.writes('/api/v1/draft-revisions').length, 0, 'resuming a retained draft cannot create a replacement');

  const empty = await harness(createEngineeringWorkflow);
  assert.equal(empty.writes("/api/v1/draft-revisions").length, 0, "loading an empty directory cannot create a draft");
  assert.equal(empty.acquisition.channel.revisionId, "");
  await empty.click("#engineering-start-edit");
  assert.equal(empty.writes("/api/v1/draft-revisions").length, 1);
  const created = empty.writes("/api/v1/draft-revisions")[0];
  assert.match(created.body.revisionId, /^draft-00000000-0000-4000-8000-\d{12}$/);
  assert.equal(created.options.headers["X-CSRF-Token"], "test-csrf");
  assert.equal(empty.acquisition.channel.revisionId, created.body.revisionId);
  assert.equal(empty.acquisition.point.revisionId, created.body.revisionId);
  assert.equal(empty.acquisition.binding.revisionId, created.body.revisionId);
  await empty.click("#engineering-start-edit");
  assert.equal(empty.writes("/api/v1/draft-revisions").length, 1, "already editing cannot create another draft");

  const multiple = await harness(createEngineeringWorkflow, {drafts: [savedDraft("older-draft", "2"), savedDraft("newer-draft", "3")]});
  assert.equal(multiple.acquisition.channel.revisionId, "", "multiple drafts require an explicit selection");
  assert.equal(multiple.writes("/api/v1/draft-revisions").length, 0);
  await multiple.click("#engineering-start-edit");
  assert.equal(multiple.writes("/api/v1/draft-revisions").length, 0,
    "starting edit with multiple saved drafts offers choices without creating another version");
  const choices = multiple.element("#engineering-draft-options").children.filter(node => node.tagName === "BUTTON");
  assert.equal(choices.length, 2);
  assert.equal(multiple.element("#engineering-draft-options").hidden, false);
  choices[0].trigger("click"); await flush();
  assert.equal(multiple.acquisition.channel.revisionId, "newer-draft");
  assert.equal(multiple.writes("/api/v1/draft-revisions").length, 0);

  const uncertain = await harness(createEngineeringWorkflow, {createStatus: 503});
  await uncertain.click("#engineering-start-edit");
  assert.equal(uncertain.writes("/api/v1/draft-revisions").length, 1, "uncertain draft creation is never retried");
  const uncertainId = uncertain.writes("/api/v1/draft-revisions")[0].body.revisionId;
  assert.ok(uncertain.requests.some(request => request.route === "/api/v1/draft-revisions" && request.query.get("revisionId") === uncertainId));
  assert.equal(uncertain.acquisition.channel.revisionId, uncertainId, "read-by-ID confirms an uncertain creation");

  const publication = await harness(createEngineeringWorkflow, {drafts: [savedDraft("review-draft")], deferArtifact: true});
  await publication.click("#engineering-open-publication");
  assert.equal(publication.element("#project-select").disabled, true, "preparation owns the project scope");
  publication.element("#project-select").value = "project-2";
  publication.element("#project-select").trigger("change"); await flush();
  assert.equal(publication.evaluate("state.engineering.selectedProjectId"), "project-1");
  publication.releaseArtifact(); await flush();
  assert.equal(publication.element("#publication-flow-review").hidden, false);
  publication.evaluate("callbacks.context.business = 'forward'; renderEngineering()");
  assert.match(publication.element("#publication-flow-summary").textContent, /点表缺失时生成的是候选值/, "address uncertainty remains visible at the final confirmation");
  publication.evaluate("callbacks.context.business = undefined; renderEngineering()"); // Restore the generic publication fixture after checking the forward warning.
  assert.match(markup, /<details id="publication-advanced"[^>]*>\s*<summary>[^<]*<\/summary>\s*<div id="publication-batch-root"><\/div>/, "multi-node publishing starts inside a closed advanced disclosure");
  assert.equal(publication.writes("/api/v1/publication-tasks").length, 1);
  assert.equal(publication.writes("/api/v1/publication-tasks/dispatch").length, 0, "preparing a review never dispatches");
  const preparationRoutes = publication.requests.filter(request => ["/api/v1/draft-channels/list", "/api/v1/draft-artifacts", "/api/v1/publication-sources", "/api/v1/publication-tasks"].includes(request.route));
  assert.deepEqual(preparationRoutes.map(request => [request.route, request.options.method || "GET"]), [
    ["/api/v1/draft-channels/list", "GET"], ["/api/v1/draft-artifacts", "GET"],
    ["/api/v1/draft-artifacts", "POST"], ["/api/v1/publication-sources", "GET"], ["/api/v1/publication-tasks", "POST"]
  ], "review preparation follows target discovery, artifact validation and pending task creation");
  for (const request of publication.requests.filter(request => request.options.method === "POST")) {
    assert.equal(request.options.credentials, "same-origin");
    assert.equal(request.options.cache, "no-store");
    assert.equal(request.options.headers["X-CSRF-Token"], "test-csrf");
  }
  await publication.click("#publication-flow-cancel");
  assert.equal(publication.writes("/api/v1/publication-tasks/dispatch").length, 0, "canceling review leaves the task undispatched");

  const originalTask = {...pendingTask('previous-publish', 'older-draft'), status:'actual_unknown'};
  const unsettled = await harness(createEngineeringWorkflow, {drafts:[savedDraft('newer-draft')], unsettledTask:originalTask, taskQueryFailures:1});
  await unsettled.click('#engineering-open-publication');
  assert.match(unsettled.element('#publication-flow-status').textContent, /原任务 previous-publish.*无法读取状态/);
  assert.equal(unsettled.evaluate('state.engineering.flow.phase'), 'waiting');
  assert.equal(unsettled.writes('/api/v1/publication-tasks/dispatch').length, 0);
  await unsettled.click('#publication-flow-prepare');
  assert.equal(unsettled.evaluate('state.engineering.flow.task.publicationId'), 'previous-publish');
  assert.equal(unsettled.evaluate('state.engineering.flow.phase'), 'unknown');
  assert.match(unsettled.element('#publication-flow-status').textContent, /原任务 previous-publish.*待核验/);
  assert.equal(unsettled.writes('/api/v1/publication-tasks').length, 1, 'retry reads the original task without creating another');
  assert.equal(unsettled.writes('/api/v1/publication-tasks/dispatch').length, 0);
  assert.equal(unsettled.writes('/api/v1/publication-tasks/reconcile').length, 0, 'lookup never automatically reconciles');
  const artifactConflict = await harness(createEngineeringWorkflow, {drafts:[savedDraft('artifact-new-draft')], unsettledTask:originalTask, artifactUnsettled:true});
  await artifactConflict.click('#engineering-open-publication');
  assert.equal(artifactConflict.evaluate('state.engineering.flow.task.publicationId'), 'previous-publish');
  assert.equal(artifactConflict.evaluate('state.engineering.flow.phase'), 'unknown');
  assert.match(artifactConflict.element('#publication-flow-status').textContent, /原任务 previous-publish.*待核验/);
  assert.equal(artifactConflict.writes('/api/v1/publication-tasks').length, 0, 'artifact conflict cannot create another task');
  assert.equal(artifactConflict.writes('/api/v1/publication-tasks/dispatch').length, 0);
  assert.equal(artifactConflict.writes('/api/v1/publication-tasks/reconcile').length, 0);
  assert.equal(publication.element("#engineering-acquisition-view").hidden, false);
  await publication.click("#engineering-open-publication");
  assert.equal(publication.element("#publication-flow-confirm").disabled, false);
  await publication.click("#publication-flow-confirm");
  assert.equal(publication.writes("/api/v1/publication-tasks/dispatch").length, 1);
  assert.equal(publication.writes("/api/v1/publication-tasks/dispatch")[0].options.headers["X-CSRF-Token"], "test-csrf");
  assert.ok(publication.requests.some(request => request.route === "/api/v1/publication-tasks" && request.options.method !== "POST"), "dispatch is followed by authoritative status reads");
  await publication.poll();
  assert.match(publication.element("#publication-flow-status").textContent, /完成/);
  assert.equal(publication.acquisition.channel.revisionId, "", "published revisions leave the editable context");
  await publication.click("#publication-flow-confirm");
  assert.equal(publication.writes("/api/v1/publication-tasks/dispatch").length, 1, "a completed review cannot dispatch again");

  for (const dispatchStatus of [202, 503]) {
    const lagging = await harness(createEngineeringWorkflow, {drafts:[savedDraft(`lagging-${dispatchStatus}`)], dispatchStatus,
      taskStatuses:['pending_authorization','completed']});
    await lagging.click('#engineering-open-publication'); await lagging.click('#publication-flow-confirm');
    assert.equal(lagging.evaluate('state.engineering.flow.phase'), 'publishing', 'a pending snapshot after dispatch does not end polling');
    assert.match(lagging.element('#publication-flow-status').textContent, /不会重复下发/);
    await lagging.poll();
    assert.match(lagging.element('#publication-flow-status').textContent, /发布完成/);
    assert.equal(lagging.writes('/api/v1/publication-tasks/dispatch').length, 1, 'the original dispatch is never replayed');
  }

  const multiNode = await harness(createEngineeringWorkflow, {drafts: [savedDraft("multi-node-draft")], channels: [
    {channelId: "channel-1", nodeId: "node-1", protocolId: "iec104", enabled: true},
    {channelId: "channel-2", nodeId: "node-2", protocolId: "iec104", enabled: true}
  ]});
  await multiNode.click("#engineering-open-publication");
  assert.equal(multiNode.writes("/api/v1/draft-artifacts").length, 0, "multiple nodes require a target choice before preparing any node");
  assert.equal(multiNode.writes("/api/v1/publication-tasks").length, 0);
  assert.equal(multiNode.element("#publication-target-select").value, "");
  multiNode.element("#publication-target-select").value = "node-2";
  multiNode.element("#publication-target-select").trigger("change"); await flush();
  await multiNode.click("#publication-flow-prepare");
  assert.equal(multiNode.writes("/api/v1/publication-tasks")[0].body.nodeId, "node-2");
  assert.match(multiNode.element("#publication-flow-summary").textContent, /channel-2/);
  assert.doesNotMatch(multiNode.element("#publication-flow-summary").textContent, /channel-1/);
  assert.equal(multiNode.writes("/api/v1/publication-tasks/dispatch").length, 0);

  const unknown = await harness(createEngineeringWorkflow, {drafts: [savedDraft("unknown-draft")], taskStatuses: ["actual_unknown", "completed"]});
  await unknown.click("#engineering-open-publication"); await unknown.click("#publication-flow-confirm");
  assert.equal(unknown.writes("/api/v1/publication-tasks/dispatch").length, 1);
  assert.equal(unknown.element("#publication-flow-prepare").textContent, "核查节点状态");
  assert.equal(unknown.element("#publication-flow-confirm").hidden, true);
  await unknown.click("#publication-flow-prepare");
  assert.equal(unknown.writes("/api/v1/publication-tasks/reconcile").length, 1);
  assert.equal(unknown.writes("/api/v1/publication-tasks/dispatch").length, 1,
    "actual_unknown uses read-only reconciliation instead of replaying activation");
  assert.match(unknown.element("#publication-flow-status").textContent, /完成/);

  const uncertainDispatch = await harness(createEngineeringWorkflow, {drafts: [savedDraft("uncertain-dispatch-draft")], dispatchStatus: 503, taskStatuses: ["completed"]});
  await uncertainDispatch.click("#engineering-open-publication"); await uncertainDispatch.click("#publication-flow-confirm");
  assert.equal(uncertainDispatch.writes("/api/v1/publication-tasks/dispatch").length, 1);
  assert.match(uncertainDispatch.element("#publication-flow-status").textContent, /完成/);
  await uncertainDispatch.click("#publication-flow-confirm");
  assert.equal(uncertainDispatch.writes("/api/v1/publication-tasks/dispatch").length, 1,
    "an uncertain dispatch is resolved by querying the original task without retrying the write");

  const prolonged = await harness(createEngineeringWorkflow, {drafts: [savedDraft("prolonged-draft")], taskStatuses: ["activating"]});
  await prolonged.click("#engineering-open-publication"); await prolonged.click("#publication-flow-confirm");
  for (let count = 0; count < 121 && prolonged.timers.size; ++count) await prolonged.poll();
  const queryCount = prolonged.requests.filter(request => request.route === "/api/v1/publication-tasks" && request.options.method !== "POST").length;
  assert.ok(queryCount <= 120, "automatic polling has a bounded request count");
  assert.equal(prolonged.timers.size, 0, "a long-running task stops scheduling automatic queries");
  assert.equal(prolonged.element("#publication-flow-prepare").textContent, "查询进度");
  assert.doesNotMatch(prolonged.element("#publication-flow-status").textContent, /发布完成/);
  await prolonged.click("#publication-flow-prepare");
  assert.equal(prolonged.requests.filter(request => request.route === "/api/v1/publication-tasks" && request.options.method !== "POST").length, queryCount + 1);
  assert.equal(prolonged.writes("/api/v1/publication-tasks/dispatch").length, 1, "manual progress checks do not repeat dispatch");

  const waiting = await harness(createEngineeringWorkflow, {drafts: [savedDraft("waiting-draft")], taskQueryFailures: 6});
  await waiting.click("#engineering-open-publication"); await waiting.click("#publication-flow-confirm");
  for (let count = 1; count < 6; ++count) await waiting.poll();
  assert.equal(waiting.evaluate("state.engineering.flow.phase"), "waiting");
  const waitingTask = waiting.evaluate("state.engineering.flow.task");
  const waitingClient = waiting.evaluate("state.engineering.flow.client");
  await waiting.click("#publication-flow-cancel");
  assert.equal(waiting.element("#engineering-acquisition-view").hidden, false);
  assert.equal(waiting.evaluate("state.engineering.flow.task"), waitingTask, "returning to edit retains the outstanding task");
  assert.equal(waiting.evaluate("state.engineering.flow.client"), waitingClient, "returning to edit retains the task query client");
  assert.equal(waiting.acquisition.channel.editable, false, "unknown progress cannot unlock configuration writes");
  assert.equal(waiting.element("#project-select").disabled, true);
  assert.equal(waiting.element("#draft-create-button").disabled, true);
  const writesBeforeWaiting = waiting.requests.filter(request => request.options.method === "POST").length;
  waiting.element("#engineering-open-publication").fire("click");
  waiting.element("#publication-dispatch-button").fire("click"); await flush();
  assert.equal(waiting.requests.filter(request => request.options.method === "POST").length, writesBeforeWaiting,
    "waiting cannot create a replacement task or dispatch through the advanced button");
  await waiting.click("#engineering-nav-publication");
  assert.equal(waiting.element("#engineering-publication-view").hidden, false);
  await waiting.click("#publication-flow-prepare");
  assert.equal(waiting.requests.filter(request => request.options.method === "POST").length, writesBeforeWaiting);
  assert.equal(waiting.requests.filter(request => request.route === "/api/v1/publication-tasks" && request.options.method !== "POST").at(-1).query.get("publicationId"), waitingTask.publicationId,
    "progress recovery queries the original outstanding task");

  const cappedTask = prolonged.evaluate("state.engineering.flow.task");
  const cappedClient = prolonged.evaluate("state.engineering.flow.client");
  await prolonged.click("#publication-flow-cancel");
  assert.equal(prolonged.evaluate("state.engineering.flow.task"), cappedTask);
  assert.equal(prolonged.evaluate("state.engineering.flow.client"), cappedClient);
  assert.equal(prolonged.acquisition.channel.editable, false, "polling limit does not unlock the still-running publication");
  assert.equal(prolonged.element("#project-select").disabled, true);

  const unknownCreation = await harness(createEngineeringWorkflow, {drafts: [savedDraft("unknown-creation-draft")], taskCreateStatus: 503, taskQueryFailures: 1, taskStatuses: ["pending_authorization"]});
  await unknownCreation.click("#engineering-open-publication");
  assert.equal(unknownCreation.evaluate("state.engineering.flow.phase"), "waiting");
  const createdUnknownTask = unknownCreation.writes("/api/v1/publication-tasks")[0].body;
  assert.equal(unknownCreation.evaluate("state.engineering.flow.task.publicationId"), createdUnknownTask.publicationId);
  assert.equal(unknownCreation.acquisition.channel.editable, false);
  await unknownCreation.click("#publication-flow-cancel");
  unknownCreation.element("#engineering-open-publication").fire("click"); await flush();
  assert.equal(unknownCreation.writes("/api/v1/publication-tasks").length, 1, "uncertain task creation cannot generate a second task");
  assert.equal(unknownCreation.writes("/api/v1/publication-tasks/dispatch").length, 0);
  await unknownCreation.click("#engineering-nav-publication");
  await unknownCreation.click("#publication-flow-prepare");
  assert.equal(unknownCreation.requests.filter(request => request.route === "/api/v1/publication-tasks" && request.options.method !== "POST").at(-1).query.get("publicationId"), createdUnknownTask.publicationId);
  assert.equal(unknownCreation.writes("/api/v1/publication-tasks").length, 1);

  const legacyTask = pendingTask("legacy-task", "legacy-draft");
  const pendingLegacy = await harness(createEngineeringWorkflow, {drafts: [savedDraft("legacy-draft")], seededTasks: [legacyTask], taskStatuses: ["pending_authorization"]});
  await pendingLegacy.click("#engineering-nav-publication");
  pendingLegacy.element("#publication-advanced").open = true;
  pendingLegacy.element("#publication-task-id").value = legacyTask.publicationId;
  pendingLegacy.element("#publication-task-form").trigger("submit"); await flush();
  pendingLegacy.acquisition.onPendingChange(true);
  pendingLegacy.element("#publication-dispatch-button").fire("click"); await flush();
  assert.equal(pendingLegacy.writes("/api/v1/publication-tasks/dispatch").length, 0,
    "a queued advanced dispatch event cannot bypass pending edits");

  const reviewing = await harness(createEngineeringWorkflow, {drafts: [savedDraft("legacy-review-draft")]});
  await reviewing.click("#engineering-open-publication");
  reviewing.element("#publication-dispatch-button").fire("click"); await flush();
  assert.equal(reviewing.writes("/api/v1/publication-tasks/dispatch").length, 0,
    "the advanced action cannot bypass the reviewed flow's confirmation");

  for (const oldStatus of ["completed", "actual_unknown"]) {
    const revisionId = `restore-review-${oldStatus}`;
    const staleTask = pendingTask(`stale-${oldStatus}`, revisionId);
    const restoreRace = await harness(createEngineeringWorkflow, {drafts: [savedDraft(revisionId)], restoredTask: staleTask, restoredStatuses: [oldStatus], deferRestoration: true});
    try {
      assert.ok(restoreRace.requests.some(request => request.route === "/api/v1/publication-tasks" && request.query.get("publicationId") === staleTask.publicationId));
      await restoreRace.click("#engineering-open-publication");
      const currentReview = restoreRace.evaluate("state.engineering.flow.review");
      const currentTask = restoreRace.evaluate("state.engineering.flow.task");
      assert.equal(restoreRace.evaluate("state.engineering.flow.phase"), "review");
      restoreRace.releaseRestoration(); await flush();
      assert.equal(restoreRace.evaluate("state.engineering.flow.phase"), "review", `${oldStatus} restore cannot overwrite a newer review`);
      assert.equal(restoreRace.evaluate("state.engineering.flow.review"), currentReview);
      assert.equal(restoreRace.evaluate("state.engineering.flow.task"), currentTask);
      assert.equal(restoreRace.acquisition.channel.revisionId, revisionId, "late completed restore cannot retire the active editor");
    } finally {restoreRace.releaseRestoration(); await flush();}
  }

  const restoredDispatch = await harness(createEngineeringWorkflow, {restoredTask:{...pendingTask('restore-dispatched','restore-draft'),dispatchAttempted:true},
    restoredStatuses:['pending_authorization','pending_authorization','completed']});
  assert.equal(restoredDispatch.evaluate('state.engineering.flow.phase'), 'publishing');
  await restoredDispatch.poll();
  assert.equal(restoredDispatch.evaluate('state.engineering.flow.phase'), 'completed');
  assert.equal(restoredDispatch.writes('/api/v1/publication-tasks/dispatch').length, 0, 'restoration only reads the original task');

  const deviceHandoff = await harness(createEngineeringWorkflow, {drafts:[savedDraft("device-draft")],autoStartEditing:false});
  deviceHandoff.evaluate(`state.opsProjectId='project-1';openAuxiliaryEngineering({projectId:'project-1',equipmentId:'equipment-27',equipmentName:'二层风机',screenId:'floor-2',revisionId:'live-1',target:'placement'})`);
  await flush();
  assert.equal(deviceHandoff.evaluate("state.engineering.view"),'placement');
  assert.equal(deviceHandoff.evaluate("state.engineering.browsingPublished"),true);
  assert.equal(deviceHandoff.acquisition.channel.revisionId,'','object handoff remains read-only until an explicit editing action');
  await deviceHandoff.click('#engineering-start-edit');
  assert.equal(deviceHandoff.evaluate("state.engineering.view"),'placement');
  assert.equal(deviceHandoff.acquisition.channel.revisionId,'device-draft');
  assert.equal(deviceHandoff.evaluate("state.engineering.openReference.screenId"),'floor-2');
  assert.equal(deviceHandoff.evaluate("state.engineering.openReference.equipmentId"),'equipment-27');
  deviceHandoff.evaluate("engineeringPendingChanged(true,'placement')");
  deviceHandoff.evaluate(`openAuxiliaryEngineering({projectId:'project-2',equipmentId:'other-device',target:'equipment'})`);
  assert.equal(deviceHandoff.evaluate("state.engineering.selectedProjectId"),'project-1','a cross-project device link cannot drop pending edits');
  assert.equal(deviceHandoff.evaluate("state.engineering.openReference.equipmentId"),'equipment-27');
  deviceHandoff.evaluate("engineeringPendingChanged(false,'placement')");
  deviceHandoff.evaluate(`openAuxiliaryEngineering({projectId:'project-2',equipmentId:'other-device',target:'equipment'})`);await flush();
  assert.equal(deviceHandoff.evaluate("state.engineering.selectedProjectId"),'project-2');
  assert.equal(deviceHandoff.acquisition.channel.revisionId,'','switching project cannot retain the old project draft');
  assert.equal(deviceHandoff.evaluate("state.engineering.openReference.equipmentId"),'other-device');
  deviceHandoff.evaluate("state.engineering.pendingSources={};state.engineering.pendingEdits=false;state.opsOpenPoint={projectId:'project-1',equipmentId:'equipment-27',pointId:'point-27',history:true};state.opsView='history';returnToAuxiliaryDevice(state.opsOpenPoint)");
  assert.equal(deviceHandoff.evaluate("state.opsView"),'screen');
  assert.equal(deviceHandoff.evaluate("state.opsReturnReference.equipmentId"),'equipment-27');


  const preparingRace = await harness(createEngineeringWorkflow, {drafts: [savedDraft("restore-preparing")], restoredTask: pendingTask("stale-preparing", "restore-preparing"), restoredStatuses: ["actual_unknown"], deferRestoration: true, deferArtifact: true});
  try {
    await preparingRace.click("#engineering-open-publication");
    assert.equal(preparingRace.evaluate("state.engineering.flow.phase"), "preparing");
    preparingRace.releaseRestoration(); await flush();
    assert.equal(preparingRace.evaluate("state.engineering.flow.phase"), "preparing");
    assert.equal(preparingRace.evaluate("state.engineering.flow.task"), null);
    assert.equal(preparingRace.acquisition.channel.revisionId, "restore-preparing");
    preparingRace.releaseArtifact(); await flush();
    assert.equal(preparingRace.evaluate("state.engineering.flow.phase"), "review");
  } finally {preparingRace.releaseRestoration(); preparingRace.releaseArtifact(); await flush();}

  const changedRevision = await harness(createEngineeringWorkflow, {drafts: [savedDraft("restore-old", "2"), savedDraft("chosen-new", "3")], restoredTask: pendingTask("stale-choice", "restore-old"), restoredStatuses: ["completed"], deferRestoration: true});
  try {
    const newChoice = changedRevision.element("#engineering-draft-options").children.find(node => node.tagName === "BUTTON" && node.title.includes("chosen-new"));
    newChoice.trigger("click"); await flush();
    changedRevision.releaseRestoration(); await flush();
    assert.equal(changedRevision.acquisition.channel.revisionId, "chosen-new", "late restore respects the chosen revision");
    assert.equal(changedRevision.evaluate("state.engineering.flow.task"), null);
    assert.equal(changedRevision.evaluate("state.engineering.flow.phase"), "idle");
  } finally {changedRevision.releaseRestoration(); await flush();}

  const creatingRace = await harness(createEngineeringWorkflow, {restoredTask: pendingTask("stale-create", "unselected-old"), restoredStatuses: ["actual_unknown"], deferRestoration: true, deferDraftCreation: true});
  try {
    await creatingRace.click("#engineering-start-edit");
    assert.equal(creatingRace.writes("/api/v1/draft-revisions").length, 1);
    assert.equal(creatingRace.evaluate("state.engineering.creatingDraft"), true);
    creatingRace.releaseRestoration(); await flush();
    assert.equal(creatingRace.evaluate("state.engineering.flow.task"), null, "late restore cannot take ownership during draft creation");
    assert.equal(creatingRace.evaluate("state.engineering.flow.phase"), "idle");
    creatingRace.releaseDraftCreation(); await flush();
    assert.equal(creatingRace.acquisition.channel.revisionId, creatingRace.writes("/api/v1/draft-revisions")[0].body.revisionId);
  } finally {creatingRace.releaseRestoration(); creatingRace.releaseDraftCreation(); await flush();}

  const restoredUnknownTask = pendingTask("restored-unknown-task", "restored-unknown-revision");
  const restoredUnknown = await harness(createEngineeringWorkflow, {restoredTask: restoredUnknownTask, restoredStatuses: ["actual_unknown", "completed"]});
  assert.equal(restoredUnknown.acquisition.channel.revisionId, "");
  assert.equal(restoredUnknown.evaluate("canNavigate('/workspaces')"), false, "switching businesses/workspaces must retain an unresolved publication and its original task ID");
  assert.equal(restoredUnknown.evaluate("state.engineering.flow.phase"), "unknown");
  assert.equal(restoredUnknown.setup.publicationRecovery.publicationId, restoredUnknownTask.publicationId, 'setup receives the original unknown task for a visible explanation');
  assert.equal(restoredUnknown.setup.locked, true, 'the unknown task continues to lock edits');
  restoredUnknown.evaluate("state.engineering.view='setup';renderEngineering()");
  restoredUnknown.setup.onPublicationRecovery(); await flush();
  assert.equal(restoredUnknown.evaluate("state.engineering.view"), 'publication', 'task review is reachable from setup');
  assert.equal(restoredUnknown.writes('/api/v1/publication-tasks/reconcile').length, 0, 'opening task review does not start a reconciliation');
  assert.equal(restoredUnknown.writes('/api/v1/publication-tasks/dispatch').length, 0, 'opening task review never dispatches');
  assert.equal(restoredUnknown.element("#publication-flow-prepare").disabled, false, "restored actual_unknown remains queryable without an editable draft");
  assert.equal(restoredUnknown.element('#engineering-nav-publication').hidden, false, 'published browsing retains access to an existing unresolved publication');
  restoredUnknown.element("#publication-dispatch-button").fire("click"); await flush();
  assert.equal(restoredUnknown.writes("/api/v1/publication-tasks/dispatch").length, 0);
  assert.equal(restoredUnknown.writes("/api/v1/publication-tasks/reconcile").length, 0,
    "queued advanced action cannot duplicate the managed unknown task's reconciliation");
  await restoredUnknown.click("#engineering-nav-publication");
  assert.equal(restoredUnknown.element("#engineering-publication-view").hidden, false);
  await restoredUnknown.click("#publication-flow-prepare");
  assert.equal(restoredUnknown.writes("/api/v1/publication-tasks/reconcile").length, 1);
  assert.equal(restoredUnknown.writes("/api/v1/publication-tasks/reconcile")[0].body.publicationId, restoredUnknownTask.publicationId);
  assert.equal(restoredUnknown.writes("/api/v1/publication-tasks/dispatch").length, 0);
  assert.match(restoredUnknown.element("#publication-flow-status").textContent, /完成/);
  console.log("engineering flow: draft selection, UUID creation, scope locks, reviewed publication, target choice and uncertainty: OK");
})().catch(error => {console.error(error); process.exitCode = 1;});
