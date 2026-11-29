"use strict";

const assert = require("node:assert/strict");
const vm = require("node:vm");

const {controllerSource, initialController} = require("./scada_controller_harness.js");
const source = controllerSource();
const elements = new Map();
function element(selector) {
  if (!elements.has(selector)) {
    const listeners = new Map();
    elements.set(selector, {
      hidden: false, value: "", textContent: "", disabled: false, children: [], dataset: {},
      insertBefore(child) {child.parentNode=this;},
      classList: { toggle() {} },
      addEventListener(type, fn) { listeners.set(type, fn); },
      trigger(type) { listeners.get(type)?.({ preventDefault() {}, currentTarget: this }); },
      querySelector() { return element(`${selector} span`); },
      replaceChildren(...children) { this.children = children; },
      prepend(...children) {this.children.unshift(...children);for(const child of children)child.parentNode=this;},
      append(...children) { this.children.push(...children); }, setAttribute() {}, removeAttribute() {}
    });
  }
  return elements.get(selector);
}

const session = {user: {userId:"operator-1", displayName:"操作员"}, csrfToken:"csrf-first-session",
  availableWorkspaces:[{id:"ops", name:"运行监控", entryPath:"/ops"}]};
const window = {location:{pathname:"/ops"}, addEventListener(){}, setTimeout, clearTimeout};
const context = vm.createContext({AbortController, AbortSignal, queueMicrotask, window, document:{querySelector:element, createElement:element},
  fetch: async url => {throw Error(`Unexpected host request: ${url}`);}});

(async () => {
  const dataContexts = [];
  const alarmContexts = [];
  let runtimeResets = 0, runtimeDisposals = 0;
  context.controllerInitial = initialController({element, session, window, workspace:"ops",
    views:{resetOps(){runtimeResets++;}, disposeOps(){runtimeDisposals++;},
      updateDataBrowser(value){dataContexts.push(value);},
      updateAlarmRuntime(value){alarmContexts.push(value);}}});
  const initial = context.controllerInitial;
  initial.context = {...initial.context, business:"central", runtimeSelection:{current:null}};
  vm.runInContext(source, context);
  context.controllerInitial.update = value => {context.nextControllerProps=value;vm.runInContext("update(nextControllerProps)",context);};
  const assertAlarmContext = (visible, token, entry) => {
    assert.equal(alarmContexts.at(-1).visible, visible, `${entry} must update the alarm module visibility`);
    assert.equal(alarmContexts.at(-1).actorUserId, "operator-1", `${entry} must supply the authenticated actor for original recovery references`);
    assert.equal(alarmContexts.at(-1).csrfToken, token, `${entry} must supply the current session token`);
  };
  element("#ops-tab-alarms").trigger("click");
  assertAlarmContext(true, "csrf-first-session", "alarm route render");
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
  assert.equal(dataContexts.at(-1).visible, true);
  assert.equal(dataContexts.at(-1).mode, "realtime");
  dataContexts.at(-1).onProjectChanged("project-1");
  vm.runInContext(`opsState.configurationReference = {pointId:"current-point"};
    opsState.publicationTarget = {projectId:"project-1", revisionId:"live", channelId:"input"};
    renderRoute();`, context);
  assert.equal(initial.context.runtimeSelection.current.actorUserId, "operator-1");
  const resets = runtimeResets;
  initial.visible = false;
  initial.update(initial);
  assert.equal(runtimeResets, resets + 1, "leaving the route releases the runtime roots");
  assert.equal(element("#workspace-panel").hidden, true, "hiding the workspace closes its host panel");
  initial.visible = true;
  initial.update(initial);
  assert.equal(dataContexts.at(-1).projectId, "project-1", "same-session return keeps the project selection");
  assert.equal(dataContexts.at(-1).runtimeReference.pointId, "current-point");
  initial.context = {...initial.context, requestGeneration:2};
  initial.update(initial);
  assert.equal(dataContexts.at(-1).projectId, "project-1", "same actor restores the authorized-directory lookup hint");
  assert.equal(dataContexts.at(-1).publicationTarget.revisionId, "live");
  assert.equal(dataContexts.at(-1).runtimeReference, null, "a new generation clears the old point action");
  initial.session = {...initial.session, user:{userId:"operator-2"}, csrfToken:"second-actor"};
  initial.update(initial);
  assert.equal(dataContexts.at(-1).projectId, "", "a new actor gets no prior project hint");
  assert.equal(dataContexts.at(-1).publicationTarget, null);
  assert.equal(dataContexts.at(-1).openPoint, null);
  initial.context = {...initial.context, modules:[]};
  initial.update(initial);
  assert.equal(element("#workspace-panel").hidden, true, "absent capability assembly stays closed");
  assert.equal(element("#scada-capability-unavailable").hidden, false);
  vm.runInContext("deactivate(); dispose()", context);
  assert.equal(runtimeDisposals, 1);
  const renderCount = dataContexts.length;
  context.controllerInitial.update(context.controllerInitial);
  assert.equal(dataContexts.length, renderCount, "a disposed controller cannot resume the data workspace");
  console.log("ops workspace: routing, context propagation and disposal OK");
})().catch(error => {console.error(error);process.exitCode = 1;});
