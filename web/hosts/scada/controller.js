import {businessModules} from '../../app/business-context.mjs';
import {supportsReports} from '../../features/reports/client.mjs';
import {runtimeEntry} from '../../features/project/runtime-entry.mjs';
import {centralRuntimeCapabilities, centralRuntimeDefault} from '../../features/project/central-runtime-navigation.mjs';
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
const state = { session: null, csrfToken: "", epoch: 0,
  opsView: (initial.context?.business === 'central' ? centralRuntimeDefault(new Set(initial.context?.modules || [])) : runtimeEntry(initial.context?.business, new Set(Array.isArray(initial.context?.modules) ? initial.context.modules : []))?.view) || "screen", opsProjectId: "", opsAutoSelectScreen: false, opsOpenPoint: null, opsOpenNonce: 0, opsReturnReference: null };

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
  ++state.epoch; state.session = null;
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
  if (screen) screen.hidden = state.opsView !== "screen";
  if (equipment) equipment.hidden = state.opsView !== "equipment";
  const control=dom.querySelector("#ops-control-pane");if(control)control.hidden=state.opsView!=="control";
  if (data) {
    data.hidden = !["realtime", "history"].includes(state.opsView);
    data.setAttribute("aria-labelledby", `ops-tab-${state.opsView === "history" ? "history" : "realtime"}`);
  }
  if (alarms) alarms.hidden = state.opsView !== "alarms";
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
      ui.reset();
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
      ui.reset();
      ++state.epoch;
      engineering.suspend();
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
