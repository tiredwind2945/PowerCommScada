import {businessModules} from '../../app/business-context.mjs';
import {readPublicationCache,rememberPublicationCache,clearPublicationCache,publicationCacheKey} from '../../features/project/publication-cache.mjs';
import {withPendingWriteLock} from '../../features/project/pending-write.mjs';
import {recoverPublicationRead} from '../../features/project/publication-read.mjs';
import {invalidateChangedAuthority} from '../../shared/lifecycle/authority-events.mjs';
import {supportsReports} from '../../features/reports/client.mjs';
import {hasBundlePublication,readBundlePublication} from '../../features/publication/bundle-workflow.mjs';
import {findScreenBatches} from '../../features/screens/batch-save.mjs';
import {findPendingEquipmentOperations} from '../../features/equipment/pending.mjs';
import {publicationDeniedMessage, publicationRestoreDenied, publicationEditingLocked, publicationDispatchRejected, pendingPublicationState, resolvePublicationReviewFailure} from '../../features/project/publication-recovery.mjs';
import {publishFromExplicitClick} from '../../features/project/publish-from-click.mjs';
import {publicationPresentation,singlePageView} from '../../features/project/publication-presentation.mjs';
import {renderMappingReview} from '../../features/forwarding/forward-mapping-review.mjs';
import {canSwitchConfigurationSection, configurationSectionLabels} from '../../features/common/configuration-navigation.mjs';
import {firstForwardSetupIncomplete} from '../../workspaces/engineering/first-forward-setup.mjs';
import {runtimeEntry} from '../../features/project/runtime-entry.mjs';
import {centralRuntimeCapabilities, centralRuntimeDefault} from '../../features/project/central-runtime-navigation.mjs';
import {createLocalForwardClient} from '../../features/project/local-forward-client.mjs';
import {rememberBuildStep,resumedBuildTab} from '../../features/auxiliary/engineering/build-progress.mjs';
/** Native SCADA business controller hosted by the shared React AppShell.
 * Authentication, account forms, workspace selection and browser history are not owned here.
 */
export function mountScadaController({container, views: ui, ...initial}) {
  // Move the existing navigation, not copies of its controls: the same event
  // handlers, pending-edit gates and capability state remain authoritative.
  const engineeringSidebar = container.querySelector('.engineering-sidebar');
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
  const engineeringLayout = container.querySelector('#engineering-layout');
  const forwardingNavigation = engineeringSidebar?.querySelector('#engineering-nav-forwarding');
  const engineeringNavigation = engineeringSidebar?.querySelector('.engineering-navigation');
  const engineeringMore = engineeringSidebar?.querySelector('#engineering-other-settings');
  const engineeringUsers = engineeringSidebar?.querySelector('#engineering-nav-users');
  const centralExtraSlot = container.closest?.('.pc-workspace-layout')?.querySelector('#central-extra-navigation');
  const centralUsersSlot = container.closest?.('.pc-workspace-layout')?.querySelector('#central-maintenance-users-slot');
  const originalEngineeringOrder = engineeringNavigation ? [...engineeringNavigation.children] : [];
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
    for (const id of ['setup','forwarding','equipment','placement','screens','alarms','control','publication','backup']) {
      const item = engineeringNavigation?.querySelector(`#engineering-nav-${id}`);
      if (item) engineeringNavigation.append(item);
    }
    for (const id of ['overview','acquisition']) {
      const item = engineeringNavigation?.querySelector(`#engineering-nav-${id}`);
      if (item && engineeringMore) engineeringMore.append(item);
    }
    if (centralUsersSlot && engineeringUsers) centralUsersSlot.append(engineeringUsers);
    if (centralExtraSlot && centralUsersSlot && engineeringMore) centralExtraSlot.append(engineeringMore);
  }
  const navigationSlot = container.closest?.('.pc-workspace-layout')?.querySelector('#scada-engineering-navigation-slot');
  if (engineeringSidebar && engineeringLayout && navigationSlot) {
    navigationSlot.append(engineeringSidebar);
    container.dataset.engineeringNavigation = 'embedded';
  }
  const dom = {querySelector: selector => container.querySelector(selector) || engineeringSidebar?.querySelector(selector) || opsTabs?.matches(selector) && opsTabs || opsTabs?.querySelector(selector) || realtimeTabs?.querySelector(selector) || centralMoreRuntime?.querySelector(selector) || engineeringMore?.matches(selector) && engineeringMore || engineeringMore?.querySelector(selector) || engineeringUsers?.matches(selector) && engineeringUsers};
  function restoreEngineeringSidebar() {
    for (const item of originalEngineeringOrder) engineeringNavigation.append(item);
    if (engineeringMore && engineeringUsers && engineeringUsers.parentNode !== engineeringMore) engineeringMore.prepend(engineeringUsers);
    if (engineeringMore && engineeringSidebar && engineeringMore.parentNode !== engineeringSidebar) engineeringSidebar.insertBefore(engineeringMore, engineeringSidebar.querySelector('#engineering-back-button'));
    if (centralRuntimeSlot && opsTabs?.parentNode === centralRuntimeSlot && opsPanel) {
      opsPanel.insertBefore(opsTabs, opsPanel.querySelector('#ops-reports-pane'));
      opsTabs.removeAttribute('aria-orientation');
      opsTabs.setAttribute('aria-label', '运行监控视图');
      for (const [tab, label] of originalOpsTabLabels) tab.firstChild.nodeValue = label;
      for (const tab of originalOpsTabOrder) opsTabs.append(tab);
      realtimeTabs?.remove();
      centralMoreRuntime?.remove();
    }
    if (forwardingNavigation && engineeringNavigation && forwardingNavigation.parentNode !== engineeringNavigation)
      engineeringNavigation.insertBefore(forwardingNavigation, engineeringNavigation.querySelector('#engineering-nav-alarms'));
    if (navigationSlot && engineeringSidebar?.parentNode === navigationSlot && engineeringLayout) {
      engineeringLayout.prepend(engineeringSidebar);
      engineeringSidebar.hidden = false;
      delete container.dataset.engineeringNavigation;
    }
  }
  let disposed = false;
  let cleaned = false;
  let currentPath = "/" + (initial.workspace || "ops");
  let callbacks = initial;
  let sessionIdentity;
  let sessionBusiness;
  let activeModules = new Set();
  let forwardingLeaveHandler = null;
  let centralPendingEngineeringView = null;
  const rawViews = ui;
  const viewModules = {updatePublicationBatch:'configuration', updateEquipmentPlacement:'equipment', updatePublishedConfiguration:'configuration',
    updateProjectSetup:'configuration', updateIdentity:'identity',
    updateIdentityAudit:'identity', updateForwarding:'forwarding', updateEquipment:'equipment',
    updateReports:'monitoring', updateEquipmentRuntime:'equipment', updateDataBrowser:'monitoring', updateAlarms:'alarms',
    updateAlarmRuntime:'alarms', updateScreens:'screens', updateScreenRuntime:'screens',
    updateAcquisition:'acquisition', update:'acquisition', updatePoints:'points', updateBindings:'points',
    updateControl:'control', updateControlRuntime:'control', updateWorkspaceAlarmReminder:'alarms'};
  ui = new Proxy(rawViews, {get(target, name) {
    const module = name==='updateScreenRuntime'&&callbacks.context?.business==='auxiliary'?'equipment':viewModules[name];
    if (module && !activeModules.has(module)) return () => {};
    return target[name];
  }});
  const requests = new Set();
  const nativeFetch = globalThis.fetch.bind(globalThis);
  const fetch = (url, options = {}) => {
    const controller = new AbortController(); requests.add(controller);
    const signal = options.signal ? AbortSignal.any([options.signal, controller.signal]) : controller.signal;
    return nativeFetch(url, {...options, signal}).then(response => {
      if (!disposed && response.status === 403) callbacks.context?.onAuthorizationChanged?.();
      return response;
    }).finally(() => requests.delete(controller));
  };
const API = Object.freeze({
  projects: "/api/v1/projects",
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
  publicationDispatch: "/api/v1/publication-tasks/dispatch",
  publicationReconcile: "/api/v1/publication-tasks/reconcile"
});

function emptyEngineering() {
  return { projects: [], projectCursor: null, selectedProjectId: "",
    loaded: false, openReference: null, targetView: "",
    view: "overview", browsingPublished: true, editingRequested: false, pendingEdits: false, pendingSources: {}, draftPanelRevision: null, sealedRevisionId: "", setupGeneration: null,
    resumeBuildDraft:'',buildEquipmentTab:'config',
    loadingProjects: false, projectLoadDone: null, message: "",
    publication: null, publicationMessage: "", loadingPublication: false,
    dispatchingPublication: false, creatingPublication: false,
    publicationCreateMessage: "",
    publicationSource: null, loadingPublicationSource: false,
    draftArtifact: null, loadingDraftArtifact: false, savingDraftArtifact: false,
    draftArtifactMessage: "", draftArtifactSerial: 0, runtimeModelFile: null,
    creatingDraft: false, draftCreateMessage: "", draftCreateSerial: 0,
    channelRevisionId: "", channelRefreshVersion: 0,
    pointRevisionId: "", pointRefreshVersion: 0,
    bindingRevisionId: "", bindingRefreshVersion: 0,
    screenRevisionId: "", screenRefreshVersion: 0, screenCollectorRequest: 0,
    alarmRevisionId: "", alarmRefreshVersion: 0,
    equipmentRevisionId: "", equipmentRefreshVersion: 0,
    forwardingRevisionId: "", forwardingRefreshVersion: 0,
    controlRevisionId: "", controlRefreshVersion: 0,
    publicationLookupSerial: 0, publicationCreateSerial: 0,
    publicationSourceSerial: 0,
    draftCandidates: [], draftNext: null, draftsLoaded: false,
    draftListBaseline: null, draftListVersion: "", discoveringDrafts: false,
    draftDiscoverySerial: 0, selectionSerial: 0, editingMessage: "", savedChangeKinds: [],
    flow: {phase: "idle", inline:false, inputProgress:null, runtimeTarget:null, startedAt:0, generation: 0, message: "", nodes: [], nodeId: "",
      review: null, task: null, client: null, relatedPublicationId: "", dispatchAttempted: false, pollTimer: null, polls: 0, pollFailures: 0, querying: false} };
}

const publicationStatusNames = Object.freeze({
  pending_authorization: "待授权", preparing: "准备中", prepared: "已准备",
  activating: "激活中", node_applied_pending_commit: "节点已应用，待确认",
  completed: "已完成", rejected: "已拒绝", failed: "失败",
  actual_unknown: "节点实际状态未知", expired: "已过期"
});

const state = { session: null, csrfToken: "", engineering: emptyEngineering(), epoch: 0,
  opsView: (initial.context?.business === 'central' ? centralRuntimeDefault(new Set(initial.context?.modules || [])) : runtimeEntry(initial.context?.business, new Set(Array.isArray(initial.context?.modules) ? initial.context.modules : []))?.view) || "screen", opsProjectId: "", opsAutoSelectScreen: false, opsOpenPoint: null, opsOpenNonce: 0, opsReturnReference: null,
  ops: { active: false, generation: 0, key: null, socket: null, retryTimer: null,
    retries: 0, last: null, confirmed: false,
    historyLoading: false, historySamples: [], historyMessage: "",
    historyRange: null, historyNextAfter: null, historyPage: 0,
    trendLoading: false, trendRows: [], trendSeries: [], trendRange: null,
    trendMessage: "" } };
async function responseJson(response) {
  try { return await response.json(); } catch (_) { return {}; }
}

function publicError(payload, fallback) {
  if (payload && typeof payload.message === "string" && payload.message.length > 0)
    return payload.message;
  return fallback;
}

function expireSession() {
  if (disposed) return;
  stopSimplePolling(); stopOpsMonitor(); ++state.epoch; state.session = null;
  ui.reset(); callbacks.onSessionExpired?.();
}
function workspaces() {
  return Array.isArray(callbacks.context?.workspaces) ? callbacks.context.workspaces : [];
}
function canPromptForwardingLeave() {
  const data = state.engineering;
  return ['forward','auxiliary','central'].includes(callbacks.context?.business) && currentPath === '/engineering' && data.view === 'forwarding'
    && !!data.pendingSources.forwarding && typeof forwardingLeaveHandler === 'function' && forwardingLeaveHandler.canPrompt?.() === true
    && !Object.entries(data.pendingSources).some(([owner,pending]) => owner !== 'forwarding' && pending)
    && !data.creatingDraft && !data.discoveringDrafts && !legacyPublicationBusy(data) && !simpleFlowLocked(data);
}
function promptForwardingLeave(proceed) {
  if (!canPromptForwardingLeave()) return false;
  const data = state.engineering, epoch = state.epoch;
  return forwardingLeaveHandler(() => {
    if (!disposed && data === state.engineering && epoch === state.epoch) proceed();
  }) === true;
}
function canNavigate(toPath, retry) {
  if (disposed || toPath === currentPath || currentPath !== "/engineering") return true;
  const data = state.engineering;
  if (firstSetupLocked() && ['/ops','/diagnostics','/workspaces'].includes(toPath)) {
    data.editingMessage = '请先完成采集装置、接收端和点表配置并生成工程。';
    renderEngineering(); return false;
  }
  if (!data.pendingEdits && !data.creatingDraft && !data.discoveringDrafts && !legacyPublicationBusy(data) && !simpleFlowLocked(data)) return true;
  if (promptForwardingLeave(retry || (() => navigate(toPath)))) return false;
  data.editingMessage = "请先保存、取消或核验当前编辑，再离开工程配置。";
  if (data.pendingSources.identity) data.view = "users";
  if (data.pendingSources.placement) data.view = "placement";
  renderEngineering(); return false;
}
function firstSetupLocked() {
  if (callbacks.context?.localForward) return false;
  const data=state.engineering;
  const project=data.projects.find(item=>item.projectId===data.selectedProjectId);
  const generated=data.setupGeneration?.projectId===project?.projectId && data.setupGeneration?.revisionId===data.channelRevisionId && data.setupGeneration.generated;
  return firstForwardSetupIncomplete({business:callbacks.context?.business,project,generated});
}
function navigate(path, afterNavigate) {
  if (disposed || !canNavigate(path, () => navigate(path, afterNavigate))) return false;
  if (path === "/password") { callbacks.onPassword?.(); return true; }
  const leavingEngineering = currentPath === '/engineering' && path !== '/engineering';
  let committed = false;
  const complete = () => {
    if (committed) return;
    committed = true;
    if (leavingEngineering && state.engineering.flow.enterRuntimeOnComplete) {
      state.engineering.flow.enterRuntimeOnComplete = false;
      if (state.engineering.flow.task) rememberSimplePublication(state.engineering.flow.task);
    }
    if (leavingEngineering) state.engineering.runtimeAfterPublication = null;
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
function enterPublishedRuntime() {
  const data=state.engineering, intent=data.runtimeAfterPublication;
  if(!intent||disposed||currentPath!=='/engineering'||data.selectedProjectId!==intent.projectId
      ||data.pendingEdits||data.creatingDraft||data.discoveringDrafts||data.loadingProjects
      ||simpleFlowLocked(data)||legacyPublicationBusy(data))return;
  if(!data.projects.some(project=>project.projectId===intent.projectId&&project.activeRevisionId===intent.revisionId))return;
  openProjectRuntime(intent.projectId,{realtime:!(intent.openMonitor&&callbacks.context?.business==='auxiliary'),publicationTarget:intent.target?{...intent.target,projectId:intent.projectId,revisionId:intent.revisionId}:null});
}
const engineeringCapabilities = {overview:'configuration', setup:'configuration', acquisition:'acquisition',
  forwarding:'forwarding', equipment:'equipment', control:'control', alarms:'alarms',
  screens:'screens', placement:'equipment', publication:'configuration', users:'identity', backup:'configuration'};
function canSelectEngineeringView(next) {
  const data = state.engineering;
  if (callbacks.context?.business === 'central' && next === 'screens' && !activeModules.has('configuration')) return false;
  if (['central','auxiliary'].includes(callbacks.context?.business) && next === 'placement') return false;
  if (callbacks.context?.business === 'central' && next === 'acquisition' && (data.browsingPublished || !data.pointRevisionId)) return false;
  if (currentPath === '/engineering' && callbacks.context?.business === 'forward' && !callbacks.context?.localForward && next === 'forwarding' && !data.projects.find(item=>item.projectId===data.selectedProjectId)?.activeRevisionId) return false;
  if (firstSetupLocked() && !['setup','backup'].includes(next) && !(next === 'publication' && data.flow.phase === 'unknown' && data.flow.task)) return false;
  if (data.browsingPublished && ['setup', 'forwarding', 'control', 'alarms', 'screens'].includes(next)
      && !(singlePageEngineering() && ['setup','forwarding','alarms','control'].includes(next))
      && !(callbacks.context?.business==='central' && next==='screens')) return false;
  const pendingSections = Object.entries(data.pendingSources).filter(([, pending]) => pending).map(([source]) =>
    source === 'identity' ? 'users' : source === 'setup' && data.view === 'backup' ? 'backup' : source);
  return activeModules.has(engineeringCapabilities[next]) && canSwitchConfigurationSection({
    current: data.view, next, pending: data.pendingEdits && !canPromptForwardingLeave(),
    pendingOwner: pendingSections.length === 1 ? pendingSections[0] : undefined,
    busy: simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts || legacyPublicationBusy(data),
    recoverySection: ['review', 'publishing', 'waiting', 'unknown'].includes(data.flow.phase) ? 'publication' : undefined,
  });
}
function renderForwardingEntryReason(nav) {
  const note=dom.querySelector('#forwarding-entry-reason');
  const data=state.engineering;
  const blocked=nav.disabled&&!nav.hidden&&callbacks.context?.business==='forward';
  note.textContent=!blocked?'':simpleFlowLocked(data)?'发布尚未结束，请在发布状态中核查原任务。':data.pendingEdits?'':!data.projects.find(p=>p.projectId===data.selectedProjectId)?.activeRevisionId?'请先完成采集配置并发布，再配置转发。':'当前配置尚未就绪，请等待读取完成后重试。';
  note.hidden=!note.textContent;
  if(note.textContent)nav.setAttribute('aria-describedby',note.id);else nav.removeAttribute('aria-describedby');
}
const singlePageEngineering = () => ["forward", "auxiliary", "central"].includes(callbacks.context?.business);
const singlePageSections = new Set(["overview", "setup", "acquisition", "forwarding", "publication"]);
const sharedEngineeringView = view => singlePageSections.has(view) && !(callbacks.context?.business==='central' && view==='acquisition');
function openInlineSection(view) {
  if (view === "forwarding") {
    dom.querySelector('#engineering-forwarding-view')?.scrollIntoView({block:"start",behavior:"smooth"});
    return;
  }
  const id = view === "acquisition" ? "engineering-point-details" : view === "forwarding" ? "engineering-forward-details" : "engineering-publication-view";
  const element = dom.querySelector(`#${id}`);
  if (view === "acquisition" || view === "forwarding") dom.querySelector('#engineering-advanced-details').open = true;
  if (element?.tagName === "DETAILS") element.open = true;
  element?.scrollIntoView({block:"start",behavior:"smooth"});
}
const engineeringViews = ["overview", "acquisition", "forwarding", "equipment", "control", "alarms", "screens", "placement", "publication", "users"];
let auxiliaryFrameQueued=false,auxiliaryFrameKey='';
function reportAuxiliaryFrame(){
 if(callbacks.context?.business!=='auxiliary'||auxiliaryFrameQueued)return;
 auxiliaryFrameQueued=true;queueMicrotask(()=>{
  auxiliaryFrameQueued=false;if(disposed)return;
  const navigation=Object.fromEntries(['setup',...engineeringViews].map(id=>{const button=dom.querySelector(`#engineering-nav-${id}`);return [id,{hidden:!!button?.hidden,disabled:!button||button.disabled}];}));
  const next={engineeringView:state.engineering.view,controlSection:state.engineering.controlSection||'actions',opsView:state.opsView,pending:state.engineering.pendingEdits||simpleFlowLocked(),navigation};
  const key=JSON.stringify(next);if(key===auxiliaryFrameKey)return;auxiliaryFrameKey=key;callbacks.onAuxiliaryState?.(next);
 });
}
function updateWorkspaceTheme() {
  const specialized = callbacks.context?.business === 'central' && (
    (currentPath === '/engineering' && ['equipment', 'screens'].includes(state.engineering.view)) ||
    (currentPath === '/ops' && ['equipment', 'screen'].includes(state.opsView))
  );
  container.toggleAttribute('data-central-specialized', specialized);
}

function renderEngineeringView() {
  if (disposed) return;
  updateWorkspaceTheme();
  reportAuxiliaryFrame();
  const view = state.engineering.view;
  const single = singlePageEngineering() && (sharedEngineeringView(view) || view === 'backup');
  const setupRoot = dom.querySelector("#engineering-setup-root");
  const separateForwarding = view === 'forwarding';
  dom.querySelector('#engineering-panel').dataset.forwardingView=String(separateForwarding);
  dom.querySelector('#engineering-main').dataset.auxiliaryEquipment=String(callbacks.context?.business==='auxiliary'&&view==='equipment');
  const forwardingView = dom.querySelector('#engineering-forwarding-view');
  const forwardingParent = dom.querySelector('#engineering-forward-details');
  if (separateForwarding && forwardingView.parentNode !== dom.querySelector('#engineering-main')) dom.querySelector('#engineering-main').append(forwardingView);
  if (!separateForwarding && forwardingView.parentNode !== forwardingParent) forwardingParent.append(forwardingView);
  if (single && setupRoot.parentNode !== dom.querySelector("#engineering-main"))
    dom.querySelector("#engineering-main").insertBefore(setupRoot, dom.querySelector("#engineering-advanced-details"));
  const advanced = dom.querySelector('#engineering-advanced-details');
  if (state.engineering.inlineAdvancedSingle !== single) { advanced.open = !single; state.engineering.inlineAdvancedSingle = single; }
  advanced.hidden = single;
  const advancedSummary=advanced.querySelector(':scope > summary');
  if(advancedSummary)advancedSummary.textContent='高级配置与核查';
  dom.querySelector("#engineering-panel").classList.toggle("pc-single-engineering", single);
  dom.querySelector('#engineering-setup-root').hidden = view !== 'setup';
  dom.querySelector('#engineering-layout').hidden = view === 'setup';
  dom.querySelector("#engineering-main").setAttribute("data-identity-view", String(view === "users"));
  dom.querySelector("#engineering-main").setAttribute("data-screen-view", String(callbacks.context?.business === 'central' && view === 'screens'));
  dom.querySelector("#engineering-main").setAttribute("data-project-choice", String(state.engineering.projects.length > 1 || !!state.engineering.projectCursor));
  if (state.engineering.renderedView !== view) {
    const main = dom.querySelector("#engineering-main");
    main.scrollTop = 0;
    main.scrollLeft = 0;
    state.engineering.renderedView = view;
  }
  for (const id of engineeringViews) {
    dom.querySelector(`#engineering-${id}-view`).hidden = id !== view;
    dom.querySelector(`#engineering-nav-${id}`).setAttribute("aria-current", id === view && currentPath === '/engineering' ? "page" : "false");
  }
  dom.querySelector('#engineering-nav-setup').setAttribute('aria-current', view === 'setup' && currentPath === '/engineering' ? 'page' : 'false');
  const backupNav = dom.querySelector('#engineering-nav-backup');
  backupNav.hidden = !singlePageEngineering() || !activeModules.has('configuration');
  backupNav.setAttribute('aria-current', view === 'backup' && currentPath === '/engineering' ? 'page' : 'false');
  const published = state.engineering.browsingPublished;
  const setupLocked = firstSetupLocked();
  callbacks.context?.setWorkspaceNavigationLock?.(setupLocked);
  const moreSettings=dom.querySelector('#engineering-other-settings');
  if(setupLocked) moreSettings.open=false;
  moreSettings.querySelector('summary').setAttribute('aria-disabled',String(setupLocked));
  moreSettings.querySelector('summary').title=setupLocked?'请先完成并生成工程':'';
  dom.querySelector('#engineering-main').setAttribute('data-published-view', String(published));
  for (const id of ['forwarding', 'control', 'alarms', 'screens', 'publication'])
    dom.querySelector(`#engineering-nav-${id}`).hidden = published && id !== 'publication'
      && !(singlePageEngineering() && ['alarms','control'].includes(id));
  if (callbacks.context?.localForward) {
    dom.querySelector('#engineering-nav-publication').hidden = true;
    dom.querySelector('#engineering-nav-users').hidden = true;
  }
  if (callbacks.context?.business === 'central') dom.querySelector('#engineering-nav-screens').hidden = false;
  dom.querySelector('#engineering-nav-publication').querySelector('span').textContent = published ? '发布状态核查' : '检查与发布';
  dom.querySelector('#publication-flow-panel').hidden = !!state.engineering.partitionPublication || hasBundlePublication({actorUserId:state.session?.user?.userId,projectId:state.engineering.selectedProjectId}) || published && !state.engineering.flow.task;
  dom.querySelector('#publication-flow-title').textContent = published && !state.engineering.flow.task ? '发布状态核查' : '发布配置';
  dom.querySelector('#engineering-nav-setup').hidden = published;dom.querySelector('#engineering-nav-setup').disabled=state.engineering.pendingEdits&&!canPromptForwardingLeave()||simpleFlowLocked();
  if (published && ['overview', 'acquisition', 'equipment'].includes(view) && !(callbacks.context?.business==='auxiliary'&&view==='equipment')) {
    dom.querySelector('#engineering-overview-view').hidden = false;
    dom.querySelector('#engineering-acquisition-view').hidden = true;
    dom.querySelector('#engineering-equipment-view').hidden = true;
  }
  for (const [id, capability] of Object.entries(engineeringCapabilities)) {
    const nav = dom.querySelector(`#engineering-nav-${id}`);
    if (!activeModules.has(capability)) nav.hidden = true;
    nav.disabled = !canSelectEngineeringView(id);
    if(id==='forwarding')renderForwardingEntryReason(nav);
  }
  if (callbacks.context?.business === 'central' && !activeModules.has('configuration')) dom.querySelector('#engineering-nav-screens').hidden = true;
  dom.querySelector('#engineering-nav-placement').hidden=['central','auxiliary'].includes(callbacks.context?.business)||!activeModules.has('equipment');
  if(callbacks.context?.business==='auxiliary'){dom.querySelector('#engineering-nav-equipment span').textContent='设备配置';dom.querySelector('#engineering-equipment-view').setAttribute('aria-label','设备配置');}
  if(callbacks.context?.business==='central')dom.querySelector('#engineering-nav-acquisition').hidden=!activeModules.has('acquisition');
  for (const id of ['acquisition', 'forwarding'])
    dom.querySelector(`#engineering-nav-${id}`).querySelector('span').textContent = callbacks.context?.business === 'central' && id === 'acquisition' ? '历史采集配置' : configurationSectionLabels[id];
  const pointSummary=dom.querySelector('#engineering-point-details').querySelector('summary');
  pointSummary.textContent=callbacks.context?.business==='central'?'历史数据':'点位维护与输入绑定';
  pointSummary.hidden=callbacks.context?.business==='central';
  if(callbacks.context?.business==='central') dom.querySelector('#engineering-nav-setup span').textContent='采集配置';
  if(callbacks.context?.business==='central') dom.querySelector('#engineering-nav-screens span').textContent='接线图配置';
  if (singlePageEngineering()) {
    for (const id of ['overview','acquisition','forwarding','publication']) dom.querySelector(`#engineering-nav-${id}`).hidden=true;
    if(callbacks.context?.business==='forward') for(const id of ['control','alarms','equipment','screens','placement']) dom.querySelector(`#engineering-nav-${id}`).hidden=true;
    dom.querySelector('#engineering-nav-setup').hidden=false;
    dom.querySelector('#engineering-nav-setup span').textContent='采集配置';
    if(activeModules.has('forwarding')) dom.querySelector('#engineering-nav-forwarding').hidden=false;
    if(callbacks.context?.business==='central')dom.querySelector('#engineering-nav-acquisition').hidden=!activeModules.has('acquisition');
  }
  moreSettings.hidden = !moreSettings.querySelector(':scope > button:not([hidden])');
  if (single) {
    setupRoot.hidden = false;
    dom.querySelector('#engineering-layout').hidden = false;
    if (engineeringSidebar) engineeringSidebar.hidden = false;
    for (const id of engineeringViews) dom.querySelector(`#engineering-${id}-view`).hidden = true;
    dom.querySelector('#engineering-acquisition-view').hidden = true;
    dom.querySelector('#engineering-forwarding-view').hidden = true;
    dom.querySelector('#engineering-point-details').hidden = true;
    dom.querySelector('#engineering-forward-details').hidden = true;
    if(separateForwarding){setupRoot.hidden=true;forwardingView.hidden=false;}
    const presentation=publicationPresentation(state.engineering.flow,{view:state.engineering.view,showOriginal:state.engineering.showOriginalPublication,showCompleted:state.engineering.showCompletedPublication});
    const automaticPublish=['preparing','review','submitting','publishing','completed'].includes(state.engineering.flow.phase)&&!!state.engineering.flow.publishClick||state.engineering.flow.enterRuntimeOnComplete&&['publishing','completed'].includes(state.engineering.flow.phase);
    const showPublication=view!=='backup'&&!state.engineering.flow.inline&&((presentation.visible&&!automaticPublish)||(state.engineering.partitionPublication&&state.engineering.view==='publication'));
    const focusPublication=showPublication&&callbacks.context?.business==='forward'&&presentation.focused;
    setupRoot.hidden=focusPublication||separateForwarding;
    dom.querySelector('#engineering-advanced-details').hidden=true;
    if(callbacks.context?.business==='forward'){
      dom.querySelector('#publication-flow-title').textContent=presentation.title;
      dom.querySelector('#publication-flow-description').textContent=presentation.description;
    }
    dom.querySelector('#engineering-publication-view').hidden = !showPublication;
    if(showPublication&&state.engineering.view==='publication'&&state.engineering.flow.phase!=='completed'&&!state.engineering.inlinePublicationVisible) window.requestAnimationFrame(()=>{if(!disposed)openInlineSection('publication');});
    state.engineering.inlinePublicationVisible=showPublication;
  } else {
    if(singlePageEngineering()&&engineeringSidebar)engineeringSidebar.hidden=false;
    for (const id of ['engineering-point-details','engineering-forward-details']) {const element=dom.querySelector(`#${id}`);element.hidden=false;element.open=true;}
    if(callbacks.context?.business==='central')dom.querySelector('#engineering-point-details').hidden=view!=='acquisition';
  }
}
function engineeringPendingChanged(pending, source = "acquisition") {
  const data = state.engineering;
  data.pendingSources[source] = pending;
  data.pendingSources.equipmentOperation=findPendingEquipmentOperations({actorUserId:state.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.equipmentRevisionId}).length>0;
  const anyPending = Object.values(data.pendingSources).some(Boolean);
  // A restored equipment operation can mount while the simple setup view is
  // visible. Show its existing verification controls before pending edits lock
  // the setup's detailed-entry button. This navigation issues no mutation.
  const revealOriginal = pending && ["equipment", "publication"].includes(source) && !(source==='publication'&&data.flow.inline) && data.view === "setup";
  if (revealOriginal) data.view = source;
  if (data.pendingEdits === anyPending && !revealOriginal) return;
  data.pendingEdits = anyPending;
  if (!anyPending) retirePublishedDraft();
  renderEngineering();
  if(!anyPending)void Promise.resolve().then(enterPublishedRuntime);
}
function retirePublishedDraft() {
  const data = state.engineering;
  if (!data.sealedRevisionId || data.pendingEdits) return;
  const revisionId = data.sealedRevisionId;
  for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
    if (data[`${editor}RevisionId`] === revisionId) {
      data[`${editor}RevisionId`] = "";
      data[`${editor}RefreshVersion`]++;
    }
  }
  data.sealedRevisionId = "";
  data.draftCreateMessage = `修订 ${revisionId} 已发布；后续修改请从已发布版本创建新草稿。`;
}
function buildDraftScope(data){
  const actor=state.session?.user?.userId,projectId=data.selectedProjectId,revisionId=data.channelRevisionId;
  if(currentPath!=='/engineering'||callbacks.context?.business!=='auxiliary'||!actor||!revisionId
      ||data.browsingPublished||revisionId!==data.equipmentRevisionId
      ||!activeModules.has('configuration')||!activeModules.has('equipment')
      ||!data.projects.some(project=>project.projectId===projectId&&!project.activeRevisionId&&['active','pending_activation'].includes(project.status)))return null;
  return {actor,projectId,revisionId};
}
function resumeAuxiliaryBuild(data){
  if(!data.resumeBuildDraft||data.view!=='setup'||data.targetView||data.openReference||data.pendingEdits
      ||data.loadingProjects||!data.flow.restored||data.flow.task||data.flow.publishDenied||data.flow.phase!=='idle')return;
  const scope=buildDraftScope(data),setup=data.setupGeneration;
  if(!scope||scope.revisionId!==data.resumeBuildDraft||setup?.projectId!==scope.projectId||setup.revisionId!==scope.revisionId
      ||!canSelectEngineeringView('equipment'))return;
  data.resumeBuildDraft='';
  const tab=resumedBuildTab(scope,setup);
  if(tab){data.buildEquipmentTab=tab;data.view='equipment';}
}
function renderEngineering() {
  if (disposed) return;
  const data = state.engineering;
  const screenOperations=callbacks.context?.localForward?[]:findScreenBatches({actorUserId:state.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.screenRevisionId});
  const equipmentOperations=callbacks.context?.localForward?[]:findPendingEquipmentOperations({actorUserId:state.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.equipmentRevisionId});
  data.pendingSources.screenBatch=screenOperations.length>0;
  data.pendingSources.equipmentOperation=equipmentOperations.length>0;
  data.pendingEdits=Object.values(data.pendingSources).some(Boolean);
  if(screenOperations.length){data.screenRevisionId=screenOperations[0].revisionId;data.view=callbacks.context?.business==='central'?'screens':'setup';data.browsingPublished=false;}
  else if(equipmentOperations.length){
    const revision=equipmentOperations[0].revisionId;
    if(data.view==='screens')data.screenRevisionId=revision;
    else {data.equipmentRevisionId=revision;data.view='equipment';}
    data.browsingPublished=false;
  }
  resumeAuxiliaryBuild(data);
  if (singlePageEngineering() && sharedEngineeringView(data.view)) data.view = singlePageView(data.view,callbacks.context?.business);
  const select = dom.querySelector("#project-select");
  select.replaceChildren();
  for (const project of data.projects) {
    const option = document.createElement("option");
    option.value = project.projectId;
    const duplicateName = data.projects.filter(item => item.name === project.name).length > 1;
    option.textContent = duplicateName ? `${project.name} (${project.projectId})` : project.name;
    option.title = project.projectId;
    select.append(option);
  }
  select.value = data.selectedProjectId;
  select.disabled = data.projects.length === 0 || data.loadingProjects || data.pendingEdits;
  dom.querySelector("#project-directory-message").textContent = data.message;
  const moreProjects = dom.querySelector("#load-more-projects");
  moreProjects.hidden = data.loaded || data.loadingProjects;
  moreProjects.disabled = data.loadingProjects || data.pendingEdits;
  moreProjects.textContent = "重新读取工程状态";

  dom.querySelector("#publication-task-button").disabled =
    !data.selectedProjectId || data.loadingPublication;
  const selectedProject = data.projects.find(item =>
    item.projectId === data.selectedProjectId);
  const canEditProject = selectedProject && ["active", "pending_activation"].includes(selectedProject.status);
  const flowLocked = simpleFlowLocked(data);
  const canCreate = canEditProject && !data.pendingEdits && !flowLocked && !data.discoveringDrafts;
  select.disabled ||= flowLocked || data.creatingDraft || data.discoveringDrafts;
  dom.querySelector("#draft-create-id").disabled = data.pendingEdits || data.creatingDraft;
  dom.querySelector("#draft-create-note").disabled = data.pendingEdits || data.creatingDraft;
  dom.querySelector("#engineering-active-revision").textContent = selectedProject?.activeRevisionId || "尚未发布";
  dom.querySelector("#engineering-draft-revision").textContent = data.sealedRevisionId
    ? `${data.sealedRevisionId}（已发布，当前编辑未提交）` : data.channelRevisionId || "未选择";
  dom.querySelector("#engineering-node-status").textContent = "待核验";
  dom.querySelector("#engineering-project-stage").textContent = data.channelRevisionId ? "工程草稿" : "未选草稿";
  if (ui?.icons) {
    for (const [id, name] of [["setup", "devices"], ["acquisition", "devices"], ["forwarding", "forward"], ["publication", "check"], ["settings", "gear"], ["back", "back"], ["notice", "info"], ["draft-close", "close"]]) {
      dom.querySelector(`#engineering-icon-${id}`).src = ui.icons[name];
    }
  }
  renderEngineeringView();
  dom.querySelector("#engineering-back-button").disabled = data.pendingEdits && !canPromptForwardingLeave();
  if (data.draftPanelRevision !== data.channelRevisionId) {
    dom.querySelector("#engineering-draft-selector").open = false;
    data.draftPanelRevision = data.channelRevisionId;
  }
  dom.querySelector("#draft-create-button").disabled =
    !canCreate || data.creatingDraft;
  dom.querySelector("#draft-find-button").disabled =
    !canCreate || data.creatingDraft;
  dom.querySelector("#draft-create-message").textContent = data.draftCreateMessage;
  const projectId = data.selectedProjectId;
  const epoch = state.epoch;
  const current = () => state.epoch === epoch && state.engineering.selectedProjectId === projectId;
  const buildActor=state.session?.user?.userId;
  const canUseBuildPath=()=>current()&&data===state.engineering&&state.session?.user?.userId===buildActor
    &&currentPath==='/engineering'&&callbacks.context?.business==='auxiliary'
    &&activeModules.has('configuration')&&activeModules.has('equipment')
    &&data.projects.some(project=>project.projectId===projectId&&!project.activeRevisionId&&['active','pending_activation'].includes(project.status))
    &&!data.browsingPublished;
  const sameBuildDraft=revisionId=>!!revisionId&&revisionId===data.channelRevisionId&&revisionId===data.equipmentRevisionId;
  const buildGenerated=revisionId=>data.setupGeneration?.projectId===projectId
    &&data.setupGeneration?.revisionId===revisionId&&data.setupGeneration.generated;
  const changed = (source, revisionId, options = {}) => {
    if (current() && state.engineering[`${source}RevisionId`] === revisionId) {
      draftChanged(source, revisionId, options);
      if (options.resultUnknown) data.editingMessage = "画面保存结果待核验，请重新读取草稿；发布检查需要重新执行。";
      renderEngineering();
    }
  };
  ui?.updateProjectSetup?.({
    business:callbacks.context?.business, localForward:!!callbacks.context?.localForward, patrolUdpSimulation:callbacks.context?.patrolUdpSimulation, actorUserId:state.session?.user?.userId,
    buildPath:canUseBuildPath(),
    buildPublishing:!!data.flow.openMonitor&&data.flow.phase!=='idle',
    canOpenBuildEquipment:canUseBuildPath()&&canSelectEngineeringView('equipment'),
    openBuildEquipment:revisionId=>{
      if(!canUseBuildPath()||data.view!=='setup'||!sameBuildDraft(revisionId)||data.pendingEdits
          ||!canSelectEngineeringView('equipment')||!buildGenerated(revisionId))return;
      selectEngineeringView('equipment');
    },
    buildStationRequested:data.buildStationRequest?.projectId===projectId&&data.buildStationRequest?.revisionId===data.channelRevisionId,
    takeBuildStationRequest:revisionId=>{
      if(!canUseBuildPath()||data.view!=='setup'||!sameBuildDraft(revisionId)||data.buildStationRequest?.projectId!==projectId
          ||data.buildStationRequest?.revisionId!==revisionId||!canSelectEngineeringView('setup'))return false;
      data.buildStationRequest=null;
      return true;
    },
    canOpenEquipment:activeModules.has('equipment'), canOpenForwarding:activeModules.has('forwarding'), canOpenScreens:activeModules.has('screens'),
    singlePage:singlePageEngineering(), refreshVersion:data.setupExternalVersion||0,
    publicationPhase:data.flow.phase, publicationDenied:!!data.flow.publishDenied,
    publicationProgress:data.flow.inline ? (data.flow.partitionProgress || (!['idle','restoring'].includes(data.flow.phase) ? {phase:data.flow.phase==='completed'?'confirming':data.flow.phase,message:data.flow.message} : data.flow.inputProgress)) : null,
    onPublicationProgress:value=>{if(!current())return;data.flow.inputProgress=value;if(value){data.flow.inline=true;data.view='setup';}renderEngineering();},
    onPublicationDetails:data.flow.phase==='completed' ? ()=>{if(!current())return;data.showCompletedPublication=!data.showCompletedPublication;renderEngineering();} : undefined,
    publicationDetailsVisible:!!data.showCompletedPublication,
    project:selectedProject,projects:data.projects,drafts:data.draftCandidates,draftMore:data.draftNext,revisionId:data.channelRevisionId,csrfToken:state.csrfToken,epoch,
    pointContext:{projectId,localForward:!!callbacks.context?.localForward,csrfToken:state.csrfToken,epoch,activeRevisionId:selectedProject?.activeRevisionId||'',refreshVersion:data.pointRefreshVersion,editable:!!canEditProject&&!data.browsingPublished&&!data.creatingDraft&&!data.sealedRevisionId&&!flowLocked&&!data.discoveringDrafts,onSessionExpired:commonExpired,onChanged:revisionId=>changed('point',revisionId)},
    backupOnly:data.view==='backup',
    visible:['setup','backup'].includes(data.view)&&currentPath==='/engineering',loading:data.loadingProjects||data.discoveringDrafts,
    locked:flowLocked||data.creatingDraft||Object.entries(data.pendingSources).some(([key,value])=>key!=='setup'&&value),setupNavigationLocked:firstSetupLocked(),directoryMessage:data.message,
    runtimeReference:data.runtimeReference,onReturnRuntime:()=>openProjectRuntime(projectId),
    publicationRecovery:(data.flow.task && data.flow.phase!=='completed') || data.flow.publishDenied || ['restoring','restore_error'].includes(data.flow.phase)
      ? {publicationId:data.flow.task?.publicationId, message:data.flow.publishDenied ? publicationDeniedMessage : data.flow.message, phase:data.flow.publishDenied ? 'read_denied' : data.flow.phase,
          revisionId:data.flow.task?.revisionId, nodeId:data.flow.task?.nodeId, nodeOffline:!!data.flow.nodeOffline,
          canCancel:data.flow.task?.status==='pending_authorization'&&!data.flow.dispatchAttempted&&!data.flow.publishDenied&&!['restoring','cancelling','preparing','submitting','publishing','waiting','unknown'].includes(data.flow.phase),
          status:publicationStatusNames[data.flow.task?.status] || '待核验'} : null,
    onSessionExpired:commonExpired,onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'setup');},
    onRecoverBackup:()=>{if(current()&&currentPath==='/engineering'&&data.view==='setup'&&!data.pendingEdits){data.view='backup';renderEngineering();}},
    onSetupRead:result=>{
      if(!current()||result.revisionId!==data.channelRevisionId)return;
      const next={projectId,revisionId:result.revisionId,generated:!!result.generated,screenCount:result.screenCount};
      const previous=data.setupGeneration;
      if(previous?.projectId===projectId&&previous.revisionId===next.revisionId&&previous.generated===next.generated&&previous.screenCount===next.screenCount)return;
      data.setupGeneration=next;renderEngineering();
    },
    onCommitted:result=>{
      if(!current())return;
      if(result.restoredFromBackup){
        data.browsingPublished=false;
        data.editingRequested=true;
        data.draftsLoaded=false;
      }
      if(result.generated||result.restoredFromBackup)data.setupGeneration={projectId,revisionId:result.revisionId,generated:!!result.generated};
      data.setupReviewNotes={revisionId:result.revisionId,rowVersion:result.revisionRowVersion,notes:result.reviewNotes||[]};
      for(const editor of ['channel','point','binding','screen','alarm','equipment','forwarding','control']){data[`${editor}RevisionId`]=result.revisionId;data[`${editor}RefreshVersion`]++;}
      selectedProject.name=result.projectName;
      data.savedChangeKinds=callbacks.context?.business==='forward'
        ? ['channel','point',...(result.forwardingSaved?['forwarding']:[])]
        : ['channel','point','equipment','screen'];
      dom.querySelector('#publication-create-revision').value=result.revisionId;dom.querySelector('#draft-create-id').value=result.revisionId;
      data.flow.phase='idle';if(!data.flow.publishDenied)data.flow.message='';data.flow.review=null;clearPublicationSource();renderEngineering();
    },
    onAdvanced:view=>{if(!current()||!canSelectEngineeringView(view))return;data.view=view;renderEngineering();if(singlePageEngineering())openInlineSection(view);},
    onCancelPublication:()=>{if(current())void cancelPendingPublication();},
    onPublicationRecovery:()=>{if(!current())return;if(data.flow.phase==='restore_error'||data.flow.publishDenied){void restoreSimplePublication();return;}if(data.flow.inline){if(data.partitionContinue&&data.partitionPublication){data.partitionContinue();return;}if(data.flow.phase==='unknown')void reconcileSimplePublication();else if(data.flow.task&&data.flow.phase==='waiting'){data.flow.polls=0;data.flow.pollFailures=0;data.flow.startedAt=Date.now();void pollSimplePublication();}else void publishSimpleConfiguration(undefined,{openMonitor:data.flow.openMonitor});return;}data.showOriginalPublication=true;data.showCompletedPublication=true;data.view='publication';renderEngineering();if(singlePageEngineering())openInlineSection('publication');if(['pending','review'].includes(data.flow.phase))void publishSimpleConfiguration();},
    onPublish:target=>{if(current()){if(target)data.flow.runtimeTarget=target;void publishSimpleConfiguration();}},
    onGenerateAndRun:(revisionId,target)=>{
      if(!current())return;data.flow.inline=true;data.flow.runtimeTarget=target||data.flow.runtimeTarget;data.flow.inputProgress=null;
      // Only this explicit Publish action may continue from preparation to dispatch.
      window.setTimeout(()=>{if(current())void publishSimpleConfiguration(revisionId);},0);
    },
    onLocalSaveApplied:()=>{if(current()&&callbacks.context?.localForward)openProjectRuntime(projectId,{realtime:true});},
    onSelectDraft:async draft=>{const backup=data.view==='backup';await selectEngineeringDraft(draft,backup?'backup':undefined);if(current()&&!backup){data.view=data.targetView||(data.runtimeReference?.destinationId?'forwarding':'setup');renderEngineering();if(data.view==='forwarding'&&singlePageEngineering())openInlineSection('forwarding');}},
    onMoreDrafts:()=>void discoverEngineeringDrafts(true),
    onStartEditing:async()=>{await startSimpleEditing();if(current()){data.view='setup';renderEngineering();}},
    onRuntime:availableRuntimeEntry()?()=>{if(current())openProjectRuntime(projectId);}:undefined,
    onProjectChange:id=>{if(!current()||data.pendingEdits)return;const select=dom.querySelector('#project-select');select.value=id;select.dispatchEvent(new Event('change'));}
  });
  ui?.updatePublishedConfiguration?.({
    business:callbacks.context?.business,
    project:selectedProject, epoch, draftRevisionId:data.channelRevisionId, hasDrafts:!!data.draftCandidates.length,
    onReturn:()=>returnToAuxiliaryDevice(data.openReference),openReference:data.openReference,section:data.view, visible:data.browsingPublished&&['overview','acquisition','equipment'].includes(data.view)&&!(callbacks.context?.business==='auxiliary'&&data.view==='equipment')&&currentPath==='/engineering',
    onSessionExpired:commonExpired, onRefreshProject:()=>{if(current())void loadProjects(false);},
    onSection:view=>{if(current()&&canSelectEngineeringView(view)){data.view=view;renderEngineering();}},
    onRuntime:availableRuntimeEntry()?()=>{if(current())openProjectRuntime(projectId);}:undefined
  });
  function commonExpired(){if(current())expireSession();}
  const commonContext = {projectId, actorUserId:state.session?.user?.userId,
    csrfToken: state.csrfToken, epoch: state.epoch, editable: !!canEditProject && !data.browsingPublished && !data.creatingDraft && !data.sealedRevisionId && !flowLocked && !data.discoveringDrafts,
    activeRevisionId: selectedProject?.activeRevisionId,
    onSessionExpired: () => {if (current()) expireSession();}};
  const partitioned=data.partitionPublication||hasBundlePublication(commonContext);
  if(partitioned&&!data.partitionPublication){try{const saved=readBundlePublication(commonContext);if(saved?.autoRuntime){data.flow.inline=true;data.flow.runtimeTarget=saved.runtimeTarget||null;}}catch{}}

  const batchRoot=dom.querySelector('#publication-batch-root'),advancedPublication=dom.querySelector('#publication-advanced');
  if(partitioned){if(data.flow.inline)dom.querySelector('#engineering-setup-root').after(batchRoot);else advancedPublication.before(batchRoot);dom.querySelector('#publication-flow-panel').hidden=true;}
  else if(batchRoot.parentNode!==advancedPublication)advancedPublication.prepend(batchRoot);
  ui?.updatePublicationBatch?.({...commonContext,business:callbacks.context?.business,revisionId:data.channelRevisionId,
    partitioned,publishRequest:data.partitionPublishRequest||0,
    visible:partitioned&&currentPath==='/engineering'||data.view==='publication'&&currentPath==='/engineering',
    hidden:partitioned&&(data.flow.inline||data.view!=='publication'),
    runtimeTarget:data.flow.runtimeTarget,
    onProgress:(progress,continueOriginal)=>{if(current()&&data.flow.inline){data.partitionContinue=continueOriginal;data.flow.partitionProgress=progress;renderEngineering();}},
    onAttention:()=>{if(current()){if(!data.flow.inline)data.view='publication';renderEngineering();}},
    onReturn:()=>{data.partitionPublication=false;data.partitionPublishRequest=0;data.view='setup';renderEngineering();},
    onRuntime:()=>openProjectRuntime(projectId,{overview:true}),
    locked:Object.entries(data.pendingSources).some(([source,pending])=>source!=='publication'&&pending)||data.creatingDraft||data.discoveringDrafts,
    onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'publication');},
    onCommitted:(value,{autoEnter=false,runtimeTarget=null}={})=>{if(current()&&value.status==='ready'&&value.runtimeReady){
      data.sealedRevisionId=value.revisionId;retirePublishedDraft();data.partitionPublishRequest=0;
      if(autoEnter){data.flow.enterRuntimeOnComplete=true;void completePublicationRuntime(value,runtimeTarget||data.flow.runtimeTarget);}
    }}});
  ui?.updateAcquisition({
    visible:data.view==='acquisition'&&!data.browsingPublished&&currentPath==='/engineering',
    singlePage:singlePageEngineering(),
    historyVisible:['central','auxiliary'].includes(callbacks.context?.business)&&data.view==='acquisition'&&!data.browsingPublished&&currentPath==='/engineering',
    inlineLocked:singlePageEngineering()&&Object.entries(data.pendingSources).some(([owner,pending])=>owner!=="acquisition"&&pending),
    onPublish:()=>{if(!data.pendingEdits&&!simpleFlowLocked()){void publishSimpleConfiguration();}},
    channel: {...commonContext, revisionId: data.channelRevisionId,
      refreshVersion: data.channelRefreshVersion, onChanged: revisionId => changed('channel', revisionId)},
    point: {...commonContext, business:callbacks.context?.business, revisionId: data.pointRevisionId,
      refreshVersion: data.pointRefreshVersion, onChanged: revisionId => changed('point', revisionId)},
    binding: {...commonContext, revisionId: data.bindingRevisionId,
      refreshVersion: data.bindingRefreshVersion, onChanged: revisionId => changed('binding', revisionId)},
    onPendingChange: engineeringPendingChanged,
    editingNotice: data.sealedRevisionId ? '当前修订已发布，未提交的编辑已保留。请取消当前编辑，再从已发布版本创建新草稿。' : ''});
  ui?.updateAlarms?.({...commonContext, business:callbacks.context?.business, revisionId: data.alarmRevisionId,
    refreshVersion: data.alarmRefreshVersion, visible: data.view === "alarms",
    onPendingChange: pending => engineeringPendingChanged(pending, "alarms"), onChanged: revisionId => changed("alarm", revisionId)});
  ui?.updateForwarding?.({...commonContext, business:callbacks.context?.business, localForward:!!callbacks.context?.localForward, publicationDenied:!!data.flow.publishDenied, runtimeReference:data.runtimeReference,onReturnRuntime:()=>openProjectRuntime(projectId), editable:commonContext.editable&&(!singlePageEngineering()||!Object.entries(data.pendingSources).some(([owner,pending])=>owner!=="forwarding"&&pending)), actorUserId: state.session?.user?.userId, revisionId: data.forwardingRevisionId,
    registerLeaveHandler: handler => {if(current())forwardingLeaveHandler=handler;},
    refreshVersion: data.forwardingRefreshVersion, visible: data.view === "forwarding",
    onPublish: revisionId=>{if(current())window.setTimeout(()=>{if(current())void publishSimpleConfiguration(revisionId);},0);},
    onPendingChange: pending => engineeringPendingChanged(pending, "forwarding"), onChanged: revisionId => changed("forwarding", revisionId)});
  ui?.updateControl?.({...commonContext, business:callbacks.context?.business, actorUserId: state.session?.user?.userId, revisionId:data.controlRevisionId,controlSection:data.controlSection||'actions',
    controlSectionLocked:data.pendingEdits||simpleFlowLocked(),onControlSectionChanged:section=>{
      if(!current()||callbacks.context?.business!=='auxiliary'||data.pendingEdits||simpleFlowLocked()||!['actions','lighting'].includes(section))return;
      data.controlSection=section;renderEngineering();
    },
    refreshVersion:data.controlRefreshVersion, visible:data.view==="control", onPendingChange:pending=>engineeringPendingChanged(pending,"control"),onChanged:revisionId=>changed("control",revisionId)});
  const auxiliaryEquipmentReadOnly=callbacks.context?.business==='auxiliary'&&!!selectedProject?.activeRevisionId&&(data.browsingPublished||!data.equipmentRevisionId);
  const equipmentPublishActor=state.session?.user?.userId;
  const canEnableEquipment=()=>current()&&data===state.engineering&&state.session?.user?.userId===equipmentPublishActor&&callbacks.context?.business==='auxiliary'&&currentPath==='/engineering'&&data.view==='equipment'
    &&activeModules.has('configuration')&&activeModules.has('equipment')&&['active','pending_activation'].includes(data.projects.find(p=>p.projectId===projectId)?.status)&&!data.browsingPublished
    &&!!data.equipmentRevisionId&&data.equipmentRevisionId===data.channelRevisionId&&!data.sealedRevisionId
    &&!data.creatingDraft&&!data.discoveringDrafts&&!data.loadingProjects&&!simpleFlowLocked()&&!legacyPublicationBusy(data)&&!data.flow.publishDenied
    &&!Object.entries(data.pendingSources).some(([owner,pending])=>owner!=='equipment'&&pending);
  ui?.updateEquipment?.({...commonContext, business:callbacks.context?.business, actorUserId: state.session?.user?.userId, revisionId: auxiliaryEquipmentReadOnly?selectedProject.activeRevisionId:data.equipmentRevisionId,
    buildPath:canUseBuildPath()&&sameBuildDraft(data.equipmentRevisionId)&&!!buildGenerated(data.equipmentRevisionId),
    canOpenBuildSetup:canUseBuildPath()&&canSelectEngineeringView('setup'),
    onBuildTabChange:tab=>{
      if(!canUseBuildPath()||data.view!=='equipment'||!buildGenerated(data.equipmentRevisionId))return;
      data.buildEquipmentTab=tab;
      rememberBuildStep(buildDraftScope(data),tab);
    },
    openBuildSetup:(revisionId,step)=>{
      if(!canUseBuildPath()||data.view!=='equipment'||!sameBuildDraft(revisionId)||data.pendingEdits
          ||!canSelectEngineeringView('setup')||![1,2].includes(step))return;
      data.buildStationRequest=step===1?{projectId,revisionId}:null;
      openSetupView();
    },
    canPublish:canEnableEquipment(),onPublish:callbacks.context?.business==='auxiliary'?revisionId=>{
      if(!canEnableEquipment()||data.pendingEdits||revisionId!==data.equipmentRevisionId)return;
      // Leave React's save-completion effect before switching mounted editors.
      window.setTimeout(()=>{if(canEnableEquipment()&&!data.pendingEdits&&revisionId===data.equipmentRevisionId)void publishSimpleConfiguration(revisionId,{openMonitor:true});},0);
    }:undefined,
    readOnly:auxiliaryEquipmentReadOnly,canStartEditing:!!canEditProject&&!data.pendingEdits&&!flowLocked,onStartEditing:()=>{data.targetView='equipment';void startSimpleEditing();},initialTab:data.openReference?.target==='placement'?'location':buildDraftScope(data)?data.buildEquipmentTab:'config',onReturn:()=>returnToAuxiliaryDevice(data.openReference),
    openReference:data.openReference,refreshVersion: data.equipmentRefreshVersion, visible: (!data.browsingPublished||callbacks.context?.business==='auxiliary')&&data.view === "equipment"&&currentPath==='/engineering',
    onPendingChange: pending => engineeringPendingChanged(pending, "equipment"), onChanged: revisionId => changed("equipment", revisionId),
    onPolicyChanged: (revisionId, kind) => changed(kind === "alarm" ? "alarm" : "point", revisionId),
    onPolicyRefreshed: revisionId => changed("equipment", revisionId, {reconciled: true})});
  ui?.updateIdentity?.({business:callbacks.context?.business,projectId, csrfToken: state.csrfToken, epoch: state.epoch, actorId: state.session?.user?.userId, activeRevisionId: selectedProject?.activeRevisionId,
    visible: currentPath === "/engineering" && data.view === "users", onSessionExpired: () => {if (current()) expireSession();},
    onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
  ui?.updateEquipmentPlacement?.({...commonContext,business:callbacks.context?.business,project:selectedProject,revisionId:callbacks.context?.business==='central'?'':data.screenRevisionId,readOnly:data.browsingPublished,canStartEditing:!!canEditProject,
    pending:!!data.pendingSources.placement,openReference:data.openReference,visible:callbacks.context?.business!=='central'&&data.view==='placement'&&currentPath==='/engineering',locked:flowLocked||data.creatingDraft||data.discoveringDrafts||Object.entries(data.pendingSources).some(([key,value])=>key!=='placement'&&value),
    onStartEditing:()=>{data.targetView='placement';void startSimpleEditing();},onReturn:()=>{if(!data.pendingEdits&&!simpleFlowLocked())returnToAuxiliaryDevice(data.openReference);},
    onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'placement');},onSaved:()=>{if(current()){draftChanged('screen',data.screenRevisionId);renderEngineering();}}});
  ui?.updateScreens?.({...commonContext, business:callbacks.context?.business, actorUserId:state.session?.user?.userId, revisionId: callbacks.context?.business === 'central' && data.browsingPublished ? '' : data.screenRevisionId,
    refreshVersion: data.screenRefreshVersion, visible: data.view === "screens" && currentPath === '/engineering',
    collectorRequest: data.screenCollectorRequest,
    hasSavedDraft: !!data.channelRevisionId || data.draftCandidates.length > 0 || !!data.draftNext,
    chooseDraft: !data.browsingPublished && !data.channelRevisionId && (!!data.draftCandidates.length || !!data.draftNext),
    entryLoading: data.loadingProjects || data.discoveringDrafts || data.creatingDraft,
    canStartEditing: !!canEditProject && activeModules.has('configuration') && activeModules.has('screens') && !data.pendingEdits && !flowLocked && !data.loadingProjects && !data.discoveringDrafts && !data.creatingDraft,
    onStartEditing: () => {
      if (!current() || callbacks.context?.business !== 'central' || !canEditProject || !activeModules.has('configuration') || !activeModules.has('screens') || data.pendingEdits || simpleFlowLocked(data) || data.loadingProjects || data.discoveringDrafts || data.creatingDraft) return;
      data.targetView = 'screens'; data.screenCollectorRequest++;
      void startSimpleEditing();
    },
    onPendingChange: pending => engineeringPendingChanged(pending, "screens"), onChanged: (revisionId, options) => changed("screen", revisionId, options)});
  dom.querySelector("#draft-prepare-check").disabled =
    !canCreate || data.loadingDraftArtifact || data.savingDraftArtifact;
  dom.querySelector("#draft-prepare-save").disabled =
    !canCreate || !data.draftArtifact || (data.draftArtifact.artifactCurrent && !data.runtimeModelFile)
    || data.savingDraftArtifact;
  dom.querySelector("#draft-prepare-save").textContent = data.runtimeModelFile ? "校验并保存高级工件" : "生成节点工件";
  dom.querySelector("#draft-runtime-model").disabled = !canCreate || data.savingDraftArtifact;
  dom.querySelector("#draft-runtime-model-clear").disabled = !data.runtimeModelFile || data.savingDraftArtifact;
  dom.querySelector("#draft-runtime-model-summary").textContent = data.runtimeModelFile
    ? `${data.runtimeModelFile.name} · ${data.runtimeModelFile.size} 字节；工程 ${data.selectedProjectId} / 草稿 ${dom.querySelector("#publication-create-revision").value.trim() || "待填写"} / 节点 ${dom.querySelector("#publication-create-node").value.trim() || "待填写"}。保存将替换该节点完整工件，请核对所有通道与点位。`
    : "未选择文件，使用普通 IEC104 工件生成。";
  dom.querySelector("#draft-prepare-message").textContent = data.draftArtifactMessage;
  dom.querySelector("#publication-source-button").disabled =
    !canCreate || data.loadingPublicationSource || data.creatingPublication;
  dom.querySelector("#publication-create-button").disabled = data.flow.publishDenied ||
    !canCreate || !data.publicationSource || data.creatingPublication;
  dom.querySelector("#publication-create-button").textContent =
    selectedProject?.status === "pending_activation" ? "创建待授权激活任务" : "创建待授权发布任务";
  dom.querySelector("#publication-create-baseline").textContent =
    data.publicationSource
      ? data.publicationSource.activationRequired
        ? "首次激活：当前无已生效版本。"
        : `预期当前已发布版本：${data.publicationSource.expectedActualRevision}`
      : selectedProject?.status === "pending_activation"
        ? "该工程待启用；检查工件后创建独立激活任务。"
        : selectedProject && !canCreate
          ? "该工程当前不能发布。"
        : selectedProject ? "先检查草稿工件以读取当前版本。" : "请先选择工程";
  dom.querySelector("#publication-create-message").textContent =
    data.publicationCreateMessage;
  dom.querySelector("#publication-task-message").textContent =
    data.publicationMessage;
  const detail = dom.querySelector("#publication-task-detail");
  detail.hidden = !data.publication;
  const dispatchButton = dom.querySelector("#publication-dispatch-button");
  dispatchButton.hidden = !data.publication
    || !["pending_authorization", "actual_unknown"].includes(data.publication.status);
  dispatchButton.disabled = data.flow.publishDenied || data.dispatchingPublication || data.loadingPublication;
  dispatchButton.disabled ||= data.pendingEdits || simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts
    || Boolean(data.flow.task && data.flow.task.publicationId === data.publication?.publicationId);
  dispatchButton.textContent = data.dispatchingPublication ? "正在受理…"
    : data.publication?.status === "actual_unknown" ? "核查节点实际配置" : "确认派发此任务";
  if (data.publication) {
    dom.querySelector("#publication-task-status").textContent =
      publicationStatusNames[data.publication.status] || data.publication.status;
    dom.querySelector("#publication-task-revision").textContent =
      data.publication.revisionId;
    dom.querySelector("#publication-task-node").textContent =
      data.publication.nodeId;
    dom.querySelector("#publication-task-updated").textContent =
      data.publication.updatedAt;
  }
  renderSimpleEngineering();
  // Directory reads and legacy task checks can finish after the publication
  // intent is ready. Recheck it when those gates render their settled state.
  if (data.runtimeAfterPublication) void Promise.resolve().then(enterPublishedRuntime);
}

async function loadProjects(append = false, discoverDrafts = true) {
  const data = state.engineering;
  if (data.loadingProjects) return;
  const epoch = state.epoch;
  let finishLoad;
  const loadDone = new Promise(resolve => {finishLoad = resolve;});
  data.projectLoadDone = loadDone;
  data.loadingProjects = true;data.projectLoadError=null;
  data.message = "正在读取授权工程…";
  renderEngineering();
  try {
    if (callbacks.context?.localForward) {
      // These identifiers only key the existing editor's component state; no
      // project, revision, or draft is created or sent to the local service.
      await createLocalForwardClient({csrfToken:state.csrfToken,fetchImpl:fetch,
        isCurrent:()=>epoch===state.epoch&&!disposed}).directory();
      if (epoch !== state.epoch) return;
      data.projects=[{projectId:'local-project',name:'采集转发',status:'active',activeRevisionId:''}];
      data.selectedProjectId='local-project';data.channelRevisionId='local-config';data.forwardingRevisionId='local-config';
      data.browsingPublished=false;if(data.view!=='backup')data.view='setup';data.loaded=true;data.message='';
      return true;
    }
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
      invalidateChangedAuthority(payload.code,{publicationRecovery:true});
      data.projectLoadError={status:response.status,code:payload.code,message:publicError(payload,'工程目录读取失败')};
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
    if (!projects.some(item => item.projectId === data.selectedProjectId) && !data.openReference?.projectId) {
      resetSimpleScope();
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
      clearRuntimeModelFile();
      data.draftCreateSerial++;
      data.creatingDraft = false;
      data.draftCreateMessage = "";
      data.channelRevisionId = "";
      data.channelRefreshVersion++;
      data.pointRevisionId = "";
      data.pointRefreshVersion++;
      data.bindingRevisionId = "";
      data.screenRevisionId = "";
      data.alarmRevisionId = "";
      data.equipmentRevisionId = "";
    data.controlRevisionId = "";
    data.forwardingRevisionId = "";
      data.alarmRefreshVersion++;
    data.equipmentRefreshVersion++;
    data.controlRefreshVersion++;
    data.forwardingRefreshVersion++;
      data.screenRefreshVersion++;
      data.bindingRefreshVersion++;
      dom.querySelector("#draft-prepare-revision-version").value = "";
      dom.querySelector("#draft-prepare-artifact-version").value = "";
      dom.querySelector("#publication-create-source-version").value = "";
      dom.querySelector("#publication-create-artifact-version").value = "";
    }
    data.message = data.openReference?.projectId&&!projects.some(item=>item.projectId===data.selectedProjectId)?"当前授权目录未包含目标工程；请加载更多工程或重新核对访问权限。":projects.length ? "" : "当前没有可读取的工程";
    const selected = projects.find(project => project.projectId === data.selectedProjectId);
    if (data.browsingPublished && selected && !selected.activeRevisionId) {
      data.browsingPublished = false;
      if (data.view !== 'backup' && (callbacks.context?.business !== 'central' || data.view !== 'screens')) data.view = 'setup';
    }
    return true;
  } catch (error) {
    data.projectLoadError={status:error instanceof TypeError?0:502,invalidEvidence:!(error instanceof TypeError),message:error.message};
    if (epoch === state.epoch) data.message = "无法连接工程目录，请重试";
  } finally {
    if (epoch === state.epoch) {
      data.loadingProjects = false;
      renderEngineering();
      if (!callbacks.context?.localForward && discoverDrafts && !append && !data.channelRevisionId && !data.pendingEdits && !simpleFlowLocked(data))
        void discoverEngineeringDrafts();
    }
    if (data.projectLoadDone === loadDone) data.projectLoadDone = null;
    finishLoad();
  }
}


async function loadPublicationTask() {
  const data = state.engineering;
  const legacyTask = data.flow.legacyAwaiting ? data.flow.task : null;
  const publicationId = legacyTask?.publicationId || dom.querySelector("#publication-task-id").value.trim();
  const projectId = data.selectedProjectId;
  if (!projectId || data.loadingPublication) return;
  if (legacyTask && legacyTask.projectId !== projectId) return;
  if (legacyTask) dom.querySelector("#publication-task-id").value = publicationId;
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
    if (epoch !== state.epoch || serial !== data.publicationLookupSerial || projectId !== data.selectedProjectId) return;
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
        || typeof payload.updatedAt !== "string"
        || (legacyTask && (payload.revisionId !== legacyTask.revisionId || payload.nodeId !== legacyTask.nodeId)))
      throw new Error("invalid publication task");
    data.publication = payload;
    data.publicationMessage = payload.status === "actual_unknown"
      ? "节点实际版本待核对，可执行只读核查；核查不会重新激活配置。"
      : payload.status === "completed"
        ? "发布已完成。"
        : "已读取任务的持久状态";
    if (legacyTask && data.flow.legacyAwaiting && data.flow.task === legacyTask) {
      data.flow.legacyAwaiting = false;
      data.flow.client = simpleClient();
      applySimpleTask(payload);
    }
    if (payload.status === "completed") {
      if (payload.revisionId === data.channelRevisionId) {
        data.sealedRevisionId = payload.revisionId;
        retirePublishedDraft();
      }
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

function clearRuntimeModelFile() {
  state.engineering.runtimeModelFile = null;
  dom.querySelector("#draft-runtime-model").value = "";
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
  clearRuntimeModelFile();
  dom.querySelector("#draft-prepare-revision-version").value = "";
  dom.querySelector("#draft-prepare-artifact-version").value = "";
  data.loadingPublicationSource = false;
  data.publicationCreateMessage = "草稿或节点已更改，请重新检查工件。";
  dom.querySelector("#publication-create-source-version").value = "";
  dom.querySelector("#publication-create-artifact-version").value = "";
  renderEngineering();
}

async function createDraftRevision() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const selected = data.projects.find(item => item.projectId === projectId);
  if (!selected || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
  const revisionId = dom.querySelector("#draft-create-id").value.trim();
  const changeNote = dom.querySelector("#draft-create-note").value.trim();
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
    if (data.pendingEdits) {
      data.draftCreateMessage = `草稿 ${revisionId} 已创建；当前编辑已保留，请保存或取消后按 ID 核验以切换。`;
      void loadProjects(false);
      return;
    }
    dom.querySelector("#publication-create-revision").value = revisionId;
    data.channelRevisionId = revisionId;
    data.channelRefreshVersion++;
    data.pointRevisionId = revisionId;
    data.pointRefreshVersion++;
    data.bindingRevisionId = revisionId;
    data.screenRevisionId = revisionId;
    data.alarmRevisionId = revisionId;
    data.equipmentRevisionId = revisionId;
    data.controlRevisionId = revisionId;
    data.forwardingRevisionId = revisionId;
    data.alarmRefreshVersion++;
    data.equipmentRefreshVersion++;
    data.controlRefreshVersion++;
    data.forwardingRefreshVersion++;
    data.bindingRefreshVersion++;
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
  const revisionId = dom.querySelector("#draft-create-id").value.trim();
  if (!projectId || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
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
    if (data.pendingEdits) {
      data.draftCreateMessage = `已核验草稿 ${revisionId}；请保存或取消当前编辑后再次核验以切换。`;
      return;
    }
    dom.querySelector("#publication-create-revision").value = revisionId;
    data.channelRevisionId = revisionId;
    data.channelRefreshVersion++;
    data.pointRevisionId = revisionId;
    data.pointRefreshVersion++;
    data.bindingRevisionId = revisionId;
    data.screenRevisionId = revisionId;
    data.alarmRevisionId = revisionId;
    data.equipmentRevisionId = revisionId;
    data.controlRevisionId = revisionId;
    data.forwardingRevisionId = revisionId;
    data.alarmRefreshVersion++;
    data.equipmentRefreshVersion++;
    data.controlRefreshVersion++;
    data.forwardingRefreshVersion++;
    data.bindingRefreshVersion++;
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

function draftChanged(source, revisionId, options = {}) {
  const data = state.engineering;
  data.setupExternalVersion=(data.setupExternalVersion||0)+1;
  if (!options.reconciled && !data.savedChangeKinds.includes(source)) data.savedChangeKinds.push(source);
  data.editingMessage = options.reconciled ? "已核对当前草稿，请重新检查后发布。" : "修改已保存，发布后生效。";
  if (data.flow.review) cancelSimpleReview(false);
  for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
    if (editor === source) continue;
    data[`${editor}RevisionId`] = revisionId;
    data[`${editor}RefreshVersion`]++;
  }
  dom.querySelector("#publication-create-revision").value = revisionId;
  clearPublicationSource();
}

function channelDraftChanged(revisionId) { draftChanged("channel", revisionId); }
function pointDraftChanged(revisionId) { draftChanged("point", revisionId); }
function bindingDraftChanged(revisionId) { draftChanged("binding", revisionId); }

async function loadDraftArtifactVersions() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = dom.querySelector("#publication-create-revision").value.trim();
  const nodeId = dom.querySelector("#publication-create-node").value.trim();
  if (!projectId || data.loadingDraftArtifact || data.pendingEdits || simpleFlowLocked(data)) return;
  if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(nodeId)) {
    data.draftArtifactMessage = "请先填写有效的草稿修订 ID 和节点 ID。";
    renderEngineering();
    return;
  }
  const epoch = state.epoch;
  const serial = ++data.draftArtifactSerial;
  data.loadingDraftArtifact = true;
  data.draftArtifact = null;
  dom.querySelector("#draft-prepare-revision-version").value = "";
  dom.querySelector("#draft-prepare-artifact-version").value = "";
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
    dom.querySelector("#draft-prepare-revision-version").value =
      payload.revisionRowVersion;
    dom.querySelector("#draft-prepare-artifact-version").value =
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
  const revisionId = dom.querySelector("#publication-create-revision").value.trim();
  const nodeId = dom.querySelector("#publication-create-node").value.trim();
  if (data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
  if (!source || data.savingDraftArtifact || source.projectId !== projectId
      || source.revisionId !== revisionId || source.nodeId !== nodeId) return;
  const epoch = state.epoch;
  const serial = ++data.draftArtifactSerial;
  data.savingDraftArtifact = true;
  data.draftArtifactMessage = data.runtimeModelFile ? "正在上传、校验并保存高级节点工件…" : "正在生成并保存节点工件…";
  renderEngineering();
  try {
    const body = {schemaVersion: "1", projectId, revisionId, nodeId,
      expectedRevisionRowVersion: source.revisionRowVersion,
      expectedArtifactRowVersion: source.artifactRowVersion};
    if (data.runtimeModelFile) {
      const file = data.runtimeModelFile;
      if (!file.size || file.size > 8 * 1024 * 1024) throw new Error("runtime model size");
      const bytes = new Uint8Array(await file.arrayBuffer());
      if (epoch !== state.epoch || serial !== data.draftArtifactSerial
          || projectId !== data.selectedProjectId || file !== data.runtimeModelFile) return;
      let binary = "";
      for (let offset = 0; offset < bytes.length; offset += 16384)
        binary += String.fromCharCode(...bytes.subarray(offset, offset + 16384));
      body.runtimeModelBase64 = btoa(binary);
    }
    const response = await fetch(API.draftArtifacts, {
      method: "POST", credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json", "X-CSRF-Token": state.csrfToken},
      body: JSON.stringify(body)
    });
    const payload = await responseJson(response);
    if (epoch !== state.epoch || serial !== data.draftArtifactSerial
        || projectId !== data.selectedProjectId) return;
    if (response.status === 401) { expireSession(); return; }
    if (!response.ok) {
      data.draftArtifact = null;
      dom.querySelector("#draft-prepare-revision-version").value = "";
      dom.querySelector("#draft-prepare-artifact-version").value = "";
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
    dom.querySelector("#draft-prepare-artifact-version").value =
      payload.artifactRowVersion;
    data.draftArtifactMessage = "节点工件已保存，可检查发布来源并创建待授权任务。";
    clearRuntimeModelFile();
    data.publicationSource = null;
    data.publicationSourceSerial++;
    dom.querySelector("#publication-create-source-version").value = "";
    dom.querySelector("#publication-create-artifact-version").value = "";
  } catch (_) {
    if (epoch === state.epoch && serial === data.draftArtifactSerial) {
      data.draftArtifact = null;
      dom.querySelector("#draft-prepare-revision-version").value = "";
      dom.querySelector("#draft-prepare-artifact-version").value = "";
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
  const revisionId = dom.querySelector("#publication-create-revision").value.trim();
  const nodeId = dom.querySelector("#publication-create-node").value.trim();
  if (!projectId || data.loadingPublicationSource || data.pendingEdits || simpleFlowLocked(data)) return;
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
    dom.querySelector("#publication-create-source-version").value =
      payload.sourceRowVersion;
    dom.querySelector("#publication-create-artifact-version").value =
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
  if (data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
  if (!project || !["active", "pending_activation"].includes(project.status)
      || data.creatingPublication) return;
  const publicationId = dom.querySelector("#publication-create-id").value.trim();
  const revisionId = dom.querySelector("#publication-create-revision").value.trim();
  const nodeId = dom.querySelector("#publication-create-node").value.trim();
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
    dom.querySelector("#publication-task-id").value = publicationId;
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
        dom.querySelector("#publication-create-source-version").value = "";
        dom.querySelector("#publication-create-artifact-version").value = "";
      }
      renderEngineering();
    }
  }
}

async function dispatchPublicationTask() {
  const data = state.engineering;
  const task = data.publication;
  if (data.pendingEdits || simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts
      || (data.flow.task && data.flow.task.publicationId === task?.publicationId)) return;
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
      if (response.status >= 500)
        retainLegacyPublicationTask(task, "派发结果待核验，请查询原任务；系统不会重复下发。");
      return;
    }
    if (response.status !== 202 || payload.accepted !== true
        || payload.projectId !== task.projectId
        || payload.publicationId !== task.publicationId)
      throw new Error("invalid dispatch response");
    retainLegacyPublicationTask(task, reconcile ? "已受理核查；请查询原任务确认结果。"
      : "已受理派发；请查询原任务确认结果，系统不会重复下发。");
  } catch (_) {
    if (epoch === state.epoch && data.selectedProjectId === task.projectId)
      retainLegacyPublicationTask(task, "派发结果待核验，请查询原任务；系统不会重复下发。");
  } finally {
    if (epoch === state.epoch) {
      data.dispatchingPublication = false;
      renderEngineering();
    }
  }
}

function retainLegacyPublicationTask(task, message) {
  const data = state.engineering;
  stopSimplePolling();
  data.flow = {...emptyEngineering().flow, generation: data.flow.generation + 1,
    phase: "waiting", task: {...task}, legacyAwaiting: true, message};
  data.publication = task;
  data.publicationMessage = message;
  dom.querySelector("#publication-task-id").value = task.publicationId;
  rememberSimplePublication(task);
}

function simpleFlowLocked(data = state.engineering) {
  return publicationEditingLocked(data.flow);
}

function legacyPublicationBusy(data = state.engineering) {
  return data.loadingPublication || data.loadingDraftArtifact || data.savingDraftArtifact
    || data.loadingPublicationSource || data.creatingPublication || data.dispatchingPublication;
}

function simpleClient(onProgress = () => {}, generation) {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const epoch = state.epoch;
  const selectionSerial = data.selectionSerial;
  if (!ui?.createEngineeringWorkflow) return null;
  return ui.createEngineeringWorkflow({actorUserId:state.session?.user?.userId,projectId, csrfToken: state.csrfToken,
    fetchImpl: fetch, isCurrent: () => data === state.engineering && epoch === state.epoch
      && projectId === data.selectedProjectId && selectionSerial === data.selectionSerial
      && (generation === undefined || generation === data.flow.generation),
    makeId: prefix => {
      if (typeof window.crypto?.randomUUID !== "function") throw Error("无法生成配置标识，请使用高级草稿入口。");
      return `${prefix}-${window.crypto.randomUUID()}`;
    }, onProgress});
}

function flowFailure(error, fallback) {
  if (error.stale) return false;
  if (error.status === 401) {expireSession(); return false;}
  state.engineering.editingMessage = error.message || fallback;
  return true;
}

function adoptEngineeringDraft(draft) {
  const data = state.engineering;
  if (data.pendingEdits || simpleFlowLocked(data)) return false;
  data.resumeBuildDraft='';data.buildEquipmentTab='config';
  for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
    data[`${editor}RevisionId`] = draft.revisionId;
    data[`${editor}RefreshVersion`]++;
  }
  dom.querySelector("#publication-create-revision").value = draft.revisionId;
  dom.querySelector("#draft-create-id").value = draft.revisionId;
  data.savedChangeKinds = [];
  data.flow.phase = "idle"; data.flow.message = ""; data.flow.task = null;
  data.editingMessage = "编辑版本已载入，保存修改后可发布。";
  clearPublicationSource();
  return true;
}

async function discoverEngineeringDrafts(append = false) {
  const data = state.engineering;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  if (!project || !["active", "pending_activation"].includes(project.status)
      || data.discoveringDrafts || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data)) return;
  const client = simpleClient(); if (!client) return;
  const serial = ++data.draftDiscoverySerial;
  const projectId = project.projectId;
  data.discoveringDrafts = true;
  data.editingMessage = "正在查找已保存的编辑版本…";
  renderEngineering();
  try {
    const page = await client.listDrafts(append ? data.draftNext : undefined);
    if (data !== state.engineering || serial !== data.draftDiscoverySerial || projectId !== data.selectedProjectId) return;
    if (page.activeRevisionId !== (project.activeRevisionId ?? null)) {
      data.draftsLoaded = false;
      data.editingMessage = "工程已发布版本发生变化，请刷新工程目录后继续。";
      return;
    }
    if (append && (page.projectRowVersion !== data.draftListVersion || page.activeRevisionId !== data.draftListBaseline)) {
      data.draftCandidates = []; data.draftNext = null; data.draftsLoaded = false;
      data.editingMessage = "编辑版本列表已变化，请重新读取后选择。";
      return;
    }
    data.draftCandidates = append ? [...data.draftCandidates, ...page.drafts] : page.drafts;
    data.draftNext = page.nextBeforeRevisionNumber;
    data.draftListVersion = page.projectRowVersion;
    data.draftListBaseline = page.activeRevisionId;
    project.rowVersion = page.projectRowVersion;
    data.draftsLoaded = true;
    data.editingMessage = data.draftCandidates.length ? "请选择要继续的编辑版本。" : "点击开始编辑，系统会准备编辑版本。";
    if (!append && page.drafts.length === 1 && !page.nextBeforeRevisionNumber && !data.channelRevisionId && (data.editingRequested || !project.activeRevisionId)) {
      const draft = await client.readDraft(page.drafts[0].revisionId);
      if (serial === data.draftDiscoverySerial && draft.basedOnRevisionId === page.activeRevisionId
          && adoptEngineeringDraft(draft) && buildDraftScope(data)) data.resumeBuildDraft=draft.revisionId;
    }
  } catch (error) {
    if (data === state.engineering && serial === data.draftDiscoverySerial) {
      data.draftsLoaded = false; flowFailure(error, "编辑版本读取失败，请重试。");
    }
  } finally {
    if (data === state.engineering && serial === data.draftDiscoverySerial) {
      data.discoveringDrafts = false; renderEngineering();
      void restoreSimplePublication();
    }
  }
}

async function selectEngineeringDraft(draft, returnView) {
  const data = state.engineering;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data)) return;
  const client = simpleClient(); if (!client) return;
  data.creatingDraft = true; renderEngineering();
  try {
    const verified = await client.readDraft(draft.revisionId);
    const project = data.projects.find(item => item.projectId === data.selectedProjectId);
    if (verified.basedOnRevisionId !== (project?.activeRevisionId ?? null)) throw Error("此编辑版本的发布基线已变化，请重新选择。");
    adoptEngineeringDraft(verified);
    data.browsingPublished = false;data.editingRequested = true;
    data.view = returnView||data.targetView||(['forward','auxiliary','central'].includes(callbacks.context?.business)?'setup':'acquisition');
    if(buildDraftScope(data)?.revisionId===verified.revisionId) data.resumeBuildDraft=verified.revisionId;
  } catch (error) {if (data === state.engineering) flowFailure(error, "编辑版本核验失败。");}
  finally {if (data === state.engineering) {data.creatingDraft = false; renderEngineering();}}
}

async function startSimpleEditing() {
  const data = state.engineering;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data)) return;
  data.browsingPublished = false; data.editingRequested = true;
  if (data.channelRevisionId) {data.view = data.targetView||(['forward','auxiliary','central'].includes(callbacks.context?.business)?'setup':'acquisition');renderEngineering();return;}
  data.view = data.targetView === 'screens' && callbacks.context?.business === 'central' ? 'screens' : 'acquisition';
  await discoverEngineeringDrafts();
  if (data !== state.engineering) return;
  if (data.channelRevisionId) {data.view = data.targetView||(['forward','auxiliary','central'].includes(callbacks.context?.business)?'setup':'acquisition'); renderEngineering(); return;}
  if (!data.draftsLoaded) return;
  if (data.draftCandidates.length || data.draftNext) {renderEngineering(); return;}
  const client = simpleClient(); if (!client) return;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  data.creatingDraft = true; data.editingMessage = "正在准备编辑版本…"; renderEngineering();
  try {
    const draft = await client.createDraft(project);
    adoptEngineeringDraft(draft);
    data.view = data.targetView||(['forward','auxiliary','central'].includes(callbacks.context?.business)?'setup':'acquisition');
    data.draftsLoaded = false;
    void loadProjects(false);
  } catch (error) {
    if (data === state.engineering && flowFailure(error, "编辑版本准备失败。")) {
      if (error.revisionId) dom.querySelector("#draft-create-id").value = error.revisionId;
      data.draftsLoaded = false;
    }
  } finally {if (data === state.engineering) {data.creatingDraft = false; renderEngineering();}}
}

function stopSimplePolling() {
  const flow = state.engineering.flow;
  if (flow.pollTimer !== null) window.clearTimeout(flow.pollTimer);
  flow.pollTimer = null;
}

function resetSimpleScope() {
  const data = state.engineering;
  data.runtimeAfterPublication=null;
  data.resumeBuildDraft='';data.buildEquipmentTab='config';
  stopSimplePolling();
  const generation = data.flow.generation + 1;
  data.flow = {...emptyEngineering().flow, generation};
  data.selectionSerial++;
  data.draftDiscoverySerial++;
  data.discoveringDrafts = false; data.draftsLoaded = false;
  data.draftCandidates = []; data.draftNext = null;
  data.editingMessage = ""; data.savedChangeKinds = [];
}

function cancelSimpleReview(returnToEditing = true) {
  const data = state.engineering;
  if (returnToEditing && data.flow.phase === 'completed' && !data.channelRevisionId) {
    data.browsingPublished=true;data.view=singlePageEngineering()?'setup':'overview';
    if(singlePageEngineering()){data.flow.phase='idle';data.flow.message='';}
    renderEngineering();return;
  }
  if (["submitting", "publishing", "waiting", "unknown"].includes(data.flow.phase)) {
    if (returnToEditing) {data.view = "acquisition"; renderEngineering();}
    return;
  }
  stopSimplePolling();
  data.flow.generation++;
  data.flow.review = null; data.flow.client = null; data.showOriginalPublication = false;
  data.flow.phase = data.flow.task?.status === "pending_authorization" ? "pending" : "idle"; data.flow.message = data.flow.phase === "pending" ? "原任务尚未下发，继续前请重新核对。" : "";
  if (returnToEditing) data.view = "acquisition";
  renderEngineering();
}

function rememberSimplePublication(task) {
  const userId = state.session?.user?.userId;
  if (!userId) return;
  rememberPublicationCache(userId,task.projectId,{publicationId: task.publicationId, revisionId: task.revisionId, nodeId: task.nodeId,
      dispatchAttempted: state.engineering.flow.task?.publicationId === task.publicationId && state.engineering.flow.dispatchAttempted === true,
      autoRuntime: state.engineering.flow.task?.publicationId === task.publicationId && state.engineering.flow.enterRuntimeOnComplete === true,
      runtimeTarget:state.engineering.flow.runtimeTarget, inline:state.engineering.flow.inline===true,
      dispatchFailure:state.engineering.flow.dispatchFailure || '', dispatchRejection:state.engineering.flow.dispatchRejection || null});
}

async function restoreSimplePublication() {
  const data = state.engineering, flow = data.flow;
  if (flow.task || !['idle','restore_error'].includes(flow.phase) || flow.restored || !data.selectedProjectId || !state.session?.user?.userId) return;
  if(hasBundlePublication({actorUserId:state.session?.user?.userId,projectId:data.selectedProjectId})){flow.restored=true;flow.phase='idle';return;}
  const actor = state.session.user.userId, project = data.selectedProjectId;
  const cacheKey = publicationCacheKey(actor,project);
  let cached;
  try {cached=readPublicationCache(actor,project);}
  catch(error){flow.phase='restore_error';flow.message=error.message;renderEngineering();return;}
  const client = simpleClient(); if (!client) return;
  const generation = flow.generation;
  flow.phase = 'restoring'; flow.message = '正在读取原发布任务状态…'; renderEngineering();
  try {
    const verified = await client.restoreTask(cached);
    if (data !== state.engineering || generation !== flow.generation) return;
    if (!verified && cached) {
      await withPendingWriteLock(cacheKey,()=>{
        if (data !== state.engineering || generation !== flow.generation) return;
        const latest = readPublicationCache(actor,project);
        if (!latest) return;
        if (JSON.stringify(latest) !== JSON.stringify(cached)) throw Error('原发布记录已变化，请重新读取。');
        clearPublicationCache(actor,project);
      });
      if (data !== state.engineering || generation !== flow.generation) return;
    }
    flow.client = client; flow.restored = true; flow.publishDenied = false;
    if (!verified) {
      flow.phase = 'idle'; flow.message = ''; renderEngineering(); return;
    }
    flow.dispatchAttempted = cached?.publicationId === verified.publicationId && cached.dispatchAttempted === true;
    if (cached?.publicationId === verified.publicationId) {
      flow.enterRuntimeOnComplete = flow.dispatchAttempted && cached.autoRuntime === true
        && cached.revisionId === verified.revisionId && cached.nodeId === verified.nodeId;
      flow.inline=cached.inline===true;
      if(cached.runtimeTarget&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(cached.runtimeTarget.channelId||'')&&(!cached.runtimeTarget.nodeId||cached.runtimeTarget.nodeId===verified.nodeId))flow.runtimeTarget={channelId:cached.runtimeTarget.channelId,nodeId:verified.nodeId};
      flow.dispatchFailure = typeof cached.dispatchFailure === 'string' ? cached.dispatchFailure : '';
      flow.dispatchRejection = publicationDispatchRejected(cached.dispatchRejection) ? cached.dispatchRejection : null;
    }
    applySimpleTask(verified);
    if (flow.phase === 'publishing') void pollSimplePublication();
  } catch (error) {
    if (data !== state.engineering || generation !== flow.generation) return;
    if (error.status === 401) {expireSession(); return;}
    if (publicationRestoreDenied(error, {dispatchAttempted:cached?.dispatchAttempted === true})) {
      flow.phase = 'idle'; flow.publishDenied = true;
      flow.message = publicationDeniedMessage;
    } else {
      flow.phase = 'restore_error'; flow.message = error.message || '原发布任务读取失败，请重新核验；系统不会创建或下发任务。';
    }
    renderEngineering();
  }
}

async function reviewOriginalPublication({includeMappingReview=true}={}) {
  const data = state.engineering, flow = data.flow, task = flow.task;
  if (flow.phase !== 'pending' || !task || data.pendingEdits || data.creatingDraft || data.discoveringDrafts) return;
  const project = data.projects.find(item => item.projectId === task.projectId);
  const generation = ++flow.generation;
  const client = simpleClient(undefined, generation); if (!client || !project) return;
  flow.client = client; flow.phase = 'preparing'; flow.review = null; flow.nodeOffline = false; data.showOriginalPublication = true;
  flow.message = '正在重新核对原任务的配置与发布来源…'; renderEngineering();
  try {
    if (task.revisionId !== data.channelRevisionId) {
      const draft = await client.readDraft(task.revisionId);
      if (data !== state.engineering || generation !== flow.generation) return;
      if (draft.basedOnRevisionId !== (project.activeRevisionId ?? null)) throw Object.assign(Error('原任务草稿基线已变化，请重新读取工程并检查当前草稿。'), {configurationIssue:true});
      flow.phase = 'pending';
      if (!adoptEngineeringDraft(draft)) throw Error('当前编辑状态已变化，请先处理未保存修改。');
      flow.task = task; flow.phase = 'preparing'; data.browsingPublished = false;
    }
    const review = await client.reviewExisting(task.publicationId, {projectStatus:project.status,
      expectedActiveRevisionId:project.activeRevisionId ?? null, reviewForwarding:includeMappingReview&&callbacks.context?.business === 'forward'});
    if (data !== state.engineering || generation !== flow.generation) return;
    flow.review = review; flow.task = review.task; flow.phase = 'review'; flow.message = '配置检查通过。';
    flow.nodeId = task.nodeId; flow.nodes = [task.nodeId]; renderEngineering();
  } catch (error) {
    if (data !== state.engineering || generation !== flow.generation || !flowFailure(error, '原任务核对失败。')) return;
    const recovery = await resolvePublicationReviewFailure({error, task, dispatchAttempted:flow.dispatchAttempted, query:value=>client.query(value)});
    if (data !== state.engineering || generation !== flow.generation) return;
    if (recovery.error?.status === 401) {expireSession(); return;}
    flow.review = null;
    if (recovery.kind === 'editable') {
      flow.task = recovery.task; data.publication = recovery.task; flow.phase = 'review_error';
      flow.nodeOffline = error.code === 'PUBLICATION_NODE_OFFLINE';
      if (flow.nodeOffline) flow.phase = 'pending';
      flow.message = flow.nodeOffline ? error.message : `${error.message} 原任务已核实尚未下发，可直接修改草稿，修正后重新检查；不会自动创建或下发任务。`;
    } else if (recovery.kind === 'task') {
      applySimpleTask(recovery.task);
      if (flow.phase === 'publishing') void pollSimplePublication();
      return;
    } else {
      flow.phase = 'waiting'; flow.message = `${error.message} 原任务状态仍待核验，请查询原任务；不会重复下发。`;
    }
    renderEngineering();
  }
}

async function prepareSimplePublication({includeMappingReview=true}={}) {
  const data = state.engineering;
  const flow = data.flow;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts
      || legacyPublicationBusy(data)
      || ["preparing", "submitting", "publishing"].includes(flow.phase)) return;
  if (flow.publishDenied) return;
  if (flow.phase === 'pending' && flow.task) return reviewOriginalPublication({includeMappingReview});
  if (!data.channelRevisionId) return;
  if (['restoring','restore_error'].includes(flow.phase)) {void restoreSimplePublication(); return;}
  if (flow.phase === "unknown") {void reconcileSimplePublication(); return;}
  if (flow.relatedPublicationId) {void recoverRelatedPublication(); return;}
  stopSimplePolling();
  const generation = ++flow.generation;
  data.runtimeAfterPublication=null;
  const revisionId = data.channelRevisionId;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  flow.phase = "preparing"; flow.review = null; flow.task = null; flow.polls = 0; flow.dispatchAttempted = false;
  data.showOriginalPublication = true;
  flow.dispatchFailure = ''; flow.dispatchRejection = null; flow.nodeOffline = false;
  flow.message = "正在读取发布目标…";
  const client = simpleClient(message => {flow.message = message; renderEngineering();}, generation);
  if (!client) {flow.phase = "error"; flow.message = "发布组件暂时不可用，请在本页继续核验。"; renderEngineering(); return;}
  flow.client = client; renderEngineering();
  try {
    const target = await client.targets(revisionId);
    if (data !== state.engineering || flow.generation !== generation || data.channelRevisionId !== revisionId) return;
    const auxiliaryMms = callbacks.context?.business === 'auxiliary' && target.channels.some(channel => channel.protocolId === 'iec61850');
    if((['central','forward'].includes(callbacks.context?.business) || auxiliaryMms) && target.nodes.length){
      const versions=await client.artifactVersions(revisionId,target.nodes[0]);
      if(data!==state.engineering||flow.generation!==generation)return;
      if(versions.artifactFormat==='bundle_v1'){
        if(versions.bundlePreparationEnabled!==true)throw Error('当前草稿需要分区发布，但服务尚未启用。草稿已保留，尚未下发；请联系管理员启用分区发布后重新发布。');
        flow.phase='idle';flow.message='正在准备分区发布…';
        data.partitionPublication=true;data.partitionPublishRequest=(data.partitionPublishRequest||0)+1;
        renderEngineering();return;
      }
    }
    flow.nodes = target.nodes;
    if (!target.channels.length) throw Error("尚未生成采集运行配置。请返回工程资料，补齐采集节点、装置连接和地址映射，再检查并生成。");
    if (!target.nodes.length) throw Error("请先为采集设备指定负责节点，并保存配置。");
    if (!target.nodes.includes(flow.nodeId)) flow.nodeId = target.nodes.length === 1 ? target.nodes[0] : "";
    if (!flow.nodeId) {flow.phase = "choose"; flow.message = "请选择一个发布目标节点，再检查配置。"; renderEngineering(); return;}
    dom.querySelector("#publication-create-node").value = flow.nodeId;
    let runtimeModelBase64;
    if (data.runtimeModelFile) {
      const file = data.runtimeModelFile;
      if (!file.size || file.size > 47 * 1024 * 1024) throw Error("请选择非空且不超过 47 MiB 的完整运行模型。");
      const bytes = new Uint8Array(await file.arrayBuffer());
      if (file !== data.runtimeModelFile || flow.generation !== generation) return;
      let binary = "";
      for (let offset = 0; offset < bytes.length; offset += 16384) binary += String.fromCharCode(...bytes.subarray(offset, offset + 16384));
      runtimeModelBase64 = btoa(binary);
    }
    const review = await client.prepare({revisionId, nodeId: flow.nodeId, channels: target.channels,
      revisionRowVersion: target.revisionRowVersion, projectStatus: project.status,
      expectedActiveRevisionId: project.activeRevisionId ?? null, runtimeModelBase64, reviewForwarding: includeMappingReview&&callbacks.context?.business === 'forward'});
    if (flow.generation !== generation) return;
    flow.review = review; flow.task = review.task; flow.phase = "review";
    data.publication = review.task;
    dom.querySelector("#publication-task-id").value = review.task.publicationId;
    dom.querySelector("#publication-create-id").value = review.task.publicationId;
    dom.querySelector("#publication-create-source-version").value = review.revisionRowVersion;
    dom.querySelector("#publication-create-artifact-version").value = review.artifactRowVersion;
    rememberSimplePublication(review.task);
    renderEngineering();
  } catch (error) {
    if (data === state.engineering && flow.generation === generation && flowFailure(error, "检查失败，请修正配置后再检查。")) {
      if (error.status === 409 && ['PUBLICATION_UNSETTLED_TASK', 'NODE_ARTIFACT_PUBLICATION_UNSETTLED'].includes(error.code) && error.relatedPublicationId) {
        flow.relatedPublicationId = error.relatedPublicationId;
        await recoverRelatedPublication();
        return;
      }
      flow.phase = "error"; flow.nodeOffline = error.code === 'PUBLICATION_NODE_OFFLINE'; flow.message = error.message || "检查失败，请重新核验。";
      if (error.task) {
        flow.phase = "waiting";
        flow.task = error.task; rememberSimplePublication({...error.task, projectId: data.selectedProjectId});
        dom.querySelector("#publication-task-id").value = error.task.publicationId;
      }
      renderEngineering();
    }
  }
}

async function recoverRelatedPublication() {
  const data = state.engineering, flow = data.flow, generation = flow.generation;
  if (!flow.relatedPublicationId || !flow.client || flow.querying) return;
  flow.querying = true; flow.phase = 'waiting';
  flow.message = '已有发布任务尚未结束，正在读取原任务状态；不会重复下发。';
  renderEngineering();
  try {
    const task = await flow.client.queryById(flow.relatedPublicationId);
    if (data !== state.engineering || generation !== flow.generation) return;
    flow.relatedPublicationId = '';
    flow.review = null;
    dom.querySelector('#publication-task-id').value = task.publicationId;
    rememberSimplePublication({...task, projectId: data.selectedProjectId});
    applySimpleTask(task);
    if (flow.phase === 'publishing') {
      void pollSimplePublication();
    } else {
      flow.message = `原任务 ${task.publicationId}：${flow.message}`;
    }
  } catch (error) {
    if (data === state.engineering && generation === flow.generation && flowFailure(error, '原发布任务读取失败。')) {
      flow.phase = 'waiting';
      flow.message = `原任务 ${flow.relatedPublicationId} 尚未结束，但当前无法读取状态。请查询进度；系统不会重复下发。`;
    }
  } finally {
    if (data === state.engineering && generation === flow.generation) {flow.querying = false; renderEngineering();}
  }
}

async function cancelPendingPublication() {
  const data=state.engineering,flow=data.flow,task=flow.task;
  if(!task||task.status!=='pending_authorization'||flow.dispatchAttempted||flow.publishDenied||flow.publishClick||(simpleFlowLocked(data)&&flow.phase!=='review'))return;
  const client=flow.client||simpleClient();if(!client)return;
  flow.phase='cancelling';flow.message='正在取消未发布任务…';renderEngineering();
  try {
    const result=await client.cancel(task);
    if(disposed||data!==state.engineering)return;
    applySimpleTask(result);
  } catch(error) {
    if(disposed||data!==state.engineering)return;
    if(error.status===401){expireSession();return;}
    flow.phase='waiting';flow.message=error.message||'取消结果待核验，请查询原任务。';
    flow.client=client;renderEngineering();
  }
}

async function publishSimpleConfiguration(requestedRevision,{openMonitor=false}={}) {
  const data = state.engineering, flow = data.flow;
  const revisionId = requestedRevision || (flow.phase==='pending' ? flow.task?.revisionId : data.channelRevisionId);
  const originalPending = ()=>flow.phase==='pending' && flow.task?.revisionId===revisionId;
  if (['restoring','restore_error','preparing','submitting','publishing','waiting','unknown'].includes(flow.phase)
      || (flow.dispatchAttempted && flow.task && !['failed','rejected','expired'].includes(flow.task.status))) return;
  if (flow.publishClick || !revisionId || (revisionId !== data.channelRevisionId && !originalPending()) || data.pendingEdits) return;
  flow.publishClick = true;flow.inline=true;flow.openMonitor=openMonitor&&callbacks.context?.business==='auxiliary';flow.startedAt=Date.now();data.view='setup';
  renderEngineering();
  try {
    await publishFromExplicitClick({
      current:()=>!disposed && data===state.engineering && (revisionId===data.channelRevisionId || originalPending()) && !data.pendingEdits && !flow.publishDenied,
      // The explicit one-click path immediately dispatches the server-validated
      // artifact. Full mapping browsing remains available on its own page and
      // in manual review; it must not scan every point before this dispatch.
      prepare:()=>flow.phase==='review' ? Promise.resolve() : prepareSimplePublication({includeMappingReview:false}),
      ready:()=>flow.phase==='review' && flow.review?.task.revisionId===revisionId && !flow.dispatchAttempted,
      dispatch:()=>confirmSimplePublication(),
    });
  } finally {
    flow.publishClick = false;
    if (data===state.engineering) renderEngineering();
  }
}

async function confirmSimplePublication() {
  const actor=state.session?.user?.userId,project=state.engineering.selectedProjectId;
  try{return await withPendingWriteLock(publicationCacheKey(actor,project),()=>confirmSimplePublicationLocked());}
  catch(error){state.engineering.flow.phase='restore_error';state.engineering.flow.message=error.message||'原任务需要核查，尚未发送新的下发请求。';renderEngineering();}
}
async function confirmSimplePublicationLocked() {
  const data = state.engineering;
  const flow = data.flow;
  if (flow.publishDenied || flow.phase !== "review" || !flow.review || data.pendingEdits || flow.review.task.revisionId !== data.channelRevisionId) return;
  const review = flow.review;
  const cached=readPublicationCache(state.session.user.userId,data.selectedProjectId);
  if(cached?.publicationId===review.task.publicationId&&cached.dispatchAttempted&&!cached.dispatchRejection)throw Error('原任务已经提交过下发，请查询原任务。');
  flow.dispatchFailure = ''; flow.dispatchRejection = null; flow.nodeOffline = false;
  flow.enterRuntimeOnComplete = true;
  data.showCompletedPublication = false;
  flow.dispatchAttempted = true;
  rememberSimplePublication({...review.task, projectId: data.selectedProjectId});
  flow.phase = "submitting"; flow.message = "正在受理发布…"; renderEngineering();
  try {
    await flow.client.dispatch(review);
    if (data !== state.engineering) return;
    flow.phase = "publishing"; flow.message = "发布已受理，正在等待节点回执…";
  } catch (error) {
    if (data !== state.engineering || !flowFailure(error, "下发结果待核验。")) return;
    flow.dispatchFailure = error.message || '下发结果待核验。';
    flow.dispatchRejection = publicationDispatchRejected(error) ? {status:error.status,code:error.code} : null;
    rememberSimplePublication({...review.task, projectId:data.selectedProjectId});
    flow.phase = "publishing"; flow.message = `${flow.dispatchFailure} 正在查询原任务；不会重复下发。`;
  }
  flow.review = null; renderEngineering();
  await pollSimplePublication();
}

function projectActiveMessage(data) {
  const project=data.projects.find(p=>p.projectId===data.selectedProjectId);
  return project?.activeRevisionId?'中心仍保留原已发布版本；节点实际状态请在运行监控核验。':'工程尚未首次启用。';
}
function applySimpleTask(task) {
  const data = state.engineering;
  const flow = data.flow;
  if(task.status==='expired') {
    flow.task=null;flow.review=null;flow.phase='idle';flow.dispatchAttempted=false;flow.enterRuntimeOnComplete=false;
    flow.message='未发布任务已取消，已保存配置保持不变。';data.publication=null;data.showOriginalPublication=false;data.showCompletedPublication=false;
    clearPublicationCache(state.session.user.userId,data.selectedProjectId);
    data.editingMessage=flow.message;data.view='setup';renderEngineering();return;
  }
  flow.task = task; data.publication = task;
  flow.nodeId = task.nodeId; flow.nodes = [task.nodeId];
  dom.querySelector("#publication-task-id").value = task.publicationId;
  flow.message = task.status === "completed" ? "发布完成，节点已确认此版本；设备连接和实时数据请在运行监控查看。"
    : task.status === "actual_unknown" ? "节点实际配置待核验。请确认节点服务与平台连接正常，再点击“核查节点状态”。核查只读取原任务对应的节点状态，不会重新下发；核验前保持配置锁定。"
      : task.status === "pending_authorization" ? pendingPublicationState(flow).message
        : `发布状态：${publicationStatusNames[task.status] || task.status}`;
  if (task.status === "completed") {
    flow.phase = "completed";
    if (task.revisionId === data.channelRevisionId) {data.sealedRevisionId = task.revisionId; retirePublishedDraft();}
    data.editingMessage = flow.message;
    if(flow.enterRuntimeOnComplete)void completePublicationRuntime(task,{...flow.runtimeTarget,nodeId:flow.runtimeTarget?.nodeId||task.nodeId});
  } else if (task.status === "actual_unknown") flow.phase = "unknown";
  else if (["failed", "rejected", "expired"].includes(task.status)) {
    flow.enterRuntimeOnComplete = false; rememberSimplePublication(task);
    flow.phase = "error";
    flow.message = `原任务 ${task.publicationId} 已结束：${publicationStatusNames[task.status] || task.status}。请返回编辑检查采集地址、接收地址与节点连接，修正后点击发布。${projectActiveMessage(data)}`;
  }
  else if (task.status === "pending_authorization") {
    Object.assign(flow, pendingPublicationState(flow));
    if (!flow.dispatchAttempted) flow.enterRuntimeOnComplete = false;
    flow.nodeOffline = ['PUBLICATION_NODE_OFFLINE','PUBLICATION_NODE_RECOVERING'].includes(flow.dispatchRejection?.code);
    rememberSimplePublication(task);
  }
  else flow.phase = "publishing";
  renderEngineering();
}

async function completePublicationRuntime(result,target) {
  const data=state.engineering,flow=data.flow,epoch=state.epoch;
  if(flow.completingRuntime)return;flow.completingRuntime=true;
  const current=()=>!disposed&&data===state.engineering&&flow===data.flow&&epoch===state.epoch&&currentPath==='/engineering'&&flow.enterRuntimeOnComplete;
  flow.message='发布完成，正在同步本次通道的实时目录…';renderEngineering();
  try {
    if(data.projectLoadDone)await data.projectLoadDone;
    await recoverPublicationRead(async()=>{if(!await loadProjects(false,false))throw Object.assign(Error('正在同步发布目录'),data.projectLoadError||{status:503});},{current,onRetry:()=>{flow.message='发布已完成，正在自动同步实时目录…';renderEngineering();},attempts:12});
    if(!current())return;
    if(!data.projects.some(project=>project.projectId===result.projectId&&project.activeRevisionId===result.revisionId)){
      flow.message='当前生效版本已被另一发布更新，请核对本次发布结果。';renderEngineering();return;
    }
    data.runtimeAfterPublication={projectId:result.projectId,revisionId:result.revisionId,target,openMonitor:!!flow.openMonitor};enterPublishedRuntime();
  }catch(error){if(current()){flow.message=error.message||'暂时无法同步实时目录，请在此继续核验。';renderEngineering();}}
  finally{flow.completingRuntime=false;}
}

async function pollSimplePublication() {
  const data = state.engineering;
  const flow = data.flow;
  const generation = flow.generation;
  const epoch = state.epoch;
  if (!flow.task || !flow.client || flow.pollTimer !== null || flow.querying) return;
  const current = () => !disposed && data === state.engineering && flow === data.flow && generation === flow.generation
    && epoch === state.epoch && currentPath === '/engineering';
  if (!current()) return;
  flow.querying = true;
  ++flow.polls;
  const task = flow.task;
  const schedule = delay => {
    flow.pollTimer = window.setTimeout(() => {
      flow.pollTimer = null;
      if (current()) void pollSimplePublication();
    }, delay);
  };
  try {
    const updated = await flow.client.query(task);
    if (!current()) return;
    flow.pollFailures = 0;
    applySimpleTask(updated);
    if (flow.phase === "publishing") {
      if (flow.polls >= 900 || flow.startedAt&&Date.now()-flow.startedAt>30*60*1000) {flow.phase = "waiting"; flow.message = "任务仍在处理中，可在此继续查询原任务。"; renderEngineering(); return;}
      schedule(1000);
    }
  } catch (error) {
    if (current() && !error.stale) {
      // Retry only the original task's GET. A lost dispatch response never
      // authorizes another dispatch, and invalid/denied responses stop here.
      if (error.retryable === true && ++flow.pollFailures < 180 && flow.polls < 900 && (!flow.startedAt||Date.now()-flow.startedAt<30*60*1000)) {
        flow.phase = 'publishing';
        flow.message = '发布结果暂时无法读取，正在自动重新查询…';
        schedule([1000, 2000, 5000][Math.min(flow.pollFailures - 1, 2)]);
      } else if (flowFailure(error, "发布状态读取失败。")) {
        flow.phase = "waiting";
        flow.message = `${flow.dispatchFailure ? flow.dispatchFailure+' ' : ''}${error.retryable ? '发布状态待核验，点击查询进度继续；不会重复下发。' : error.message || '发布状态读取失败，请查询原任务。'}`;
      }
      renderEngineering();
    }
  } finally {
    if (data === state.engineering && generation === flow.generation) {flow.querying = false; renderEngineering();}
  }
}

async function reconcileSimplePublication() {
  const data = state.engineering;
  const flow = data.flow;
  if (flow.phase !== "unknown" || flow.task?.status !== "actual_unknown") return;
  flow.phase = "submitting"; flow.message = "正在核查节点实际配置…"; renderEngineering();
  try {await flow.client.reconcile(flow.task); if (data !== state.engineering) return; flow.phase = "publishing"; await pollSimplePublication();}
  catch (error) {
    if (data === state.engineering && flowFailure(error, "核查结果待确认。")) {
      flow.phase = "unknown"; flow.message = error.message; renderEngineering();
    }
  }
}

function renderSimpleEngineering() {
  if (disposed) return;
  const data = state.engineering;
  const flow = data.flow;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  const central = callbacks.context?.business === 'central';
  const locked = simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts;
  const start = dom.querySelector("#engineering-start-edit");
  dom.querySelector('.engineering-project-bar').hidden = flow.inline&&!!(flow.inputProgress||flow.partitionProgress||flow.task)||data.view === 'users' || central && !data.projects.length && !project;
  dom.querySelector('#engineering-project-stage').hidden = callbacks.context?.business === 'central' && data.view === 'screens' && data.browsingPublished;
  start.hidden = (!!data.channelRevisionId && !data.browsingPublished) || !project || (callbacks.context?.business === 'central' && data.view === 'screens');
  start.disabled = !!data.pendingEdits || locked || !["active", "pending_activation"].includes(project?.status);
  start.textContent = data.channelRevisionId ? "继续编辑" : data.draftCandidates.length || data.draftNext ? "选择编辑版本" : "开始编辑";
  dom.querySelector('#engineering-open-publication').hidden = data.browsingPublished || central && (!project || ['acquisition','forwarding','publication'].includes(data.view));
  dom.querySelector('#engineering-draft-selector').hidden = data.browsingPublished || central && !project;
  dom.querySelector("#engineering-open-publication").disabled = !data.channelRevisionId || data.pendingEdits || locked || legacyPublicationBusy(data);
  dom.querySelector("#engineering-back-button").disabled = data.pendingEdits || locked;
  dom.querySelector("#engineering-project-stage").textContent = data.pendingEdits ? "正在编辑"
    : flow.phase === "preparing" ? "检查中" : flow.phase === "review" ? (flow.publishClick ? "发布中" : "待发布")
      : ["submitting", "publishing"].includes(flow.phase) ? "发布中"
        : ["waiting", "unknown"].includes(flow.phase) ? "待核验"
          : ["error", "review_error"].includes(flow.phase) ? flow.task ? "发布未完成" : "检查未通过"
            : data.channelRevisionId ? "待发布" : project?.activeRevisionId ? "已发布" : "待配置";
  const workStatus = dom.querySelector("#engineering-work-status");
  workStatus.textContent = data.pendingEdits ? "正在编辑，请保存或取消当前修改。"
    : !data.channelRevisionId && (data.draftCandidates.length || data.draftNext) && ["completed", "idle"].includes(flow.phase)
      ? "已有保存的编辑版本，请选择后继续编辑。"
    : flow.phase !== "idle" && flow.message ? flow.message : data.editingMessage
      || (data.channelRevisionId ? "修改已保存，发布后生效。" : project?.activeRevisionId ? "当前使用已发布配置，点击开始编辑修改。" : "点击开始编辑，系统会准备编辑版本。");
  if (data.browsingPublished && flow.phase === 'idle') {
    dom.querySelector('#engineering-project-stage').textContent = '只读浏览';
    dom.querySelector('#engineering-work-status').textContent = '正在查看中心已发布配置；修改配置请点击开始编辑。';
  }
  const routineStatus = [
    '正在编辑，请保存或取消当前修改。',
    '编辑版本已载入，保存修改后可发布。',
    '修改已保存，发布后生效。',
    '已核对当前草稿，请重新检查后发布。',
    '已有保存的编辑版本，请选择后继续编辑。',
    '请选择要继续的编辑版本。',
    '当前使用已发布配置，点击开始编辑修改。',
    '点击开始编辑，系统会准备编辑版本。',
    '正在查看中心已发布配置；修改配置请点击开始编辑。',
  ].includes(workStatus.textContent);
  workStatus.hidden = routineStatus && (data.view === 'forwarding' || callbacks.context?.business === 'central');
  const choices = dom.querySelector("#engineering-draft-options");
  choices.hidden = data.browsingPublished || !!data.channelRevisionId || (!data.draftCandidates.length && !data.draftNext);
  choices.replaceChildren();
  for (const draft of data.draftCandidates) {
    const button = document.createElement("button");
    button.type = "button"; button.className = "eg-button eg-button-secondary";
    button.textContent = `继续编辑版本 ${draft.revisionNumber} · ${draft.changeNote || "未填写说明"}`;
    button.title = `${draft.revisionId} · ${draft.updatedAtUtc}`;
    button.disabled = locked || data.pendingEdits;
    button.addEventListener("click", () => void selectEngineeringDraft(draft)); choices.append(button);
  }
  if (data.draftNext) {
    const more = document.createElement("button"); more.type = "button"; more.className = "eg-button"; more.textContent = "更多编辑版本";
    more.disabled = locked || data.pendingEdits;
    more.addEventListener("click", () => void discoverEngineeringDrafts(true)); choices.append(more);
  }
  dom.querySelector("#publication-flow-status").textContent = flow.message || "检查通过后自动发布，完成后进入实时数据。";
  const flowStatus = dom.querySelector("#publication-flow-status");
  const needsAttention = flow.nodeOffline || ["error", "review_error", "waiting", "unknown"].includes(flow.phase);
  flowStatus.hidden = callbacks.context?.business === 'central' && !flow.message && !needsAttention;
  flowStatus.classList.toggle("eg-inline-alert", needsAttention);
  flowStatus.setAttribute("role", needsAttention ? "alert" : "status");
  const target = dom.querySelector("#publication-target-select");
  target.replaceChildren();
  if (flow.nodes.length !== 1) {
    const placeholder = document.createElement("option"); placeholder.value = ""; placeholder.textContent = "请选择目标节点"; target.append(placeholder);
  }
  for (const nodeId of flow.nodes) {const option = document.createElement("option"); option.value = nodeId; option.textContent = nodeId; target.append(option);}
  dom.querySelector('.publication-flow-target').hidden = flow.phase !== 'choose';
  target.value = flow.nodeId;
  target.disabled = locked || flow.nodes.length < 2;
  const prepare = dom.querySelector("#publication-flow-prepare");
  prepare.disabled = flow.publishDenied || data.pendingEdits || data.creatingDraft || data.discoveringDrafts || flow.querying
    || ["restoring", "preparing", "review", "submitting"].includes(flow.phase)
    || (flow.phase === "completed" && !data.channelRevisionId)
    || (!data.channelRevisionId && !flow.task && flow.phase !== "restore_error");
  prepare.textContent = flow.nodeOffline ? "重新检查节点状态" : flow.phase === "completed" && !data.channelRevisionId ? "发布已完成"
    : flow.phase === "review_error" ? "修正后重新检查" : flow.phase === "restore_error" ? "重新读取原任务" : flow.phase === "pending" ? (flow.task?.revisionId !== data.channelRevisionId ? "载入原任务并发布" : "发布") : flow.phase === "unknown" ? "核查节点状态" : ["publishing", "waiting"].includes(flow.phase) || (flow.task && flow.phase === "error" && !["failed","rejected","expired"].includes(flow.task.status)) ? "查询进度" : flow.phase === "error" && ["failed","rejected","expired"].includes(flow.task?.status) ? "修正后重新检查" : "发布";
  const runtime=dom.querySelector('#publication-flow-runtime');
  const runtimeTarget=availableRuntimeEntry();
  runtime.hidden=!(runtimeTarget&&flow.phase==='completed'&&flow.task?.status==='completed'&&project?.activeRevisionId===flow.task.revisionId);
  runtime.textContent='检查采集与转发';
  runtime.disabled=data.pendingEdits||locked;
  const review = dom.querySelector("#publication-flow-review");
  review.hidden = !flow.review;
  const confirm = dom.querySelector("#publication-flow-confirm");
  confirm.hidden = flow.phase !== "review" || flow.publishClick;
  confirm.disabled = flow.publishDenied || flow.phase !== "review" || !flow.review || data.pendingEdits || flow.review.task.revisionId !== data.channelRevisionId;
  confirm.textContent = "检查与发布";
  const cancel=dom.querySelector("#publication-flow-cancel");
  cancel.hidden=singlePageEngineering()&&["preparing","submitting","publishing","waiting","unknown"].includes(flow.phase);
  cancel.disabled = ["preparing", "submitting"].includes(flow.phase);
  cancel.textContent=singlePageEngineering()?'返回修改配置':flow.phase==='completed'&&!data.channelRevisionId?'返回工程概况':'返回编辑';
  if (flow.review) {
    const summary = dom.querySelector("#publication-flow-summary"); summary.replaceChildren();
    const add = text => {const paragraph = document.createElement("p"); paragraph.textContent = text; summary.append(paragraph);};
    add(`目标节点：${flow.review.task.nodeId}`);
    if (data.setupReviewNotes?.revisionId === flow.review.task.revisionId && data.setupReviewNotes.rowVersion === flow.review.revisionRowVersion)
      for (const note of data.setupReviewNotes.notes) add(note);
    if (flow.review.mappingReview) {const mapping = document.createElement('section'); renderMappingReview(mapping, flow.review.mappingReview); summary.append(mapping);}
    if (callbacks.context?.business === 'forward') add('请核对点位的 IEC 104 地址和类型与实际装置一致；点表缺失时生成的是候选值。');
    const simulation = callbacks.context?.patrolUdpSimulation;
    if (simulation?.projectId === data.selectedProjectId && simulation.nodeId === flow.review.task.nodeId)
      add(`此试用环境可向本机 127.0.0.1:${simulation.remotePort} 发送模拟点值；自动生成的索引为测试候选，不能证明与实际接收端兼容。已有转发配置不会自动覆盖。`);
    if (flow.review.channels.length && flow.review.channels.every(channel => /^(127\.|::1$)/.test(channel.iec104Client?.remoteAddress || ''))) add("隔离模拟评审：全部采集装置使用本机回环地址。现场参数仍需按实际装置核对。");
    add(`发布当前编辑版本的完整节点配置：${flow.review.channels.length} 个通道，其中 ${flow.review.channels.filter(channel => channel.enabled).length} 个配置启用。点表与输入绑定一并发布。`);
    for (const channel of flow.review.channels.slice(0, 8)) {
      const settings = channel.iec104Client;
      add(`${channel.channelId} · ${channel.protocolId} · ${settings ? `${settings.remoteAddress}:${settings.port}` : "高级运行模型"} · ${channel.enabled ? "配置启用" : "配置停用"}`);
    }
    if (flow.review.channels.length > 8) add(`另有 ${flow.review.channels.length - 8} 个通道，发布范围包含该节点全部配置。`);
    if (data.savedChangeKinds.length) add(`本次会话保存：${data.savedChangeKinds.map(kind => ({channel: "采集连接", point: "点表", binding: "输入绑定", screen: "监控画面", alarm: "告警规则", equipment: "站点与设备", forwarding: "转发配置", control: "控制策略"})[kind]).join("、")}。`);
    add(flow.review.activationRequired ? "首次启用将应用节点配置并连接已启用设备。" : "连接参数变化可能引起重连。本次仅派发此任务，不自动重复下发。");
    dom.querySelector("#publication-dispatch-button").hidden = true;
  }
  for (const id of [...engineeringViews, 'setup'])
    dom.querySelector(`#engineering-nav-${id}`).disabled = !canSelectEngineeringView(id);
  renderForwardingEntryReason(dom.querySelector('#engineering-nav-forwarding'));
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
    runtimeReference:state.opsRuntimeReference,onConfigureRuntime:workspaces().some(w=>w.entryPath==='/engineering')?openRuntimeEngineering:undefined,
    projectId: callbacks.context?.localForward?'local-project':state.opsProjectId,onReturn:reference=>returnToAuxiliaryDevice(reference), onProjectChanged: selectOpsProject, onSessionExpired: expireSession});
}


async function openRuntimeEngineering(reference) {
  if(!workspaces().some(w=>w.entryPath==='/engineering')||reference.projectId!==state.opsProjectId)throw Error('当前没有对应工程配置权限。');
  const data=state.engineering,epoch=state.epoch;
  if(data.pendingEdits||simpleFlowLocked(data)||data.creatingDraft||data.discoveringDrafts||legacyPublicationBusy(data))throw Error('已有未保存编辑或待核验发布，请先处理当前配置。');
  if(data.loadingProjects)throw Error('正在读取工程权限，请稍后重试。');
  await loadProjects(false,false);
  if(epoch!==state.epoch||data!==state.engineering)return;
  const project=data.projects.find(p=>p.projectId===reference.projectId);
  if(!project||data.selectedProjectId!==reference.projectId)throw Error('当前配置工程与运行目标不一致，请重新核验工程权限。');
  if(project.activeRevisionId!==reference.revisionId)throw Error('已发布版本已变化，请返回运行监控重新选择目标。');
  if(data.pendingEdits||simpleFlowLocked(data))throw Error('当前编辑或发布状态已变化，请先处理。');
  data.runtimeReference={...reference,nonce:++state.opsOpenNonce};state.opsRuntimeReference=data.runtimeReference;
  data.targetView=reference.destinationId?'forwarding':'setup';
  data.runtimeNavigationPending=true;
  if(!navigate('/engineering'))data.runtimeNavigationPending=false;
}

function returnToAuxiliaryDevice(reference=state.opsReturnReference){
  if(!reference?.projectId)return;
  state.opsProjectId=reference.projectId;state.opsReturnReference={...reference,nonce:++state.opsOpenNonce};state.opsView='screen';void navigate('/ops');
}
function openAuxiliaryEngineering(reference={}){
  const data=state.engineering,projectId=reference.projectId||state.opsProjectId;
  if(data.pendingEdits||simpleFlowLocked()||data.creatingDraft||data.discoveringDrafts){data.editingMessage='已有未完成的工程编辑或发布，请先处理当前工作，再打开设备配置。';void navigate('/engineering');return;}
  if(data.selectedProjectId!==projectId){
    if(data.projects.some(project=>project.projectId===projectId)){const select=dom.querySelector('#project-select');select.value=projectId;select.dispatchEvent(new Event('change'));}
    else{stopSimplePolling();state.engineering=emptyEngineering();state.engineering.selectedProjectId=projectId;}
  }
  const next=state.engineering;next.openReference=reference.projectId?{...reference,nonce:++state.opsOpenNonce}:null;
  next.controlSection=reference.controlSection==='lighting'?'lighting':'actions';
  next.targetView=['placement','equipment','control','alarms','screens','forwarding'].includes(reference.target)?(callbacks.context?.business==='auxiliary'&&reference.target==='placement'?'equipment':reference.target):'';
  next.browsingPublished=true;next.editingRequested=false;next.view=['control','alarms','screens','forwarding'].includes(next.targetView)?'overview':next.targetView||'overview';state.opsReturnReference=next.openReference;
  void navigate('/engineering');
}

function renderRoute() {
  if (disposed) return;
  // Auxiliary history opens in the realtime point browser, preserving the exact reference.
  if (callbacks.context?.business === 'auxiliary' && state.opsView === 'history') state.opsView = 'realtime';
  updateWorkspaceTheme();
  if (currentPath === '/ops') rememberRuntimeSelection();
  reportAuxiliaryFrame();
  for (const view of ["screen", "realtime", "history", "alarms", "equipment", "control", "reports"])
    dom.querySelector(`#ops-tab-${view}`)?.setAttribute("aria-selected", String(currentPath === "/ops" && !!state.session && state.opsView === view));
  const workspaceAllowed = currentPath === '/engineering' ? activeModules.has('configuration')
    : currentPath === '/ops' ? ['monitoring','equipment','screens','alarms','history','control'].some(name=>activeModules.has(name))
      : currentPath === '/diagnostics' && activeModules.has('identity');
  if (navigationSlot && engineeringSidebar) engineeringSidebar.hidden = unifiedNavigation
    ? !activeModules.has('configuration') || !workspaces().some(workspace => workspace.entryPath === '/engineering')
    : currentPath !== '/engineering' || !workspaceAllowed || (callbacks.context?.business!=='forward' && singlePageEngineering() && singlePageSections.has(state.engineering.view));
  dom.querySelector('#scada-capability-unavailable').hidden = workspaceAllowed;
  dom.querySelector('#workspace-panel').hidden = !workspaceAllowed;
  if (!workspaceAllowed) return;
  if (currentPath !== "/engineering") ui?.updateIdentity?.({epoch: state.epoch, projectId: state.engineering.selectedProjectId,
    csrfToken: state.csrfToken, visible: false, onSessionExpired: expireSession, onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
  ui?.updateIdentityAudit?.({epoch: state.epoch, csrfToken: state.csrfToken, visible: false, onSessionExpired: expireSession});
  ui?.updatePointDiagnostics?.({business:callbacks.context?.business,localForward:!!callbacks.context?.localForward,onOpenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')?()=>navigate('/engineering'):undefined,epoch: state.epoch, maintenanceTab:unifiedNavigation ? undefined : callbacks.context?.maintenanceTab, onMaintenanceTabChanged:callbacks.context?.onMaintenanceTabChanged, csrfToken:state.csrfToken, projectId:state.opsProjectId || state.engineering.selectedProjectId, canAudit:activeModules.has("identity"), visible: currentPath === "/diagnostics" && !!state.session, onSessionExpired: expireSession});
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
    onOpenScreenConfiguration:workspaces().some(w=>w.entryPath==='/engineering')&&activeModules.has('configuration')&&activeModules.has('screens')?()=>selectEngineeringView('screens'):undefined,
    openReference:state.opsReturnReference,onOpenPoint: reference => {state.opsReturnReference=reference;state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference,nonce:++state.opsOpenNonce};state.opsView=reference.history?"history":"realtime";renderRoute();},
    onOpenAlarms: () => {state.opsView="alarms";renderRoute();},
    userName:state.session?.user?.displayName||state.session?.user?.username||'',actorUserId:state.session?.user?.userId,csrfToken:state.csrfToken,
    onOpenOpsView: view=>{if(["realtime","history","alarms","control","reports"].includes(view)){state.opsView=view;renderRoute();}},
    onOpenDiagnostics:activeModules.has('pointDiagnostics')?reference=>{if(!reference?.pointId)return;state.opsReturnReference=reference;state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference,diagnostics:true,history:false,nonce:++state.opsOpenNonce};state.opsView='realtime';renderRoute();}:undefined,
    onOpenWorkspaces:()=>void navigate('/workspaces'),onOpenPassword:()=>void navigate('/password'),onLogout:()=>callbacks.onLogout?.(),
    onOpenEngineering: workspaces().some(workspace=>workspace.entryPath==='/engineering') ? openAuxiliaryEngineering : undefined});
  if (currentPath !== "/ops" && state.ops.active) stopOpsMonitor();
  dom.querySelector("#diagnostics-panel").hidden = currentPath !== "/diagnostics";
  dom.querySelector("#ops-panel").hidden = currentPath !== "/ops";
  dom.querySelector("#engineering-panel").hidden = currentPath !== "/engineering";
  if (currentPath === "/engineering") {
    renderEngineering();
    if (!state.engineering.loaded && !state.engineering.loadingProjects) void loadProjects(false);
  }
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

function openSetupView() {
  if (unifiedNavigation && currentPath !== '/engineering') { navigate('/engineering', () => {centralPendingEngineeringView = 'setup';}); return; }
  if(!canSelectEngineeringView('setup'))return;
  if(promptForwardingLeave(openSetupView))return;
  state.engineering.resumeBuildDraft='';
  rememberBuildStep(buildDraftScope(state.engineering),'setup');
  state.engineering.targetView='';
  state.engineering.view='setup';renderEngineering();
}
dom.querySelector('#engineering-nav-setup').addEventListener('click',openSetupView);
dom.querySelector('#engineering-other-settings summary').addEventListener('click',event=>{if(firstSetupLocked())event.preventDefault();});
function selectEngineeringView(id) {
    if (unifiedNavigation && currentPath !== '/engineering') { navigate('/engineering', () => {centralPendingEngineeringView = id;}); return; }
    if (!canSelectEngineeringView(id)) return;
    if (state.engineering.view !== id && promptForwardingLeave(() => selectEngineeringView(id))) return;
    // Policy navigation prepares its own verified draft, using the same
    // editing workflow as forwarding rather than depending on that page.
    if (singlePageEngineering() && ['alarms','control'].includes(id)
        && (state.engineering.browsingPublished || !state.engineering[`${id==='alarms'?'alarm':id}RevisionId`])) {
      state.engineering.targetView=id;
      void startSimpleEditing();
      return;
    }
    if (id==='forwarding' && !state.engineering.forwardingRevisionId) {
      state.engineering.targetView='forwarding';
      void startSimpleEditing();
      return;
    }
    if (state.engineering.view === id) {renderEngineeringView(); return;}
    if (id === 'overview') {
      if (state.engineering.pendingEdits || simpleFlowLocked()) return;
      state.engineering.browsingPublished = true;
    }
    if (["preparing", "submitting"].includes(state.engineering.flow.phase)) return;
    if (id !== "publication" && state.engineering.flow.phase === "review") cancelSimpleReview(false);
    if(state.engineering.openReference?.target&&id!==state.engineering.openReference.target){if(['equipment','placement'].includes(id)){state.engineering.targetView=id;state.engineering.openReference={...state.engineering.openReference,target:id};}else{state.engineering.targetView='';state.engineering.openReference=null;}}
    const scope=id==='equipment'?buildDraftScope(state.engineering):null;
    if(scope){
      state.engineering.buildEquipmentTab='config';
      state.engineering.resumeBuildDraft='';
      rememberBuildStep(scope,'config');
    }
    state.engineering.view = id;
    renderEngineering();
}
for (const id of [...engineeringViews,'backup']) {
  dom.querySelector(`#engineering-nav-${id}`).addEventListener("click", () => selectEngineeringView(id));
}
dom.querySelector("#engineering-open-publication").addEventListener("click", () => {
  const data = state.engineering;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data) || legacyPublicationBusy(data)) return;
  state.engineering.view = "publication";
  renderEngineeringView();
  void publishSimpleConfiguration();
});
dom.querySelector("#engineering-start-edit").addEventListener("click", () => {
  state.engineering.targetView = callbacks.context?.business === 'central' && state.engineering.view === 'screens'
    ? 'screens' : state.engineering.openReference?.target || '';
  void startSimpleEditing();
});
dom.querySelector("#publication-flow-prepare").addEventListener("click", () => {
  const flow = state.engineering.flow;
  if (flow.phase === 'restore_error') void restoreSimplePublication();
  else if (flow.phase === 'pending') void publishSimpleConfiguration();
  else if (flow.legacyAwaiting) void loadPublicationTask();
  else if (flow.relatedPublicationId) void recoverRelatedPublication();
  else if (flow.phase === "unknown") void reconcileSimplePublication();
  else if (["publishing", "waiting"].includes(flow.phase) || (flow.task && flow.phase === "error" && !["failed","rejected","expired"].includes(flow.task.status))) {
    stopSimplePolling(); flow.polls = 0; flow.pollFailures = 0; void pollSimplePublication();
  } else void publishSimpleConfiguration();
});
dom.querySelector('#publication-flow-runtime').addEventListener('click',()=>{
  const data=state.engineering,project=data.projects.find(p=>p.projectId===data.selectedProjectId),flow=data.flow;
  if(data.pendingEdits||flow.phase!=='completed'||flow.task?.status!=='completed'||project?.activeRevisionId!==flow.task.revisionId)return;
  openProjectRuntime(project.projectId,{overview:true});
});
dom.querySelector("#publication-flow-confirm").addEventListener("click", () => void publishSimpleConfiguration());
dom.querySelector("#publication-flow-cancel").addEventListener("click", () => cancelSimpleReview());
dom.querySelector("#publication-target-select").addEventListener("change", event => {
  const data = state.engineering;
  if (simpleFlowLocked(data) || !data.flow.nodes.includes(event.currentTarget.value)) return;
  data.flow.nodeId = event.currentTarget.value;
  renderEngineering();
});
dom.querySelector("#engineering-draft-close").addEventListener("click", () => {
  dom.querySelector("#engineering-draft-selector").open = false;
  dom.querySelector("#draft-create-title").focus({preventScroll: true});
});
dom.querySelector("#engineering-back-button").addEventListener("click", () => navigate("/workspaces"));
dom.querySelector("#project-select").addEventListener("change", event => {
  if (state.engineering.pendingEdits || simpleFlowLocked() || state.engineering.creatingDraft || state.engineering.discoveringDrafts) {event.currentTarget.value = state.engineering.selectedProjectId; return;}
  resetSimpleScope();state.engineering.openReference=null;state.engineering.targetView="";
  state.engineering.selectedProjectId = event.currentTarget.value;
  state.engineering.browsingPublished = true;state.engineering.editingRequested = false;
  const published = !!state.engineering.projects.find(project => project.projectId === event.currentTarget.value)?.activeRevisionId;
  if (state.engineering.view !== 'backup') state.engineering.view = published ? 'overview' : 'setup';
  state.engineering.browsingPublished = published;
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
  clearRuntimeModelFile();
  state.engineering.draftCreateSerial++;
  state.engineering.creatingDraft = false;
  state.engineering.draftCreateMessage = "";
  state.engineering.channelRevisionId = "";
  state.engineering.sealedRevisionId = "";
  state.engineering.channelRefreshVersion++;
  state.engineering.pointRevisionId = "";
  state.engineering.pointRefreshVersion++;
  state.engineering.bindingRevisionId = "";
  state.engineering.screenRevisionId = "";
  state.engineering.alarmRevisionId = "";
  state.engineering.equipmentRevisionId = "";
    state.engineering.controlRevisionId = "";
    state.engineering.forwardingRevisionId = "";
  state.engineering.alarmRefreshVersion++;
  state.engineering.equipmentRefreshVersion++;
    state.engineering.controlRefreshVersion++;
    state.engineering.forwardingRefreshVersion++;
  state.engineering.bindingRefreshVersion++;
  dom.querySelector("#draft-prepare-revision-version").value = "";
  dom.querySelector("#draft-prepare-artifact-version").value = "";
  dom.querySelector("#publication-create-source-version").value = "";
  dom.querySelector("#publication-create-artifact-version").value = "";
  renderEngineering();
  void discoverEngineeringDrafts();
});
dom.querySelector("#publication-task-form").addEventListener("submit", event => {
  event.preventDefault();
  void loadPublicationTask();
});
dom.querySelector("#publication-create-form").addEventListener("submit", event => {
  event.preventDefault();
  void createPublicationTask();
});
dom.querySelector("#draft-create-form").addEventListener("submit", event => {
  event.preventDefault();
  void createDraftRevision();
});
dom.querySelector("#draft-find-button").addEventListener("click", () =>
  void findDraftRevision());
dom.querySelector("#publication-source-button").addEventListener("click", () =>
  void loadPublicationSource());
dom.querySelector("#draft-prepare-check").addEventListener("click", () =>
  void loadDraftArtifactVersions());
dom.querySelector("#draft-prepare-save").addEventListener("click", () =>
  void saveDraftArtifact());
dom.querySelector("#draft-runtime-model").addEventListener("change", event => {
  const file = event.currentTarget.files?.[0];
  if (file && (!file.size || file.size > 8 * 1024 * 1024)) {
    clearRuntimeModelFile();
    state.engineering.draftArtifactMessage = "请选择非空且不超过 8 MiB 的运行模型 JSON。";
  } else state.engineering.runtimeModelFile = file || null;
  renderEngineering();
});
dom.querySelector("#draft-runtime-model-clear").addEventListener("click", () => {
  clearRuntimeModelFile(); renderEngineering();
});
dom.querySelector("#publication-create-revision").addEventListener("input", clearPublicationSource);
dom.querySelector("#publication-create-node").addEventListener("input", clearPublicationSource);
dom.querySelector("#publication-dispatch-button").addEventListener("click", () =>
  void dispatchPublicationTask());
dom.querySelector("#load-more-projects").addEventListener("click", () =>
  void loadProjects(Boolean(state.engineering.projectCursor)));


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
      forwardingLeaveHandler = null;
      stopSimplePolling(); stopOpsMonitor(); ui.reset();
      state.engineering = emptyEngineering();
      state.opsView = (next.context?.business === 'central' ? centralRuntimeDefault(nextModules) : runtimeEntry(next.context?.business, nextModules)?.view) || "screen";
      state.opsAutoSelectScreen = next.context?.business === 'central' && state.opsView === 'screen'; state.opsOpenPoint = null;
      // The business entry opens setup, including when the chosen project
      // already has an active revision. ProjectSetup still requires an
      // explicit draft before editing an active project.
      if (nextPath === '/engineering' && ['forward', 'auxiliary', 'central'].includes(next.context?.business)
          && nextModules.has('configuration')) {
        state.engineering.view = 'setup';
        state.engineering.browsingPublished = false;
      }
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
      stopSimplePolling(); stopOpsMonitor(); ui.reset();
      ++state.epoch;
      for (const request of requests) request.abort(); requests.clear();
      state.engineering.loadingProjects = false;
      state.engineering.loadingPublication = false;
      state.engineering.loadingDraftArtifact = false;
      state.engineering.loadingPublicationSource = false;
      state.engineering.discoveringDrafts = false;
      // Keep saved draft/publication and source-navigation context in this controller,
      // but every workspace remount gets new effects and subscription generations.
    }
    state.session = next.session;
    state.csrfToken = typeof next.session?.csrfToken === "string" ? next.session.csrfToken : "";
    currentPath = nextPath;
    if (nextPath === '/engineering' && centralPendingEngineeringView) {
      const target = centralPendingEngineeringView; centralPendingEngineeringView = null;
      if (target === 'setup') openSetupView(); else selectEngineeringView(target);
    }
    if (changedWorkspace && nextPath === '/engineering' && next.context?.business === 'forward' && state.engineering.flow.phase === 'completed' && state.engineering.view !== 'backup') {
      state.engineering.view = 'setup'; state.engineering.showCompletedPublication = false;
    }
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
    if (unifiedNavigation && nextPath !== '/engineering') renderEngineeringView();
    renderRoute();
    const runtimeData=state.engineering;
    if(currentPath==='/engineering'&&activeModules.has('configuration')&&runtimeData.runtimeNavigationPending){
      runtimeData.runtimeNavigationPending=false;
      const runtimeEpoch=state.epoch;
      void startSimpleEditing().then(()=>{
        if(runtimeEpoch!==state.epoch||runtimeData!==state.engineering)return;
        runtimeData.view=runtimeData.targetView;renderEngineering();
        if(singlePageEngineering()&&runtimeData.runtimeReference?.destinationId&&runtimeData.forwardingRevisionId)openInlineSection('forwarding');
      });
    }
  }
  function deactivate() {
    if (disposed) return;
    disposed = true;
    forwardingLeaveHandler = null;
    ++state.epoch; stopSimplePolling(); stopOpsMonitor();
    for (const request of requests) request.abort(); requests.clear();
    state.session = null;
    globalThis.removeEventListener('powercomm:central-runtime-overview', openCentralRuntimeOverview);
    callbacks.context?.setWorkspaceNavigationLock?.(false);
    restoreEngineeringSidebar();
  }
  function dispose() {
    if (cleaned) return;
    cleaned = true;
    disposed = true; ++state.epoch; stopSimplePolling(); stopOpsMonitor();
    for (const request of requests) request.abort(); requests.clear();
    state.session = null;
    globalThis.removeEventListener('powercomm:central-runtime-overview', openCentralRuntimeOverview);
    restoreEngineeringSidebar();
    ui.dispose();
  }
  update(initial);
  return {update, canNavigate, deactivate, dispose, auxiliaryNavigate(action={}){
    if(disposed||callbacks.context?.business!=='auxiliary')return;
    if(action.workspace==='engineering'){
      if(!workspaces().some(workspace=>workspace.entryPath==='/engineering'))return;
      if(action.view==='control'&&canSelectEngineeringView('control'))state.engineering.controlSection=action.controlSection==='lighting'?'lighting':'actions';
      if(action.view==='setup')openSetupView();else if(action.view)selectEngineeringView(action.view);else navigate('/engineering');
    }else if(action.workspace==='ops'){
      if(!workspaces().some(workspace=>workspace.entryPath==='/ops'))return;
      if(!canNavigate('/ops'))return;
      if(action.view)state.opsView=action.view;
      if(currentPath==='/ops')renderRoute();else navigate('/ops');
    }else if(action.workspace==='diagnostics'&&workspaces().some(workspace=>workspace.entryPath==='/diagnostics'))navigate('/diagnostics');
  }};
}
