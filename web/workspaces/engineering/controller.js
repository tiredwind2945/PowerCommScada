import {recoverPublicationRead} from '../../features/project/publication-read.mjs';
import {invalidateChangedAuthority} from '../../shared/lifecycle/authority-events.mjs';
import {hasBundlePublication,readBundlePublication} from '../../features/publication/bundle-workflow.mjs';
import {pendingGraphRestore} from '../../features/screens/graph-versions.mjs';
import {verifyGraphPublication} from '../../features/screens/graph-preflight.mjs';
import {findScreenBatches} from '../../features/screens/batch-save.mjs';
import {findPendingEquipmentOperations} from '../../features/equipment/pending.mjs';
import {createEquipmentScopeClient} from '../../features/equipment/scope-client.mjs';
import {createPublicationRecovery, createPublicationState, publicationEditingLocked, publicationRecoveryStatus, publicationStatusNames, resolvePublicationReviewFailure} from '../../features/project/publication-recovery.mjs';
import {confirmPublicationImpact,needsPublicationImpactReview,readPublicationImpact,samePublicationImpact} from '../../features/project/publication-impact.mjs';
import {publishFromExplicitClick} from '../../features/project/publish-from-click.mjs';
import {publicationPresentation,publicationVersions,singlePageView} from '../../features/project/publication-presentation.mjs';
import {renderMappingReview} from '../../features/forwarding/forward-mapping-review.mjs';
import {canSwitchConfigurationSection, configurationSectionLabels} from '../../features/common/configuration-navigation.mjs';
import {firstForwardSetupIncomplete} from './first-forward-setup.mjs';
import {createLocalForwardClient} from '../../features/project/local-forward-client.mjs';
import {rememberBuildStep,resumedBuildTab} from '../../features/auxiliary/engineering/build-progress.mjs';
import {responseJson, publicError, pointIdPattern} from '../../shared/http/scada-http.mjs';
import {createRequestScope} from '../../shared/lifecycle/request-scope.mjs';

const API = Object.freeze({
  projects: "/api/v1/projects",
  publicationTasks: "/api/v1/publication-tasks",
  activationTasks: "/api/v1/activation-tasks",
  publicationSource: "/api/v1/publication-sources",
  draftArtifacts: "/api/v1/draft-artifacts",
  draftRevisions: "/api/v1/draft-revisions",
});

const viewModules = {
  updatePublicationBatch:'configuration', updateEquipmentPlacement:'equipment', updatePublishedConfiguration:'configuration',
  updateProjectSetup:'configuration', updateIdentity:'identity', updateForwarding:'forwarding',
  updateEquipment:'equipment', updateAlarms:'alarms', updateScreens:'screens', updateAcquisition:'acquisition',
  update:'acquisition', updatePoints:'points', updateBindings:'points', updateControl:'control',
};

function emptyEngineering() {
  return { projects: [], projectCursor: null, selectedProjectId: "",
    loaded: false, openReference: null, targetView: "",
    view: "overview", browsingPublished: true, pendingEdits: false, pendingSources: {}, draftPanelRevision: null, sealedRevisionId: "", setupGeneration: null,
    resumeBuildDraft:'',buildEquipmentTab:'config',buildDraftError:'',
    loadingProjects: false, projectLoadDone: null, projectLoadError: null, message: "",
    publicationInspection: null, loadingPublication: false,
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
    flow: createPublicationState() };
}

/** Owns the engineering page for one mounted SCADA surface. */
export function mountEngineeringWorkspace({container, views, unifiedNavigation, host, runtime,
  navigate, expireSession, onAlarmConfigurationChanged}) {
  const layout = container.closest?.('.pc-workspace-layout');
  const engineeringSidebar = container.querySelector('.engineering-sidebar');
  const engineeringLayout = container.querySelector('#engineering-layout');
  const forwardingNavigation = engineeringSidebar?.querySelector('#engineering-nav-forwarding');
  const engineeringNavigation = engineeringSidebar?.querySelector('.engineering-navigation');
  const engineeringMore = engineeringSidebar?.querySelector('#engineering-other-settings');
  const engineeringUsers = engineeringSidebar?.querySelector('#engineering-nav-users');
  const centralExtraSlot = layout?.querySelector('#central-extra-navigation');
  const centralUsersSlot = layout?.querySelector('#central-maintenance-users-slot');
  const originalEngineeringOrder = engineeringNavigation ? [...engineeringNavigation.children] : [];
  if (unifiedNavigation) {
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
  const navigationSlot = layout?.querySelector('#scada-engineering-navigation-slot');
  if (engineeringSidebar && engineeringLayout && navigationSlot) {
    navigationSlot.append(engineeringSidebar);
    container.dataset.engineeringNavigation = 'embedded';
  }
  const dom = {querySelector: selector => container.querySelector(selector)
    || engineeringSidebar?.querySelector(selector)
    || (engineeringMore?.matches(selector) ? engineeringMore : engineeringMore?.querySelector(selector))
    || (engineeringUsers?.matches(selector) ? engineeringUsers : null)};
  function restoreEngineeringSidebar() {
    for (const item of originalEngineeringOrder) engineeringNavigation.append(item);
    if (engineeringMore && engineeringUsers && engineeringUsers.parentNode !== engineeringMore) engineeringMore.prepend(engineeringUsers);
    if (engineeringMore && engineeringSidebar && engineeringMore.parentNode !== engineeringSidebar) engineeringSidebar.insertBefore(engineeringMore, engineeringSidebar.querySelector('#engineering-back-button'));
    if (forwardingNavigation && engineeringNavigation && forwardingNavigation.parentNode !== engineeringNavigation)
      engineeringNavigation.insertBefore(forwardingNavigation, engineeringNavigation.querySelector('#engineering-nav-alarms'));
    if (navigationSlot && engineeringSidebar?.parentNode === navigationSlot && engineeringLayout) {
      engineeringLayout.prepend(engineeringSidebar);
      engineeringSidebar.hidden = false;
      delete container.dataset.engineeringNavigation;
    }
  }

  let disposed = false;
  let engineering = emptyEngineering();
  let forwardingLeaveHandler = null;
  let maintenanceLeaveDialog = null;
  let approvedMaintenanceExit = null;
  let centralPendingEngineeringView = null;
  let alarmPublication = null;
  const ui = new Proxy(views, {get(target, name) {
    if (viewModules[name] && !host.modules.has(viewModules[name])) return () => {};
    return target[name];
  }});
  const requests = createRequestScope(() => {
    if (!disposed) host.context?.onAuthorizationChanged?.();
  });
  const {fetch} = requests;
  const listeners = new AbortController();
  const listen = (element, type, handler) => element.addEventListener(type, handler, {signal:listeners.signal});

  const errorDialog = dom.querySelector('#engineering-error-dialog');
  function showEngineeringError(message) {
    if (!message || disposed || host.path !== '/engineering') return;
    dom.querySelector('#engineering-error-message').textContent = message;
    if (!errorDialog.open) errorDialog.showModal();
  }

  const {apply:applySimpleTask, lookup:lookupPublication, submit:submitPublication,
    remember:rememberSimplePublication, restore:restoreSimplePublication,
    related:recoverRelatedPublication, poll:pollSimplePublication, reconcile:reconcileSimplePublication,
    stop:stopSimplePolling} = createPublicationRecovery({
    scope:() => {
      const data = engineering, flow = data.flow, epoch = host.epoch, generation = flow.generation, projectId = data.selectedProjectId;
      return {flow, projectId, actor:host.session?.user?.userId, activeRevisionId:data.projects.find(item=>item.projectId===projectId)?.activeRevisionId,
        current:()=>!disposed&&data===engineering&&flow===data.flow&&epoch===host.epoch
          &&generation===flow.generation&&projectId===data.selectedProjectId&&host.path==='/engineering'};
    },
    createClient:simpleClient, hasPartitionTask:hasBundlePublication, onChange:renderEngineering,
    onError:flowFailure, onSessionExpired:expireSession,
    onTask:(task, flow) => {
      const data = engineering;
      data.publicationInspection = null;
      if (!flow.task) {
        data.showOriginalPublication = false; data.showCompletedPublication = false;
        data.editingMessage = flow.message;
        if (data.view === 'publication') data.view = 'setup';
        return;
      }
      dom.querySelector('#publication-task-id').value = task.publicationId;
      if (flow.phase !== 'completed') return;
      if (task.revisionId === data.channelRevisionId) {data.sealedRevisionId = task.revisionId; retirePublishedDraft();}
      data.editingMessage = flow.message;
      if (flow.enterRuntimeOnComplete)
        void completePublicationRuntime(task, {...flow.runtimeTarget, nodeId:flow.runtimeTarget?.nodeId||task.nodeId});
      else if (!data.loadingProjects && !data.loadingPublication && data.projects.some(project=>project.projectId===task.projectId&&project.activeRevisionId!==task.revisionId))
        void loadProjects(false,false);
    },
  });
  function activeMaintenanceEdit() {
    const {maintenanceEdit,view,selectedProjectId} = engineering;
    return host.path==='/engineering' && maintenanceEdit?.view===view &&
      maintenanceEdit.projectId===selectedProjectId ? maintenanceEdit : null;
  }
  function proceedAfterMaintenanceConfirmation(edit,proceed) {
    const previous=approvedMaintenanceExit;
    approvedMaintenanceExit=edit;
    try {proceed();}
    finally {approvedMaintenanceExit=previous;}
  }
  function promptMaintenanceLeave(proceed) {
    const edit=activeMaintenanceEdit();
    if(!edit||edit===approvedMaintenanceExit)return false;
    if(maintenanceLeaveDialog?.open)return true;
    const data=engineering,epoch=host.epoch,document=errorDialog.ownerDocument;
    const dialog=document.createElement('dialog');
    dialog.className='eg-dialog';
    dialog.setAttribute('aria-labelledby','maintenance-exit-title');
    const append=(tag,value,parent=dialog)=>{
      const node=document.createElement(tag);node.textContent=value;parent.append(node);return node;
    };
    const header=append('div','');header.className='eg-dialog-header';
    append('h2','退出编辑？',header).id='maintenance-exit-title';
    const body=append('div','');body.className='eg-dialog-body';
    append('p',`离开后会退出${edit.view==='forwarding'?'转发':'采集'}维护的编辑模式。已保存的草稿会保留，不会自动生效。`,body);
    const form=append('form','');form.method='dialog';form.className='eg-dialog-footer';
    const stay=append('button','继续编辑',form);stay.value='stay';stay.className='eg-button primary';stay.autofocus=true;
    const exit=append('button','退出编辑',form);exit.value='leave';exit.className='eg-button';
    maintenanceLeaveDialog=dialog;
    (errorDialog.closest('.pc-app-shell')||document.body).append(dialog);
    dialog.addEventListener('close',()=>{
      if(maintenanceLeaveDialog===dialog)maintenanceLeaveDialog=null;
      dialog.remove();
      if(dialog.returnValue==='leave'&&!disposed&&data===engineering&&epoch===host.epoch&&
          activeMaintenanceEdit()===edit&&!data.pendingEdits&&!data.creatingDraft&&
          !legacyPublicationBusy(data)&&!simpleFlowLocked(data))
        proceedAfterMaintenanceConfirmation(edit,proceed);
    },{once:true});
    dialog.showModal();
    return true;
  }
  listen(window,'beforeunload',event=>{
    if(!activeMaintenanceEdit())return;
    event.preventDefault();event.returnValue='';
  });
  function canPromptForwardingLeave() {
    const data = engineering;
    return ['forward','auxiliary','central'].includes(host.context?.business) && host.path === '/engineering' && data.view === 'forwarding'
      && !!data.pendingSources.forwarding && typeof forwardingLeaveHandler === 'function' && forwardingLeaveHandler.canPrompt?.() === true
      && !Object.entries(data.pendingSources).some(([owner,pending]) => owner !== 'forwarding' && pending)
      && !data.creatingDraft && !data.discoveringDrafts && !legacyPublicationBusy(data) && !simpleFlowLocked(data);
  }
  function promptForwardingLeave(proceed) {
    if (!canPromptForwardingLeave()) return false;
    const data = engineering, epoch = host.epoch, edit=activeMaintenanceEdit();
    return forwardingLeaveHandler(() => {
      if (!disposed && data === engineering && epoch === host.epoch)
        proceedAfterMaintenanceConfirmation(edit,proceed);
    }) === true;
  }
  function canNavigate(toPath, retry) {
    if (disposed || toPath === host.path) return true;
    if (host.path === '/ops') return canLeaveAlarmConfiguration();
    if (host.path !== '/engineering') return true;
    const data = engineering;
    if (firstSetupLocked() && ['/ops','/diagnostics','/workspaces'].includes(toPath)) {
      showEngineeringError('请先完成采集装置、接收端和点表配置并生成工程。');
      return false;
    }
    const publicationBlocksExit = simpleFlowLocked(data) && (data.dispatchingPublication
      || !['restoring','restore_error'].includes(data.flow.phase));
    const proceed=retry || (()=>navigate(toPath));
    if (!data.pendingEdits && !data.creatingDraft && !legacyPublicationBusy(data) && !publicationBlocksExit)
      return !promptMaintenanceLeave(proceed);
    if (promptForwardingLeave(proceed)) return false;
    showEngineeringError('请先保存、取消或核验当前编辑，再离开工程配置。');
    if (data.pendingSources.identity) data.view = "users";
    if (data.pendingSources.placement) data.view = "placement";
    renderEngineering(); return false;
  }
  function firstSetupLocked() {
    if (host.context?.localForward) return false;
    const data=engineering;
    const project=data.projects.find(item=>item.projectId===data.selectedProjectId);
    const generated=data.setupGeneration?.projectId===project?.projectId && data.setupGeneration?.revisionId===data.channelRevisionId && data.setupGeneration.generated;
    return firstForwardSetupIncomplete({business:host.context?.business,project,generated});
  }
  function enterPublishedRuntime() {
    const data=engineering, intent=data.runtimeAfterPublication;
    if(!intent||disposed||host.path!=='/engineering'||data.selectedProjectId!==intent.projectId
        ||data.pendingEdits||data.creatingDraft||data.discoveringDrafts||data.loadingProjects
        ||simpleFlowLocked(data)||legacyPublicationBusy(data))return;
    if(!data.projects.some(project=>project.projectId===intent.projectId&&project.activeRevisionId===intent.revisionId))return;
    runtime.openProject(intent.projectId,{realtime:!intent.openMonitor,overview:intent.openMonitor,
      publicationTarget:!intent.openMonitor&&intent.target?{...intent.target,projectId:intent.projectId,revisionId:intent.revisionId}:null});
  }
  const engineeringCapabilities = {overview:'configuration', setup:'configuration', acquisition:'acquisition',
    forwarding:'forwarding', equipment:'equipment', control:'control', alarms:'alarms',
    screens:'screens', placement:'equipment', publication:'configuration', users:'identity', backup:'configuration'};
  function canSelectEngineeringView(next) {
    const data = engineering;
    if (host.context?.business === 'central' && next === 'screens' && !host.modules.has('configuration')) return false;
    if (['central','auxiliary'].includes(host.context?.business) && next === 'placement') return false;
    if (host.path === '/engineering' && host.context?.business === 'forward' && !host.context?.localForward && next === 'forwarding' && !data.projects.find(item=>item.projectId===data.selectedProjectId)?.activeRevisionId) return false;
    if (firstSetupLocked() && !['setup','backup'].includes(next) && !(next === 'publication' && data.flow.phase === 'unknown' && data.flow.task)) return false;
    if (data.browsingPublished && ['setup', 'forwarding', 'control', 'alarms', 'screens'].includes(next)
        && !(singlePageEngineering() && ['setup','forwarding','alarms','control'].includes(next))
        && !(host.context?.business==='central' && next==='screens')) return false;
    const pendingSections = Object.entries(data.pendingSources).filter(([, pending]) => pending).map(([source]) =>
      source === 'identity' ? 'users' : source === 'setup' && data.view === 'backup' ? 'backup' : source);
    return host.modules.has(engineeringCapabilities[next]) && canSwitchConfigurationSection({
      current: data.view, next, pending: data.pendingEdits && !canPromptForwardingLeave(),
      pendingOwner: pendingSections.length === 1 ? pendingSections[0] : undefined,
      busy: simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts || legacyPublicationBusy(data),
      recoverySection: ['review', 'publishing', 'waiting', 'unknown'].includes(data.flow.phase) ? 'publication' : undefined,
    });
  }
  function renderForwardingEntryReason(nav) {
    const data=engineering;
    const blocked=nav.disabled&&!nav.hidden&&host.context?.business==='forward';
    nav.title=!blocked?'':simpleFlowLocked(data)?'发布尚未结束，请核查原任务。':data.pendingEdits?'':!data.projects.find(p=>p.projectId===data.selectedProjectId)?.activeRevisionId?'请先完成采集配置并发布。':'当前配置尚未就绪。';
  }
  const singlePageEngineering = () => ["forward", "auxiliary", "central"].includes(host.context?.business);
  const maintenanceViews = new Set(['setup','forwarding']);
  function scopesMaintenanceEditing(project) {
    return !!project&&(!!host.context?.localForward||host.context?.business==='auxiliary'&&!!project.activeRevisionId);
  }
  function beginMaintenanceEditing(data,view) {
    const project=data.projects.find(item=>item.projectId===data.selectedProjectId);
    if(scopesMaintenanceEditing(project)&&maintenanceViews.has(view))
      data.maintenanceEdit={projectId:project.projectId,view};
  }
  const singlePageSections = new Set(["overview", "setup", "acquisition", "forwarding", "publication"]);
  const sharedEngineeringView = view => singlePageSections.has(view) && !(host.context?.business==='central' && view==='acquisition');
  function usesPublishedConfiguration(view) {
    const business = host.context?.business;
    return view === 'overview' || view === 'acquisition' && business !== 'central'
      || view === 'equipment' && business !== 'auxiliary';
  }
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
   if(host.context?.business!=='auxiliary'||auxiliaryFrameQueued)return;
   auxiliaryFrameQueued=true;queueMicrotask(()=>{
    auxiliaryFrameQueued=false;if(disposed)return;
    const navigation=Object.fromEntries(['setup',...engineeringViews].map(id=>{const button=dom.querySelector(`#engineering-nav-${id}`);return [id,{hidden:!!button?.hidden,disabled:!button||button.disabled}];}));
    const next={engineeringView:engineering.view,controlSection:engineering.controlSection||'actions',opsView:runtime.view,pending:engineering.pendingEdits||simpleFlowLocked(),navigation};
    const key=JSON.stringify(next);if(key===auxiliaryFrameKey)return;auxiliaryFrameKey=key;host.onAuxiliaryState(next);
   });
  }
  function syncAlarmRulesNavigation() {
    const nav = dom.querySelector('#engineering-nav-alarms');
    const inRuntime = unifiedNavigation && host.path === '/ops' && host.modules.has('configuration')
      && host.hasWorkspace('/engineering') && runtime.showingAlarmRules;
    const selected = !nav.hidden && (inRuntime || host.path === '/engineering' && engineering.view === 'alarms');
    const wasSelected = nav.getAttribute('aria-current') === 'page';
    nav.setAttribute('aria-current', selected ? 'page' : 'false');
    if (selected && inRuntime && !wasSelected) nav.scrollIntoView({block:'nearest', inline:'nearest'});
    return selected && inRuntime;
  }
  function renderEngineeringView() {
    if (disposed) return;
    reportAuxiliaryFrame();
    const view = engineering.view;
    const single = singlePageEngineering() && (sharedEngineeringView(view) || view === 'backup');
    const setupRoot = dom.querySelector("#engineering-setup-root");
    const projectBar = dom.querySelector('.engineering-project-bar');
    const {flow, projects} = engineering;
    projectBar.hidden = flow.inline&&!!(flow.inputProgress||flow.partitionProgress||flow.task)
      || view === 'users' || host.context?.business === 'central' && !projects.length;
    const separateForwarding = view === 'forwarding';
    dom.querySelector('#engineering-panel').dataset.forwardingView=String(separateForwarding);
    dom.querySelector('#engineering-main').dataset.auxiliaryEquipment=String(host.context?.business==='auxiliary'&&view==='equipment');
    const forwardingView = dom.querySelector('#engineering-forwarding-view');
    const forwardingParent = dom.querySelector('#engineering-forward-details');
    if (separateForwarding && forwardingView.parentNode !== dom.querySelector('#engineering-main')) projectBar.before(forwardingView);
    if (!separateForwarding && forwardingView.parentNode !== forwardingParent) forwardingParent.append(forwardingView);
    if (single && setupRoot.parentNode !== dom.querySelector("#engineering-main"))
      dom.querySelector("#engineering-main").insertBefore(setupRoot, dom.querySelector("#engineering-advanced-details"));
    const advanced = dom.querySelector('#engineering-advanced-details');
    if (engineering.inlineAdvancedSingle !== single) { advanced.open = !single; engineering.inlineAdvancedSingle = single; }
    advanced.hidden = single;
    const advancedSummary=advanced.querySelector(':scope > summary');
    if(advancedSummary)advancedSummary.textContent='高级配置与核查';
    dom.querySelector("#engineering-panel").classList.toggle("pc-single-engineering", single);
    dom.querySelector('#engineering-setup-root').hidden = view !== 'setup';
    dom.querySelector('#engineering-layout').hidden = view === 'setup';
    dom.querySelector("#engineering-main").setAttribute("data-identity-view", String(view === "users"));
    dom.querySelector("#engineering-main").setAttribute("data-screen-view", String(host.context?.business === 'central' && view === 'screens'));
    dom.querySelector("#engineering-main").setAttribute("data-project-choice", String(engineering.projects.length > 1 || !!engineering.projectCursor));
    if (engineering.renderedView !== view) {
      const main = dom.querySelector("#engineering-main");
      main.scrollTop = 0;
      main.scrollLeft = 0;
      engineering.renderedView = view;
    }
    for (const id of engineeringViews) {
      dom.querySelector(`#engineering-${id}-view`).hidden = id !== view;
      if (id !== 'alarms') dom.querySelector(`#engineering-nav-${id}`).setAttribute("aria-current", id === view && host.path === '/engineering' ? "page" : "false");
    }
    dom.querySelector('#engineering-nav-setup').setAttribute('aria-current', view === 'setup' && host.path === '/engineering' ? 'page' : 'false');
    const backupNav = dom.querySelector('#engineering-nav-backup');
    backupNav.hidden = !singlePageEngineering() || !host.modules.has('configuration');
    backupNav.setAttribute('aria-current', view === 'backup' && host.path === '/engineering' ? 'page' : 'false');
    const published = engineering.browsingPublished;
    const setupLocked = firstSetupLocked();
    host.context?.setWorkspaceNavigationLock?.(setupLocked);
    const moreSettings=dom.querySelector('#engineering-other-settings');
    if(setupLocked) moreSettings.open=false;
    moreSettings.querySelector('summary').setAttribute('aria-disabled',String(setupLocked));
    moreSettings.querySelector('summary').title=setupLocked?'请先完成并生成工程':'';
    dom.querySelector('#engineering-main').setAttribute('data-published-view', String(published));
    for (const id of ['forwarding', 'control', 'alarms', 'screens', 'publication'])
      dom.querySelector(`#engineering-nav-${id}`).hidden = published && id !== 'publication'
        && !(singlePageEngineering() && ['alarms','control'].includes(id));
    if (host.context?.localForward) {
      dom.querySelector('#engineering-nav-publication').hidden = true;
      dom.querySelector('#engineering-nav-users').hidden = true;
    }
    if (host.context?.business === 'central') dom.querySelector('#engineering-nav-screens').hidden = false;
    dom.querySelector('#engineering-nav-publication').querySelector('span').textContent = published ? '发布状态核查' : '检查与发布';
    dom.querySelector('#publication-flow-panel').hidden = !!engineering.partitionPublication || hasBundlePublication({actorUserId:host.session?.user?.userId,projectId:engineering.selectedProjectId}) || published && !engineering.flow.task;
    dom.querySelector('#publication-flow-title').textContent = published && !engineering.flow.task ? '发布状态核查' : '发布配置';
    dom.querySelector('#engineering-nav-setup').hidden = published;dom.querySelector('#engineering-nav-setup').disabled=engineering.pendingEdits&&!canPromptForwardingLeave()||simpleFlowLocked();
    if (published && usesPublishedConfiguration(view)) {
      dom.querySelector('#engineering-overview-view').hidden = false;
      dom.querySelector('#engineering-acquisition-view').hidden = true;
      dom.querySelector('#engineering-equipment-view').hidden = true;
    }
    for (const [id, capability] of Object.entries(engineeringCapabilities)) {
      const nav = dom.querySelector(`#engineering-nav-${id}`);
      if (!host.modules.has(capability)) nav.hidden = true;
      nav.disabled = !canSelectEngineeringView(id);
      if(id==='forwarding')renderForwardingEntryReason(nav);
    }
    if (host.context?.business === 'central' && !host.modules.has('configuration')) dom.querySelector('#engineering-nav-screens').hidden = true;
    dom.querySelector('#engineering-nav-placement').hidden=['central','auxiliary'].includes(host.context?.business)||!host.modules.has('equipment');
    if(host.context?.business==='auxiliary'){dom.querySelector('#engineering-nav-equipment span').textContent='设备配置';dom.querySelector('#engineering-equipment-view').setAttribute('aria-label','设备配置');}
    if(host.context?.business==='central')dom.querySelector('#engineering-nav-acquisition').hidden=!host.modules.has('acquisition');
    for (const id of ['acquisition', 'forwarding'])
      dom.querySelector(`#engineering-nav-${id}`).querySelector('span').textContent = host.context?.business === 'central' && id === 'acquisition' ? '历史采集配置' : configurationSectionLabels[id];
    const pointSummary=dom.querySelector('#engineering-point-details').querySelector('summary');
    pointSummary.textContent=host.context?.business==='central'?'历史数据':'点位维护与输入绑定';
    pointSummary.hidden=host.context?.business==='central';
    if(host.context?.business==='central') dom.querySelector('#engineering-nav-setup span').textContent='采集配置';
    if(host.context?.business==='central') dom.querySelector('#engineering-nav-screens span').textContent='接线图配置';
    if (singlePageEngineering()) {
      for (const id of ['overview','acquisition','forwarding','publication']) dom.querySelector(`#engineering-nav-${id}`).hidden=true;
      if(host.context?.business==='forward') for(const id of ['control','alarms','equipment','screens','placement']) dom.querySelector(`#engineering-nav-${id}`).hidden=true;
      dom.querySelector('#engineering-nav-setup').hidden=false;
      dom.querySelector('#engineering-nav-setup span').textContent='采集配置';
      if(host.modules.has('forwarding')) dom.querySelector('#engineering-nav-forwarding').hidden=false;
      if(host.context?.business==='central')dom.querySelector('#engineering-nav-acquisition').hidden=!host.modules.has('acquisition');
    }
    syncAlarmRulesNavigation();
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
      const presentation=publicationPresentation(engineering.flow,{view:engineering.view,showOriginal:engineering.showOriginalPublication,showCompleted:engineering.showCompletedPublication});
      const automaticPublish=['preparing','review','submitting','publishing','completed'].includes(engineering.flow.phase)&&!!engineering.flow.publishClick||engineering.flow.enterRuntimeOnComplete&&['publishing','completed'].includes(engineering.flow.phase);
      const showPublication=view!=='backup'&&!engineering.flow.inline&&((presentation.visible&&!automaticPublish)||(engineering.partitionPublication&&engineering.view==='publication'));
      const focusPublication=showPublication&&host.context?.business==='forward'&&presentation.focused;
      setupRoot.hidden=focusPublication||separateForwarding;
      dom.querySelector('#engineering-advanced-details').hidden=true;
      if(host.context?.business==='forward'){
        dom.querySelector('#publication-flow-title').textContent=presentation.title;
        dom.querySelector('#publication-flow-description').textContent=presentation.description;
      }
      dom.querySelector('#engineering-publication-view').hidden = !showPublication;
      if(showPublication&&engineering.view==='publication'&&engineering.flow.phase!=='completed'&&!engineering.inlinePublicationVisible) window.requestAnimationFrame(()=>{if(!disposed)openInlineSection('publication');});
      engineering.inlinePublicationVisible=showPublication;
    } else {
      if(singlePageEngineering()&&engineeringSidebar)engineeringSidebar.hidden=false;
      for (const id of ['engineering-point-details','engineering-forward-details']) {const element=dom.querySelector(`#${id}`);element.hidden=false;element.open=true;}
      if(host.context?.business==='central')dom.querySelector('#engineering-point-details').hidden=view!=='acquisition';
    }
  }
  function graphRestorePending(data) {
    return host.context?.business==='central' && !!pendingGraphRestore({
      actorUserId:host.session?.user?.userId,projectId:data.selectedProjectId});
  }
  function engineeringPendingChanged(pending, source = "acquisition") {
    const data = engineering;
    data.pendingSources[source] = pending;
    data.pendingSources.graphRestore=graphRestorePending(data);
    data.pendingSources.equipmentOperation=findPendingEquipmentOperations({actorUserId:host.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.equipmentRevisionId}).length>0;
    const anyPending = Object.values(data.pendingSources).some(Boolean);
    // A restored equipment operation can mount while the simple setup view is
    // visible. Show its existing verification controls before pending edits lock
    // the setup's detailed-entry button. This navigation issues no mutation.
    const revealOriginal = pending && ["equipment", "publication"].includes(source) && !(source==='publication'&&data.flow.inline) && data.view === "setup";
    if (revealOriginal) data.view = source;
    if (data.pendingEdits === anyPending && !revealOriginal) return;
    data.pendingEdits = anyPending;
    if (!anyPending) retirePublishedDraft();
    if (!anyPending) startRestoredPublication();
    renderEngineering();
    if(!anyPending)void Promise.resolve().then(enterPublishedRuntime);
  }
  function startRestoredPublication() {
    const data=engineering, restore=data.confirmedRestore;
    if(!restore||data.pendingEdits)return;
    data.confirmedRestore=null;
    if(host.path==='/engineering'&&data.view==='backup'&&host.epoch===restore.epoch
      &&data.selectedProjectId===restore.projectId&&data.channelRevisionId===restore.revisionId)
      void publishSimpleConfiguration(restore.revisionId,{restore});
  }
  function retirePublishedDraft() {
    const data = engineering;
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
    const actor=host.session?.user?.userId,projectId=data.selectedProjectId,revisionId=data.channelRevisionId;
    if(host.path!=='/engineering'||host.context?.business!=='auxiliary'||!actor||!revisionId
        ||data.browsingPublished||revisionId!==data.equipmentRevisionId
        ||!host.modules.has('configuration')||!host.modules.has('equipment')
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
    const data = engineering;
    const screenOperations=host.context?.localForward?[]:findScreenBatches({actorUserId:host.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.screenRevisionId});
    const equipmentOperations=host.context?.localForward?[]:findPendingEquipmentOperations({actorUserId:host.session?.user?.userId,projectId:data.selectedProjectId,revisionId:data.equipmentRevisionId});
    data.pendingSources.graphRestore=graphRestorePending(data);
    data.pendingSources.screenBatch=screenOperations.length>0;
    data.pendingSources.equipmentOperation=equipmentOperations.length>0;
    data.pendingEdits=Object.values(data.pendingSources).some(Boolean);
    if(screenOperations.length){data.screenRevisionId=screenOperations[0].revisionId;data.view=host.context?.business==='central'?'screens':'setup';data.browsingPublished=false;}
    else if(equipmentOperations.length){
      const revision=equipmentOperations[0].revisionId;
      if(data.view==='screens')data.screenRevisionId=revision;
      else {data.equipmentRevisionId=revision;data.view='equipment';}
      data.browsingPublished=false;
    }
    else if (data.pendingSources.graphRestore) data.view='screens';
    resumeAuxiliaryBuild(data);
    if (singlePageEngineering() && sharedEngineeringView(data.view)) data.view = singlePageView(data.view,host.context?.business);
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
    const moreProjects = dom.querySelector("#load-more-projects");
    moreProjects.hidden = data.loadingProjects || (data.loaded && !data.projectLoadError);
    moreProjects.disabled = data.loadingProjects || data.pendingEdits;
    moreProjects.textContent = "重新读取工程状态";
    const projectError = dom.querySelector('#engineering-project-read-error');
    projectError.hidden = !data.projectLoadError;
    projectError.textContent = data.projectLoadError ? data.message : '';

    dom.querySelector("#publication-task-button").disabled =
      !data.selectedProjectId || data.loadingPublication || data.dispatchingPublication;
    const selectedProject = data.projects.find(item =>
      item.projectId === data.selectedProjectId);
    const {task: displayedTask, message: taskMessage} = publicationDetail(data);
    // One engineering draft can serve several editors, but only the page the user
    // explicitly opened for editing can use it. Navigating away never deletes it.
    if(data.maintenanceEdit&&(host.path!=='/engineering'||data.maintenanceEdit.view!==data.view
        ||data.maintenanceEdit.projectId!==data.selectedProjectId))data.maintenanceEdit=null;
    const scopedMaintenance=scopesMaintenanceEditing(selectedProject);
    const maintenanceEdit=data.maintenanceEdit;
    const setupReadOnly=scopedMaintenance&&maintenanceEdit?.view!=='setup';
    const setupRevisionId=setupReadOnly&&!host.context?.localForward?'':data.channelRevisionId;
    const forwardingRevisionId=scopedMaintenance&&maintenanceEdit?.view!=='forwarding'?'':data.forwardingRevisionId;
    const canEditProject = selectedProject && ["active", "pending_activation"].includes(selectedProject.status);
    const flowLocked = simpleFlowLocked(data);
    const canCreate = canEditProject && !data.pendingEdits && !flowLocked && !data.discoveringDrafts;
    select.disabled ||= flowLocked || data.creatingDraft || data.discoveringDrafts;
    dom.querySelector("#draft-create-id").disabled = data.pendingEdits || data.creatingDraft;
    dom.querySelector("#draft-create-note").disabled = data.pendingEdits || data.creatingDraft;
    const versions = publicationVersions({draftRevisionId:data.sealedRevisionId ? '' : data.channelRevisionId,
      activeRevisionId:selectedProject?.activeRevisionId, hasDrafts:data.draftCandidates.some(draft=>draft.revisionId!==selectedProject?.activeRevisionId&&draft.revisionId!==data.sealedRevisionId),
      task:data.flow.task || (displayedTask?.revisionId===selectedProject?.activeRevisionId ? displayedTask : null), batch:data.flow.partitionProgress?.batch});
    dom.querySelector("#engineering-active-revision").textContent = versions.published;
    dom.querySelector("#engineering-draft-revision").textContent = versions.draft;
    dom.querySelector("#engineering-node-status").textContent = versions.applied;
    dom.querySelector("#engineering-project-stage").textContent = data.channelRevisionId ? "工程草稿" : "未选草稿";
    if (ui?.icons) {
      for (const [id, name] of [["setup", "devices"], ["acquisition", "devices"], ["forwarding", "forward"], ["publication", "check"], ["settings", "gear"], ["back", "back"], ["draft-close", "close"]]) {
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
    const epoch = host.epoch;
    const current = () => host.epoch === epoch && engineering.selectedProjectId === projectId;
    const currentMaintenance=view=>current()&&data===engineering&&host.path==='/engineering'&&data.view===view
      &&(!scopedMaintenance||!!maintenanceEdit&&data.maintenanceEdit===maintenanceEdit);
    const cancelMaintenance=view=>{
      if(!scopedMaintenance||!currentMaintenance(view)||data.creatingDraft||data.discoveringDrafts||
          simpleFlowLocked(data)||legacyPublicationBusy(data)||
          Object.entries(data.pendingSources).some(([owner,pending])=>owner!==view&&pending))return false;
      data.maintenanceEdit=null;
      data.forwardingIntent=null;
      renderEngineering();
      return true;
    };
    const buildActor=host.session?.user?.userId;
    const canUseBuildPath=()=>current()&&data===engineering&&host.session?.user?.userId===buildActor
      &&host.path==='/engineering'&&host.context?.business==='auxiliary'
      &&host.modules.has('configuration')&&host.modules.has('equipment')
      &&data.projects.some(project=>project.projectId===projectId&&!project.activeRevisionId&&['active','pending_activation'].includes(project.status))
      &&!data.browsingPublished;
    const sameBuildDraft=revisionId=>!!revisionId&&revisionId===data.channelRevisionId&&revisionId===data.equipmentRevisionId;
    const buildGenerated=revisionId=>data.setupGeneration?.projectId===projectId
      &&data.setupGeneration?.revisionId===revisionId&&data.setupGeneration.generated;
    const changed = (source, revisionId, options = {}) => {
      if (current() && engineering[`${source}RevisionId`] === revisionId) {
        draftChanged(source, revisionId, options);
        if (options.resultUnknown) showEngineeringError('画面保存结果待核验，请重新读取草稿。');
        renderEngineering();
      }
    };
    const {flow} = data;
    const showPublicationProgress = flow.inline && (flow.phase !== 'completed' || flow.message || flow.partitionProgress);
    ui?.updateProjectSetup?.({
      business:host.context?.business, localForward:!!host.context?.localForward,
      mcpDraft:host.context?.mcpDraft, clearMcpDraft:host.context?.clearMcpDraft, patrolUdpSimulation:host.context?.patrolUdpSimulation, actorUserId:host.session?.user?.userId,
      buildPath:canUseBuildPath(),
      buildDraftError:data.buildDraftError,
      onReadBuildDraft:()=>{
        if(canUseBuildPath()&&data.view==='setup'&&!data.channelRevisionId&&!data.loadingProjects&&!data.projectLoadError)
          void discoverEngineeringDrafts(false,{resumeBuild:true});
      },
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
      canOpenEquipment:host.modules.has('equipment'), canOpenForwarding:host.modules.has('forwarding'), canOpenScreens:host.modules.has('screens'),
      singlePage:singlePageEngineering(), refreshVersion:data.setupExternalVersion||0,
      publicationPhase:data.flow.phase, publicationDenied:!!data.flow.publishDenied,
      publicationProgress:showPublicationProgress ? (flow.partitionProgress || (!['idle','restoring'].includes(flow.phase) ? {phase:flow.phase==='completed'?'confirming':flow.phase,message:flow.message} : flow.inputProgress)) : null,
      onPublicationProgress:value=>{if(!current())return;data.flow.inputProgress=value;if(value){data.flow.inline=true;data.view='setup';}renderEngineering();},
      onPublicationDetails:data.flow.phase==='completed' ? ()=>{if(!current())return;data.showCompletedPublication=!data.showCompletedPublication;renderEngineering();} : undefined,
      publicationDetailsVisible:!!data.showCompletedPublication,
      project:selectedProject,projects:data.projects,creatingDraft:data.creatingDraft,revisionId:setupRevisionId,localReadOnly:!!host.context?.localForward&&setupReadOnly,csrfToken:host.csrfToken,epoch,
      pointContext:{projectId,localForward:!!host.context?.localForward,csrfToken:host.csrfToken,epoch,activeRevisionId:selectedProject?.activeRevisionId||'',refreshVersion:data.pointRefreshVersion,editable:!setupReadOnly&&!!setupRevisionId&&!!canEditProject&&!data.browsingPublished&&!data.creatingDraft&&!data.sealedRevisionId&&!flowLocked&&!data.discoveringDrafts,onSessionExpired:commonExpired,onChanged:revisionId=>changed('point',revisionId)},
      backupOnly:data.view==='backup',
      visible:['setup','backup'].includes(data.view)&&host.path==='/engineering',loading:data.loadingProjects||data.discoveringDrafts,
      locked:flowLocked||data.creatingDraft||Object.entries(data.pendingSources).some(([key,value])=>key!=='setup'&&value),setupNavigationLocked:firstSetupLocked(),directoryMessage:data.message,directoryReadFailed:!!data.projectLoadError,
      runtimeReference:data.runtimeReference,onReturnRuntime:()=>runtime.openProject(projectId),
      publicationRecovery:publicationRecoveryStatus(data.flow),
      publicationVersions:host.context?.localForward ? null : versions,
      onSessionExpired:commonExpired,onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'setup');},
      onRecoverBackup:()=>{if(current()&&host.path==='/engineering'&&data.view==='setup'&&!data.pendingEdits)selectEngineeringView('backup');},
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
          data.draftsLoaded=false;
        }
        if(result.generated||result.restoredFromBackup)data.setupGeneration={projectId,revisionId:result.revisionId,generated:!!result.generated};
        data.setupReviewNotes={revisionId:result.revisionId,rowVersion:result.revisionRowVersion,notes:result.reviewNotes||[],associations:result.associationNotes||[]};
        for(const editor of ['channel','point','binding','screen','alarm','equipment','forwarding','control']){data[`${editor}RevisionId`]=result.revisionId;data[`${editor}RefreshVersion`]++;}
        selectedProject.name=result.projectName;
        data.savedChangeKinds=host.context?.business==='forward'
          ? ['channel','point',...(result.forwardingSaved?['forwarding']:[])]
          : ['channel','point','equipment','screen'];
        dom.querySelector('#publication-create-revision').value=result.revisionId;dom.querySelector('#draft-create-id').value=result.revisionId;
        data.flow.phase='idle';if(!data.flow.publishDenied)data.flow.message='';data.flow.review=null;clearPublicationSource();renderEngineering();
      },
      onApplyRestored:(receipt,baseRevisionId)=>{
        if(!current()||data!==engineering)return;
        if(data.flow.task?.status==='completed'){
          data.flow.task=null;
          data.flow.dispatchAttempted=false;
          data.flow.enterRuntimeOnComplete=false;
        }
        data.confirmedRestore={epoch,projectId,revisionId:receipt.revisionId,rowVersion:receipt.revisionRowVersion,baseRevisionId};
        startRestoredPublication();
      },
      onAdvanced:view=>{if(!current()||!canSelectEngineeringView(view))return;data.view=view;renderEngineering();if(singlePageEngineering())openInlineSection(view);},
      onCancelPublication:()=>{if(current())void cancelPendingPublication();},
      onPublicationRecovery:()=>{if(current())resumePublicationProgress();},
      onPublish:target=>{if(!scopedMaintenance?current():currentMaintenance('setup')){if(target)data.flow.runtimeTarget=target;void publishSimpleConfiguration(undefined,{section:'acquisition'});}},
      onGenerateAndRun:(revisionId,target)=>{
        if(scopedMaintenance?!currentMaintenance('setup'):!current())return;data.flow.inline=true;data.flow.runtimeTarget=target||data.flow.runtimeTarget;data.flow.inputProgress=null;
        // Only this explicit Publish action may continue from preparation to dispatch.
        window.setTimeout(()=>{if(!scopedMaintenance?current():currentMaintenance('setup'))void publishSimpleConfiguration(revisionId,{section:'acquisition'});},0);
      },
      onLocalSaveApplied:()=>{if(current()&&host.context?.localForward)runtime.openProject(projectId,{realtime:true});},
      onCancelMaintenance:scopedMaintenance&&maintenanceEdit?.view==='setup'?()=>cancelMaintenance('setup'):undefined,
      onStartEditing:canEditProject?()=>{if(current()&&data.view==='setup')void startSimpleEditing('setup');}:undefined,
      onRuntime:runtime.canOpenProject()?()=>{if(current())runtime.openProject(projectId);}:undefined,
      onProjectChange:id=>{if(!current()||data.pendingEdits)return;const select=dom.querySelector('#project-select');select.value=id;select.dispatchEvent(new Event('change'));}
    });
    ui?.updatePublishedConfiguration?.({
      business:host.context?.business,
      project:selectedProject, epoch, draftRevisionId:data.channelRevisionId, hasDrafts:!!data.draftCandidates.length, versions,
      onReturn:()=>runtime.returnToDevice(data.openReference),openReference:data.openReference,section:data.view, visible:data.browsingPublished&&usesPublishedConfiguration(data.view)&&host.path==='/engineering',
      onSessionExpired:commonExpired, onRefreshProject:()=>{if(current())void loadProjects(false);},
      onSection:view=>{if(current()&&canSelectEngineeringView(view)){data.view=view;renderEngineering();}},
      onRuntime:runtime.canOpenProject()?()=>{if(current())runtime.openProject(projectId);}:undefined
    });
    function commonExpired(){if(current())expireSession();}
    const commonContext = {projectId, actorUserId:host.session?.user?.userId,
      csrfToken: host.csrfToken, epoch: host.epoch, editable: !!canEditProject && !data.browsingPublished && !data.creatingDraft && !data.sealedRevisionId && !flowLocked && !data.discoveringDrafts,
      activeRevisionId: selectedProject?.activeRevisionId,
      onSessionExpired: () => {if (current()) expireSession();}};
    const partitioned=data.partitionPublication||hasBundlePublication(commonContext);
    if(partitioned&&!data.partitionPublication){try{const saved=readBundlePublication(commonContext);if(saved?.autoRuntime){data.flow.inline=true;data.flow.runtimeTarget=saved.runtimeTarget||null;}}catch{}}

    const batchRoot=dom.querySelector('#publication-batch-root'),advancedPublication=dom.querySelector('#publication-advanced');
    if(partitioned){if(data.flow.inline)dom.querySelector('#engineering-setup-root').after(batchRoot);else advancedPublication.before(batchRoot);dom.querySelector('#publication-flow-panel').hidden=true;}
    else if(batchRoot.parentNode!==advancedPublication)advancedPublication.prepend(batchRoot);
    ui?.updatePublicationBatch?.({...commonContext,business:host.context?.business,revisionId:data.channelRevisionId,
      partitioned,publishRequest:data.partitionPublishRequest||0,restore:data.partitionRestore,impact:data.partitionImpact,
      visible:partitioned&&host.path==='/engineering'||data.view==='publication'&&host.path==='/engineering',
      hidden:partitioned&&(data.flow.inline||data.view!=='publication'),
      runtimeTarget:data.flow.runtimeTarget,
      onProgress:(progress,continueOriginal)=>{if(current()&&data.flow.inline){data.partitionContinue=continueOriginal;data.flow.partitionProgress=progress;renderEngineering();}},
      onAttention:()=>{if(current()){if(!data.flow.inline)data.view='publication';renderEngineering();}},
      onReturn:()=>{data.partitionPublication=false;data.partitionPublishRequest=0;data.partitionImpact=null;data.flow.partitionProgress=null;data.view='setup';renderEngineering();},
      onRuntime:()=>runtime.openProject(projectId,{overview:true}),
      locked:Object.entries(data.pendingSources).some(([source,pending])=>source!=='publication'&&pending)||data.creatingDraft||data.discoveringDrafts,
      onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'publication');},
      onCommitted:(value,{autoEnter=false,runtimeTarget=null}={})=>{if(current()&&value.status==='ready'&&value.runtimeReady){
        data.sealedRevisionId=value.revisionId;retirePublishedDraft();data.partitionPublishRequest=0;
        if(autoEnter){data.flow.enterRuntimeOnComplete=true;void completePublicationRuntime(value,runtimeTarget||data.flow.runtimeTarget);}
      }}});
    const centralAcquisition = host.context?.business === 'central' && data.view === 'acquisition';
    const acquisitionEntryLoading = data.loadingProjects || data.discoveringDrafts || data.creatingDraft;
    const canEditHistory = centralAcquisition && canCreate && !acquisitionEntryLoading && host.modules.has('configuration');
    ui?.updateAcquisition({
      visible:data.view==='acquisition'&&(!data.browsingPublished||centralAcquisition)&&host.path==='/engineering',
      singlePage:singlePageEngineering(),
      historyVisible:['central','auxiliary'].includes(host.context?.business)&&data.view==='acquisition'&&!data.browsingPublished&&host.path==='/engineering',
      entryLoading:acquisitionEntryLoading,
      chooseDraft:!data.browsingPublished&&!data.pointRevisionId&&!!(data.draftCandidates.length||data.draftNext),
      onStartEditing:canEditHistory?()=>{
        if(current()&&data.view==='acquisition'&&canSelectEngineeringView('acquisition'))void startSimpleEditing('acquisition');
      }:undefined,
      inlineLocked:singlePageEngineering()&&Object.entries(data.pendingSources).some(([owner,pending])=>owner!=="acquisition"&&pending),
      onPublish:()=>{if(!data.pendingEdits&&!simpleFlowLocked()){void publishSimpleConfiguration(undefined,{section:'acquisition'});}},
      channel: {...commonContext, revisionId: data.channelRevisionId,
        refreshVersion: data.channelRefreshVersion, onChanged: revisionId => changed('channel', revisionId)},
      point: {...commonContext, business:host.context?.business, revisionId: data.pointRevisionId,
        refreshVersion: data.pointRefreshVersion, onChanged: revisionId => changed('point', revisionId)},
      binding: {...commonContext, revisionId: data.bindingRevisionId,
        refreshVersion: data.bindingRefreshVersion, onChanged: revisionId => changed('binding', revisionId)},
      onPendingChange: engineeringPendingChanged,
      editingNotice: data.sealedRevisionId ? '当前修订已发布，未提交的编辑已保留。请取消当前编辑，再从已发布版本创建新草稿。' : ''});
    ui?.updateAlarms?.({...commonContext, business:host.context?.business, revisionId: data.alarmRevisionId,
      refreshVersion: data.alarmRefreshVersion, visible:host.path === '/engineering' && !host.hasWorkspace('/ops') && data.view === 'alarms',
      onPendingChange: pending => engineeringPendingChanged(pending, "alarms"), onChanged: revisionId => changed("alarm", revisionId)});
    const browseForwarding=(host.context?.localForward||host.context?.business==='auxiliary')&&!forwardingRevisionId;
    const canStartForwarding=browseForwarding&&!!canEditProject&&!flowLocked&&!data.pendingEdits&&
      !data.creatingDraft&&!data.discoveringDrafts&&!data.sealedRevisionId;
    ui?.updateForwarding?.({...commonContext, browseForwarding,reviewLocalApply:!!host.context?.localForward,
      onCancelMaintenance:scopedMaintenance&&maintenanceEdit?.view==='forwarding'?()=>cancelMaintenance('forwarding'):undefined,
      onForwardingEdit:canStartForwarding?intent=>{
        if(!current()||data.view!=='forwarding'||data.creatingDraft)return;
        data.forwardingIntent={...intent,projectId};
        void startSimpleEditing('forwarding').finally(()=>{
          if(!data.forwardingRevisionId)data.forwardingIntent=null;
        });
      }:undefined,
      takeForwardingIntent:()=>{
        if(!current()||data.view!=='forwarding'||!data.forwardingRevisionId)return;
        const intent=data.forwardingIntent;data.forwardingIntent=null;
        return intent?.projectId===projectId?intent:null;
      }, business:host.context?.business, localForward:!!host.context?.localForward, publicationDenied:!!data.flow.publishDenied, runtimeReference:data.runtimeReference,onReturnRuntime:()=>runtime.openProject(projectId), editable:(browseForwarding?canStartForwarding:commonContext.editable)&&(!singlePageEngineering()||!Object.entries(data.pendingSources).some(([owner,pending])=>owner!=="forwarding"&&pending)), actorUserId: host.session?.user?.userId, revisionId: forwardingRevisionId,
      registerLeaveHandler: handler => {if(current())forwardingLeaveHandler=handler;},
      onError:message=>{if(current()&&data.view==='forwarding')showEngineeringError(message);},
      refreshVersion: data.forwardingRefreshVersion, visible: data.view === "forwarding" && host.path==='/engineering',
      onPublish: revisionId=>{if(current())window.setTimeout(()=>{if(!scopedMaintenance?current():currentMaintenance('forwarding'))void publishSimpleConfiguration(revisionId,{section:'forwarding'});},0);},
      onPendingChange: pending => engineeringPendingChanged(pending, "forwarding"), onChanged: revisionId => changed("forwarding", revisionId)});
    ui?.updateControl?.({...commonContext, business:host.context?.business, actorUserId: host.session?.user?.userId, revisionId:data.controlRevisionId,controlSection:data.controlSection||'actions',
      controlSectionLocked:data.pendingEdits||simpleFlowLocked(),onControlSectionChanged:section=>{
        if(!current()||host.context?.business!=='auxiliary'||data.pendingEdits||simpleFlowLocked()||!['actions','lighting'].includes(section))return;
        data.controlSection=section;renderEngineering();
      },
      refreshVersion:data.controlRefreshVersion, visible:data.view==="control", onPendingChange:pending=>engineeringPendingChanged(pending,"control"),onChanged:revisionId=>changed("control",revisionId)});
    const auxiliaryEquipmentReadOnly=host.context?.business==='auxiliary'&&!!selectedProject?.activeRevisionId&&(data.browsingPublished||!data.equipmentRevisionId);
    const equipmentPublishActor=host.session?.user?.userId;
    const canEditPlacement=()=>current()&&data===engineering&&host.path==='/engineering'&&data.view==='equipment'
      &&host.context?.business==='auxiliary'&&host.modules.has('configuration')&&host.modules.has('equipment')
      &&!!canEditProject&&!data.loadingProjects&&!data.pendingEdits&&!data.sealedRevisionId&&canSelectEngineeringView('equipment')
      &&!data.creatingDraft&&!data.discoveringDrafts&&!simpleFlowLocked(data)&&!legacyPublicationBusy(data);
    const canEnableEquipment=()=>current()&&data===engineering&&host.session?.user?.userId===equipmentPublishActor&&host.context?.business==='auxiliary'&&host.path==='/engineering'&&data.view==='equipment'
      &&host.modules.has('configuration')&&host.modules.has('equipment')&&['active','pending_activation'].includes(data.projects.find(p=>p.projectId===projectId)?.status)&&!data.browsingPublished
      &&!!data.equipmentRevisionId&&data.equipmentRevisionId===data.channelRevisionId&&!data.sealedRevisionId
      &&!data.creatingDraft&&!data.discoveringDrafts&&!data.loadingProjects&&!simpleFlowLocked()&&!legacyPublicationBusy(data)&&!data.flow.publishDenied
      &&!Object.entries(data.pendingSources).some(([owner,pending])=>owner!=='equipment'&&pending);
    ui?.updateEquipment?.({...commonContext, business:host.context?.business, actorUserId: host.session?.user?.userId, revisionId: auxiliaryEquipmentReadOnly?selectedProject.activeRevisionId:data.equipmentRevisionId,
      associationNotes:data.setupReviewNotes?.revisionId===data.equipmentRevisionId?data.setupReviewNotes:null,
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
      canPublish:canEnableEquipment(),onPublish:host.context?.business==='auxiliary'?revisionId=>{
        if(!canEnableEquipment()||data.pendingEdits||revisionId!==data.equipmentRevisionId)return;
        // Leave React's save-completion effect before switching mounted editors.
        window.setTimeout(()=>{if(canEnableEquipment()&&!data.pendingEdits&&revisionId===data.equipmentRevisionId)void publishSimpleConfiguration(revisionId,{openMonitor:true});},0);
      }:undefined,
      readOnly:auxiliaryEquipmentReadOnly,canStartEditing:auxiliaryEquipmentReadOnly?canEditPlacement():!!canEditProject&&!data.pendingEdits&&!flowLocked,
      placementStart:!auxiliaryEquipmentReadOnly&&data.placementStart?.projectId===projectId?data.placementStart:null,
      preparingPlacement:auxiliaryEquipmentReadOnly&&(data.creatingDraft||data.discoveringDrafts),
      placementDrafts:auxiliaryEquipmentReadOnly&&data.choosingPlacement&&data.view==='equipment'?{
        choices:data.draftCandidates,more:data.draftNext,
        loadMore:()=>{if(canEditPlacement())void discoverEngineeringDrafts(true);},
        choose:draft=>{
          if(!current()||draft&&(!canEditPlacement()||!data.draftCandidates.includes(draft)))return;
          data.choosingPlacement=false;
          if(draft)void selectEngineeringDraft(draft,'equipment');else renderEngineering();
        }
      }:null,
      onStartEditing:async placement=>{
        if(!canEditPlacement())return;
        if(data.openReference?.editPlacement)data.openReference={...data.openReference,editPlacement:false};
        data.placementStart=placement?{...placement,projectId}:null;
        data.targetView='equipment';
        if(placement&&!data.channelRevisionId){
          const start=data.placementStart;
          if(!await discoverEngineeringDrafts()||!canEditPlacement()||data.placementStart!==start)return;
          if(data.draftNext||data.draftCandidates.length>1){data.choosingPlacement=true;renderEngineering();return;}
          if(data.draftCandidates.length){void selectEngineeringDraft(data.draftCandidates[0],'equipment');return;}
        }
        void startSimpleEditing();
      },initialTab:data.openReference?.target==='placement'?'location':buildDraftScope(data)?data.buildEquipmentTab:'config',onReturn:()=>runtime.returnToDevice(data.openReference),
      openReference:data.openReference,refreshVersion: data.equipmentRefreshVersion, visible: (!data.browsingPublished||host.context?.business==='auxiliary')&&data.view === "equipment"&&host.path==='/engineering',
      onPendingChange: pending => engineeringPendingChanged(pending, "equipment"), onChanged: revisionId => changed("equipment", revisionId),
      onPolicyChanged: (revisionId, kind) => changed(kind === "alarm" ? "alarm" : "point", revisionId),
      onPolicyRefreshed: revisionId => changed("equipment", revisionId, {reconciled: true})});
    ui?.updateIdentity?.({business:host.context?.business,projectId, csrfToken: host.csrfToken, epoch: host.epoch, actorId: host.session?.user?.userId, activeRevisionId: selectedProject?.activeRevisionId,
      visible: host.path === "/engineering" && data.view === "users", onSessionExpired: () => {if (current()) expireSession();},
      onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
    ui?.updateEquipmentPlacement?.({...commonContext,business:host.context?.business,project:selectedProject,revisionId:host.context?.business==='central'?'':data.screenRevisionId,readOnly:data.browsingPublished,canStartEditing:!!canEditProject,
      pending:!!data.pendingSources.placement,openReference:data.openReference,visible:host.context?.business!=='central'&&data.view==='placement'&&host.path==='/engineering',locked:flowLocked||data.creatingDraft||data.discoveringDrafts||Object.entries(data.pendingSources).some(([key,value])=>key!=='placement'&&value),
      onStartEditing:()=>{data.targetView='placement';void startSimpleEditing();},onReturn:()=>{if(!data.pendingEdits&&!simpleFlowLocked())runtime.returnToDevice(data.openReference);},
      onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'placement');},onSaved:()=>{if(current()){draftChanged('screen',data.screenRevisionId);renderEngineering();}}});
    const graphContextCurrent=()=>current() && data===engineering && !disposed && host.context?.business==='central' &&
      host.path==='/engineering' && data.view==='screens' && host.modules.has('configuration') && host.modules.has('screens') &&
      canEditProject && !simpleFlowLocked(data) && !data.pendingEdits && !legacyPublicationBusy(data) &&
      !data.creatingDraft && !data.discoveringDrafts && !data.loadingProjects && !graphRestorePending(data);
    ui?.updateScreens?.({...commonContext, business:host.context?.business, actorUserId:host.session?.user?.userId, revisionId: host.context?.business === 'central' && data.browsingPublished ? '' : data.screenRevisionId,
      refreshVersion: data.screenRefreshVersion, visible: data.view === "screens" && host.path === '/engineering',
      collectorRequest: data.screenCollectorRequest,
      graphLocked:flowLocked || legacyPublicationBusy(data) || !!data.checkingPublicationImpact,
      graphPublishBlocked:data.flow.publishDenied || data.flow.phase==='pending' || !!data.runtimeModelFile,
      onGraphDraft:host.modules.has('configuration') && canEditProject ? version=>{
        if (!graphContextCurrent() || version.status!=='draft') return;
        void selectEngineeringDraft(version,'screens',true);
      }:undefined,
      onGraphPublish:host.modules.has('configuration') && canEditProject ? proof=>{
        if (!graphContextCurrent() || data.flow.phase==='pending' || data.runtimeModelFile ||
            proof.projectId!==projectId || proof.revisionId!==data.screenRevisionId || proof.revisionId!==data.channelRevisionId) return;
        void publishSimpleConfiguration(proof.revisionId,{section:'screens',graph:proof});
      }:undefined,
      hasSavedDraft: !!data.channelRevisionId || data.draftCandidates.length > 0 || !!data.draftNext,
      chooseDraft: !data.browsingPublished && !data.channelRevisionId && (!!data.draftCandidates.length || !!data.draftNext),
      entryLoading: data.loadingProjects || data.discoveringDrafts || data.creatingDraft,
      canStartEditing: !!canEditProject && host.modules.has('configuration') && host.modules.has('screens') && !data.pendingEdits && !flowLocked && !data.loadingProjects && !data.discoveringDrafts && !data.creatingDraft,
      onStartEditing: () => {
        if (!current() || host.context?.business !== 'central' || !canEditProject || !host.modules.has('configuration') || !host.modules.has('screens') || data.pendingEdits || simpleFlowLocked(data) || data.loadingProjects || data.discoveringDrafts || data.creatingDraft) return;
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
    dom.querySelector("#publication-task-message").textContent = taskMessage;
    const detail = dom.querySelector("#publication-task-detail");
    detail.hidden = !displayedTask;
    const dispatchButton = dom.querySelector("#publication-dispatch-button");
    dispatchButton.hidden = !isManualPublicationAction(displayedTask);
    dispatchButton.disabled = data.dispatchingPublication || !canDispatchPublication(data, displayedTask);
    dispatchButton.textContent = data.dispatchingPublication ? "正在受理…"
      : displayedTask?.status === "actual_unknown" ? "核查节点实际配置" : "确认派发此任务";
    if (displayedTask) {
      dom.querySelector("#publication-task-status").textContent =
        publicationStatusNames[displayedTask.status] || displayedTask.status;
      dom.querySelector("#publication-task-revision").textContent =
        displayedTask.revisionId;
      dom.querySelector("#publication-task-node").textContent =
        displayedTask.nodeId;
      dom.querySelector("#publication-task-updated").textContent =
        displayedTask.updatedAt;
    }
    renderSimpleEngineering();
    if (host.path === '/ops' && data.runtimeAlarmProjectId) onAlarmConfigurationChanged?.();
    // Directory reads and legacy task checks can finish after the publication
    // intent is ready. Recheck it when those gates render their settled state.
    if (data.runtimeAfterPublication) void Promise.resolve().then(enterPublishedRuntime);
  }

  async function loadProjects(append = false, discoverDrafts = true) {
    const data = engineering;
    if (data.loadingProjects) return;
    const epoch = host.epoch;
    let finishLoad;
    const loadDone = new Promise(resolve => {finishLoad = resolve;});
    data.projectLoadDone = loadDone;
    data.loadingProjects = true;data.projectLoadError=null;
    data.message = "正在读取授权工程…";
    renderEngineering();
    try {
      if (host.context?.localForward) {
        // These identifiers only key the existing editor's component state; no
        // project, revision, or draft is created or sent to the local service.
        await createLocalForwardClient({csrfToken:host.csrfToken,fetchImpl:fetch,
          isCurrent:()=>epoch===host.epoch&&!disposed}).directory();
        if (epoch !== host.epoch) return;
        data.projects=[{projectId:'local-project',name:'采集转发',status:'active',activeRevisionId:''}];
        data.selectedProjectId='local-project';data.channelRevisionId='local-config';data.forwardingRevisionId='local-config';
        data.browsingPublished=false;if(data.view!=='backup')data.view='setup';data.loaded=true;data.message='';
        return true;
      }
      const params = new URLSearchParams({ limit: "20" });
      if (append && data.projectCursor)
        params.set("afterProjectId", data.projectCursor);
      const response = await fetch(`${API.projects}?${params}`, {
        credentials: "same-origin", cache: "no-store", signal:AbortSignal.timeout(15000)
      });
      const payload = await responseJson(response);
      if (epoch !== host.epoch) return;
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
      if (data.openReference?.projectId && data.message && !data.flow.completingRuntime) showEngineeringError(data.message);
      const selected = projects.find(project => project.projectId === data.selectedProjectId);
      if (data.browsingPublished && selected && !selected.activeRevisionId) {
        data.browsingPublished = false;
        if (data.view !== 'backup' && (host.context?.business !== 'central' || !['screens','acquisition'].includes(data.view))) data.view = 'setup';
      }
      return true;
    } catch (error) {
      if (epoch === host.epoch) {
        const networkError=error instanceof TypeError||['AbortError','TimeoutError'].includes(error.name);
        data.projectLoadError={status:networkError?0:502,invalidEvidence:!networkError,message:error.message};
        data.message = '无法连接工程目录，请重试。';
      }
    } finally {
      if (epoch === host.epoch) {
        data.loadingProjects = false;
        renderEngineering();
        if (!host.context?.localForward && data.view !== 'backup' && discoverDrafts && !append && data.loaded && !data.pendingEdits && !simpleFlowLocked(data))
          void restoreSimplePublication();
      }
      if (data.projectLoadDone === loadDone) data.projectLoadDone = null;
      finishLoad();
    }
  }


  async function loadPublicationTask() {
    const data = engineering;
    const flow = data.flow;
    const original = flow.dispatchAttempted && simpleFlowLocked(data) ? flow.task : null;
    const publicationId = original?.publicationId || dom.querySelector("#publication-task-id").value.trim();
    const projectId = data.selectedProjectId;
    if (!projectId || data.loadingPublication || data.dispatchingPublication) return;
    if (original && (original.projectId !== projectId || flow.querying)) return;
    if (original) dom.querySelector("#publication-task-id").value = publicationId;
    if (!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(publicationId)) {
      data.publicationInspection = {task:null, message:"请输入有效的任务 ID"};
      renderEngineering();
      return;
    }
    const epoch = host.epoch;
    const serial = ++data.publicationLookupSerial;
    data.loadingPublication = true;
    data.publicationInspection = {task:null, message:"正在读取发布任务…"};
    renderEngineering();
    try {
      const payload = await lookupPublication(publicationId);
      if (!payload || epoch !== host.epoch || serial !== data.publicationLookupSerial || projectId !== data.selectedProjectId) return;
      const message = payload.status === "actual_unknown"
        ? "节点实际版本待核对，可执行只读核查；核查不会重新激活配置。"
        : payload.status === "completed"
          ? "发布已完成。"
          : "已读取任务的持久状态";
      data.publicationInspection = flow.task?.publicationId === payload.publicationId
        ? null : {task:payload, message};
      if (payload.status === "completed") {
        if (payload.revisionId === data.channelRevisionId) {
          data.sealedRevisionId = payload.revisionId;
          retirePublishedDraft();
        }
        clearPublicationSource();
        await loadProjects(false);
      }
    } catch (error) {
      if (epoch === host.epoch && serial === data.publicationLookupSerial) {
        if (error.status === 401) {expireSession(); return;}
        const message = error.status === 403 ? '没有查询此工程发布任务的权限'
          : error.status === 404 ? '此工程中没有该发布任务' : error.message || '无法连接发布任务服务，请重试';
        data.publicationInspection = {task:null, message};
      }
    } finally {
      if (epoch === host.epoch && serial === data.publicationLookupSerial) {
        data.loadingPublication = false;
        renderEngineering();
      }
    }
  }

  function clearRuntimeModelFile() {
    engineering.runtimeModelFile = null;
    dom.querySelector("#draft-runtime-model").value = "";
  }

  function clearPublicationSource() {
    const data = engineering;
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
    const data = engineering;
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
    const epoch = host.epoch;
    const serial = ++data.draftCreateSerial;
    data.creatingDraft = true;
    data.draftCreateMessage = "正在创建工程草稿…";
    renderEngineering();
    try {
      const response = await fetch(API.draftRevisions, {
        method: "POST", credentials: "same-origin", cache: "no-store",
        headers: {"Content-Type": "application/json", "X-CSRF-Token": host.csrfToken},
        body: JSON.stringify({schemaVersion: "1", projectId, revisionId,
          expectedActiveRevisionId, expectedProjectRowVersion: selected.rowVersion,
          changeNote})
      });
      const payload = await responseJson(response);
      if (epoch !== host.epoch || serial !== data.draftCreateSerial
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
      if (epoch === host.epoch && serial === data.draftCreateSerial
          && projectId === data.selectedProjectId)
        data.draftCreateMessage = "创建结果未知，请按修订 ID 核验后再重试。";
    } finally {
      if (epoch === host.epoch && serial === data.draftCreateSerial
          && projectId === data.selectedProjectId) {
        data.creatingDraft = false;
        renderEngineering();
      }
    }
  }

  async function findDraftRevision() {
    const data = engineering;
    const projectId = data.selectedProjectId;
    const revisionId = dom.querySelector("#draft-create-id").value.trim();
    if (!projectId || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
    if (!pointIdPattern.test(revisionId)) {
      data.draftCreateMessage = "请填写有效的草稿修订 ID。";
      renderEngineering();
      return;
    }
    const epoch = host.epoch;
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
      if (epoch !== host.epoch || serial !== data.draftCreateSerial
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
      if (epoch === host.epoch && serial === data.draftCreateSerial
          && projectId === data.selectedProjectId)
        data.draftCreateMessage = "草稿核验失败，请重试。";
    } finally {
      if (epoch === host.epoch && serial === data.draftCreateSerial
          && projectId === data.selectedProjectId) {
        data.creatingDraft = false;
        renderEngineering();
      }
    }
  }

  function draftChanged(source, revisionId, options = {}) {
    const data = engineering;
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
    const data = engineering;
    const projectId = data.selectedProjectId;
    const revisionId = dom.querySelector("#publication-create-revision").value.trim();
    const nodeId = dom.querySelector("#publication-create-node").value.trim();
    if (!projectId || data.loadingDraftArtifact || data.pendingEdits || simpleFlowLocked(data)) return;
    if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(nodeId)) {
      data.draftArtifactMessage = "请先填写有效的草稿修订 ID 和节点 ID。";
      renderEngineering();
      return;
    }
    const epoch = host.epoch;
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
      if (epoch !== host.epoch || serial !== data.draftArtifactSerial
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
      if (epoch === host.epoch && serial === data.draftArtifactSerial)
        data.draftArtifactMessage = "无法读取草稿版本，请重试。";
    } finally {
      if (epoch === host.epoch && serial === data.draftArtifactSerial) {
        data.loadingDraftArtifact = false;
        renderEngineering();
      }
    }
  }

  async function saveDraftArtifact() {
    const data = engineering;
    const source = data.draftArtifact;
    const projectId = data.selectedProjectId;
    const revisionId = dom.querySelector("#publication-create-revision").value.trim();
    const nodeId = dom.querySelector("#publication-create-node").value.trim();
    if (data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
    if (!source || data.savingDraftArtifact || source.projectId !== projectId
        || source.revisionId !== revisionId || source.nodeId !== nodeId) return;
    const epoch = host.epoch;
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
        if (epoch !== host.epoch || serial !== data.draftArtifactSerial
            || projectId !== data.selectedProjectId || file !== data.runtimeModelFile) return;
        let binary = "";
        for (let offset = 0; offset < bytes.length; offset += 16384)
          binary += String.fromCharCode(...bytes.subarray(offset, offset + 16384));
        body.runtimeModelBase64 = btoa(binary);
      }
      const response = await fetch(API.draftArtifacts, {
        method: "POST", credentials: "same-origin", cache: "no-store",
        headers: {"Content-Type": "application/json", "X-CSRF-Token": host.csrfToken},
        body: JSON.stringify(body)
      });
      const payload = await responseJson(response);
      if (epoch !== host.epoch || serial !== data.draftArtifactSerial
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
      if (epoch === host.epoch && serial === data.draftArtifactSerial) {
        data.draftArtifact = null;
        dom.querySelector("#draft-prepare-revision-version").value = "";
        dom.querySelector("#draft-prepare-artifact-version").value = "";
        data.draftArtifactMessage = "保存结果未知，请重新读取草稿工件版本。";
      }
    } finally {
      if (epoch === host.epoch && serial === data.draftArtifactSerial) {
        data.savingDraftArtifact = false;
        renderEngineering();
      }
    }
  }

  async function loadPublicationSource() {
    const data = engineering;
    const projectId = data.selectedProjectId;
    const revisionId = dom.querySelector("#publication-create-revision").value.trim();
    const nodeId = dom.querySelector("#publication-create-node").value.trim();
    if (!projectId || data.loadingPublicationSource || data.pendingEdits || simpleFlowLocked(data)) return;
    if (!pointIdPattern.test(revisionId) || !pointIdPattern.test(nodeId)) {
      data.publicationCreateMessage = "请先输入有效的草稿修订 ID 和节点 ID。";
      renderEngineering();
      return;
    }
    const epoch = host.epoch;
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
      if (epoch !== host.epoch || serial !== data.publicationSourceSerial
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
      if (epoch === host.epoch && serial === data.publicationSourceSerial
          && data.selectedProjectId === projectId)
        data.publicationCreateMessage = "无法读取发布来源，请重试。";
    } finally {
      if (epoch === host.epoch && serial === data.publicationSourceSerial
          && data.selectedProjectId === projectId) {
        data.loadingPublicationSource = false;
        renderEngineering();
      }
    }
  }

  async function createPublicationTask() {
    const data = engineering;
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
    const epoch = host.epoch;
    const projectId = project.projectId;
    const serial = ++data.publicationCreateSerial;
    data.creatingPublication = true;
    data.publicationCreateMessage = "正在创建待授权任务…";
    renderEngineering();
    try {
      const response = await fetch(source.activationRequired
        ? API.activationTasks : API.publicationTasks, {
        method: "POST", credentials: "same-origin", cache: "no-store",
        headers: { "Content-Type": "application/json", "X-CSRF-Token": host.csrfToken },
        body: JSON.stringify({ schemaVersion: "1", publicationId, projectId,
          revisionId, nodeId, sourceRowVersion, artifactRowVersion,
          expectedActualRevision: source.expectedActualRevision })
      });
      const payload = await responseJson(response);
      if (epoch !== host.epoch || serial !== data.publicationCreateSerial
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
      data.publicationInspection = data.flow.task?.publicationId === payload.publicationId
        ? null : {task:payload, message:''};
      data.publicationSource = null;
      data.publicationCreateMessage = source.activationRequired
        ? "激活任务已保存，尚未向节点派发。请核对任务状态后显式派发。"
        : "任务已保存，尚未向节点派发。请核对任务状态后显式派发。";
      dom.querySelector("#publication-task-id").value = publicationId;
    } catch (_) {
      if (epoch === host.epoch && serial === data.publicationCreateSerial
          && data.selectedProjectId === projectId) {
        data.publicationSource = null;
        data.publicationCreateMessage = "创建结果未知，请按任务 ID 查询后再重试。";
      }
    } finally {
      if (epoch === host.epoch && serial === data.publicationCreateSerial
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

  function publicationDetail(data) {
    const {flow, publicationInspection} = data;
    // A different task can be inspected without replacing the tracked task.
    if (publicationInspection && (!publicationInspection.task
        || publicationInspection.task.publicationId !== flow.task?.publicationId)) return publicationInspection;
    return {task:flow.task, message:flow.task ? flow.message : ''};
  }

  function isManualPublicationAction(task) {
    return ['pending_authorization','actual_unknown'].includes(task?.status);
  }

  function canDispatchPublication(data, task) {
    return !!host.session?.user?.userId && isManualPublicationAction(task)
      && task.projectId === data.selectedProjectId && !data.flow.publishDenied
      && !publicationEditingLocked(data.flow) && data.flow.task?.publicationId !== task.publicationId
      && !data.pendingEdits && !data.creatingDraft && !data.discoveringDrafts
      && !data.loadingPublication && !data.creatingPublication;
  }

  async function dispatchPublicationTask() {
    const data = engineering, flow = data.flow, {task} = publicationDetail(data), epoch = host.epoch;
    const current = () => !disposed && epoch === host.epoch && data === engineering
      && flow === data.flow && host.path === '/engineering' && task?.projectId === data.selectedProjectId;
    const eligible = () => current() && publicationDetail(data).task === task && canDispatchPublication(data, task);
    if (data.dispatchingPublication || !eligible()) return;
    const reconcile = task.status === 'actual_unknown';
    data.dispatchingPublication = true;
    data.publicationInspection = {task, message:reconcile ? '正在受理只读核查…' : '正在受理派发…'};
    renderEngineering();
    try {
      await submitPublication({task, reconcile, manual:true, eligible});
      if (current() && flow.task?.publicationId === task.publicationId)
        data.publicationInspection = null;
    } finally {
      if (data === engineering && flow === data.flow) {
        data.dispatchingPublication = false;
        if (current()) renderEngineering();
      }
    }
  }

  function simpleFlowLocked(data = engineering) {
    return data.dispatchingPublication || publicationEditingLocked(data.flow);
  }

  function legacyPublicationBusy(data = engineering) {
    return data.loadingPublication || data.loadingDraftArtifact || data.savingDraftArtifact
      || data.loadingPublicationSource || data.creatingPublication;
  }

  function simpleClient(onProgress = () => {}, generation) {
    const data = engineering;
    const projectId = data.selectedProjectId;
    const epoch = host.epoch;
    const selectionSerial = data.selectionSerial;
    if (!ui?.createEngineeringWorkflow) return null;
    return ui.createEngineeringWorkflow({actorUserId:host.session?.user?.userId,projectId, csrfToken: host.csrfToken,
      fetchImpl: fetch, isCurrent: () => data === engineering && epoch === host.epoch
        && projectId === data.selectedProjectId && selectionSerial === data.selectionSerial
        && (generation === undefined || generation === data.flow.generation),
      makeId: prefix => {
        if (typeof window.crypto?.randomUUID !== "function") throw Error("无法生成配置标识，请使用高级草稿入口。");
        return `${prefix}-${window.crypto.randomUUID()}`;
      }, onProgress});
  }

  function flowFailure(error, fallback, alert = true) {
    if (error.stale) return false;
    if (error.status === 401) {expireSession(); return false;}
    engineering.editingMessage = error.message || fallback;
    if (alert) showEngineeringError(engineering.editingMessage);
    return true;
  }

  function bindEngineeringDraft(draft) {
    const data = engineering;
    data.resumeBuildDraft='';data.buildEquipmentTab='config';
    for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
      data[`${editor}RevisionId`] = draft.revisionId;
      data[`${editor}RefreshVersion`]++;
    }
    dom.querySelector("#publication-create-revision").value = draft.revisionId;
    dom.querySelector("#draft-create-id").value = draft.revisionId;
  }

  function adoptEngineeringDraft(draft) {
    const data = engineering;
    if (data.pendingEdits || simpleFlowLocked(data)) return false;
    bindEngineeringDraft(draft);
    data.savedChangeKinds = [];
    data.flow.phase = "idle"; data.flow.message = ""; data.flow.task = null;
    data.editingMessage = "编辑版本已载入，保存修改后可发布。";
    clearPublicationSource();
    return true;
  }

  async function discoverEngineeringDrafts(append = false, {resumeBuild=false} = {}) {
    const data = engineering;
    const project = data.projects.find(item => item.projectId === data.selectedProjectId);
    if (!project || !["active", "pending_activation"].includes(project.status)
        || data.discoveringDrafts || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data)) return;
    const client = simpleClient(); if (!client) return;
    const serial = ++data.draftDiscoverySerial;
    const projectId = project.projectId;
    data.discoveringDrafts = true;
    if(resumeBuild)data.buildDraftError='';
    data.editingMessage = "正在查找已保存的编辑版本…";
    renderEngineering();
    try {
      const page = await client.listDrafts(append ? data.draftNext : undefined);
      if (data !== engineering || serial !== data.draftDiscoverySerial || projectId !== data.selectedProjectId) return;
      if (page.activeRevisionId !== (project.activeRevisionId ?? null)) {
        data.draftsLoaded = false;
        data.editingMessage = "工程已发布版本发生变化，请刷新工程目录后继续。";
        if(resumeBuild){data.buildDraftError=data.editingMessage;return;}
        showEngineeringError(data.editingMessage);
        return;
      }
      if (append && (page.projectRowVersion !== data.draftListVersion || page.activeRevisionId !== data.draftListBaseline)) {
        data.draftCandidates = []; data.draftNext = null; data.draftsLoaded = false;
        data.editingMessage = "编辑版本列表已变化，请重新读取后选择。";
        showEngineeringError(data.editingMessage);
        return;
      }
      data.draftCandidates = append ? [...data.draftCandidates, ...page.drafts] : page.drafts;
      data.draftNext = page.nextBeforeRevisionNumber;
      data.draftListVersion = page.projectRowVersion;
      data.draftListBaseline = page.activeRevisionId;
      project.rowVersion = page.projectRowVersion;
      data.draftsLoaded = true;
      // Station setup has already saved the first draft. Resume only that
      // unique unpublished draft without resetting publication recovery.
      if(resumeBuild){
        if(disposed||host.path!=='/engineering'||data.view!=='setup'||data.channelRevisionId
            ||data.browsingPublished||data.pendingEdits||simpleFlowLocked(data)||data.creatingDraft)return;
        if(page.activeRevisionId!==null||page.drafts.length!==1||page.nextBeforeRevisionNumber){
          data.buildDraftError=page.drafts.length?'存在多份建站草稿，请核对工程状态。':'未找到建站草稿，请重新读取站点信息。';
          return;
        }
        bindEngineeringDraft(page.drafts[0]);
        data.resumeBuildDraft=page.drafts[0].revisionId;
        return true;
      }
      data.editingMessage = data.draftCandidates.length ? "请选择要继续的编辑版本。" : "点击开始编辑，系统会准备编辑版本。";
      return true;
    } catch (error) {
      if (data === engineering && serial === data.draftDiscoverySerial) {
        data.draftsLoaded = false;
        if(flowFailure(error, "编辑版本读取失败，请重试。", false)&&resumeBuild)data.buildDraftError=data.editingMessage;
      }
    } finally {
      if (data === engineering && serial === data.draftDiscoverySerial) {
        data.discoveringDrafts = false; renderEngineering();
        void restoreSimplePublication();
      }
    }
  }

  async function selectEngineeringDraft(draft, returnView, graph=false) {
    const data = engineering;
    if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data)) return;
    const client = simpleClient(); if (!client) return;
    data.creatingDraft = true; renderEngineering();
    try {
      if (graph) {
        if (!await loadProjects(false,false) || data!==engineering) throw Error('无法核对工程基线，请刷新图模版本。');
      }
      const verified = await client.readDraft(draft.revisionId);
      if (graph && (data!==engineering || verified.rowVersion!==draft.revisionRowVersion ||
          verified.revisionNumber!==draft.revisionNumber || verified.basedOnRevisionId!==draft.basedOnRevisionId ||
          data.view!=='screens' || data.pendingEdits || simpleFlowLocked(data)))
        throw Error('草稿或当前编辑状态已变化，请重新打开图模版本。');
      const project = data.projects.find(item => item.projectId === data.selectedProjectId);
      if (verified.basedOnRevisionId !== (project?.activeRevisionId ?? null)) throw Error("此编辑版本的发布基线已变化，请重新选择。");
      if (!adoptEngineeringDraft(verified)) return;
      if (graph) {clearRuntimeModelFile();data.draftsLoaded=false;}
      data.browsingPublished = false;
      data.view = returnView||data.targetView||(['forward','auxiliary','central'].includes(host.context?.business)?'setup':'acquisition');
      beginMaintenanceEditing(data,singlePageView(data.view,host.context?.business));
      if(buildDraftScope(data)?.revisionId===verified.revisionId) data.resumeBuildDraft=verified.revisionId;
    } catch (error) {if (data === engineering) flowFailure(error, "编辑版本核验失败。");}
    finally {if (data === engineering) {data.creatingDraft = false; renderEngineering();}}
  }

  async function startSimpleEditing(target) {
    const data = engineering;
    if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data)) return;
    if (target) data.targetView = target === 'setup' ? '' : target;
    const view = target || data.targetView || (singlePageEngineering() ? 'setup' : 'acquisition');
    const epoch = host.epoch;
    data.view = view;
    beginMaintenanceEditing(data,singlePageView(view,host.context?.business));
    if (data.channelRevisionId) {data.browsingPublished = false;renderEngineering();return;}
    const client = simpleClient(); if (!client) return;
    const project = data.projects.find(item => item.projectId === data.selectedProjectId);
    if (!project || !["active", "pending_activation"].includes(project.status)) return;
    data.creatingDraft = true; data.editingMessage = "正在准备编辑版本…"; renderEngineering();
    try {
      const draft = await client.createDraft(project);
      if (data !== engineering || epoch !== host.epoch) return;
      if (!adoptEngineeringDraft(draft)) return;
      data.browsingPublished = false;
      data.view = view;
      data.draftsLoaded = false;
      void loadProjects(false);
    } catch (error) {
      if (data === engineering && flowFailure(error, "编辑版本准备失败。")) {
        if (error.revisionId) dom.querySelector("#draft-create-id").value = error.revisionId;
        data.draftsLoaded = false;
        if (error.status === 409) void loadProjects(false, false);
      }
    } finally {if (data === engineering) {data.creatingDraft = false; renderEngineering();}}
  }

  function canLeaveAlarmConfiguration() {
    const data = engineering;
    if (host.path !== '/ops' || !data.runtimeAlarmProjectId
        || !(data.pendingSources.alarms || data.runtimeAlarmStarting || data.creatingDraft || data.discoveringDrafts)) return true;
    data.runtimeAlarmNotice = data.pendingSources.alarms ? '请先保存或取消告警规则的修改。' : '正在准备告警规则草稿，请稍候。';
    onAlarmConfigurationChanged?.();
    return false;
  }

  async function startRuntimeAlarmConfiguration(projectId, ruleId) {
    const data = engineering, epoch = host.epoch;
    const current = () => !disposed && data === engineering && epoch === host.epoch && host.path === '/ops';
    if (!current() || data.pendingEdits || simpleFlowLocked(data) || data.runtimeAlarmStarting) return;
    data.runtimeAlarmProjectId = projectId;
    data.runtimeAlarmRuleId = ruleId;
    data.runtimeAlarmStarting = true;
    data.runtimeAlarmNotice = '';
    onAlarmConfigurationChanged?.();
    try {
      if (data.loadingProjects) await data.projectLoadDone;
      else if (!data.projects.some(project => project.projectId === projectId)) await loadProjects(false, false);
      if (!current()) return;
      if (!data.projects.some(project => project.projectId === projectId)) throw Error('当前没有该工程的配置权限。');
      if (data.selectedProjectId !== projectId && !selectEngineeringProject(projectId, false))
        throw Error('请先处理其他工程的编辑或发布。');
      await startSimpleEditing('alarms');
    } catch (error) {
      if (current()) data.runtimeAlarmNotice = error.message || '无法准备告警规则草稿。';
    } finally {
      if (current()) {
        data.runtimeAlarmStarting = false;
        onAlarmConfigurationChanged?.();
      }
    }
  }

  function alarmConfiguration(projectId) {
    if (!projectId || !host.hasWorkspace('/engineering') || !host.modules.has('configuration')) return null;
    const data = engineering, epoch = host.epoch;
    const active = data.runtimeAlarmProjectId === projectId;
    const current = () => !disposed && data === engineering && epoch === host.epoch && host.path === '/ops'
      && data.runtimeAlarmProjectId === projectId && data.selectedProjectId === projectId;
    const revisionId = current() && !data.sealedRevisionId ? data.alarmRevisionId : '';
    const loading = active && (data.runtimeAlarmStarting || data.loadingProjects || data.discoveringDrafts || data.creatingDraft);
    return {
      active, loading, start: ruleId => void startRuntimeAlarmConfiguration(projectId, ruleId),
      notice:active ? data.runtimeAlarmNotice || (!revisionId && !loading ? data.editingMessage : '') : '',
      close: () => {
        if (!canLeaveAlarmConfiguration()) return;
        data.runtimeAlarmProjectId = ''; data.runtimeAlarmNotice = '';
        onAlarmConfigurationChanged?.();
      },
      canLeave: canLeaveAlarmConfiguration,
      drafts:active && !revisionId && !loading && current() ? data.draftCandidates : [],
      moreDrafts:active && !revisionId && !loading && current() && !!data.draftNext,
      loadMoreDrafts: () => { if (current()) void discoverEngineeringDrafts(true); },
      chooseDraft: draft => { if (current()) void selectEngineeringDraft(draft, 'alarms'); },
      canPublish:!!revisionId && !loading && !data.pendingEdits && !data.flow.publishDenied && !simpleFlowLocked(data) && !legacyPublicationBusy(data),
      publish: () => {
        if (!revisionId || !current() || data.alarmRevisionId !== revisionId || !canLeaveAlarmConfiguration()
            || data.pendingEdits || data.flow.publishDenied || simpleFlowLocked(data) || legacyPublicationBusy(data)) return;
        navigate('/engineering', () => {
          data.runtimeAlarmProjectId = ''; data.runtimeAlarmNotice = '';
          alarmPublication = {projectId, revisionId};
        });
      },
      editor:revisionId ? {projectId, revisionId, business:host.context?.business, actorUserId:host.session?.user?.userId,
        csrfToken:host.csrfToken, epoch, visible:true, editable:!loading && !simpleFlowLocked(data),
        initialRuleId:data.runtimeAlarmRuleId,
        refreshVersion:data.alarmRefreshVersion, onSessionExpired:expireSession,
        onPendingChange:pending=>{
          if (!current() || data.alarmRevisionId !== revisionId) return;
          if (!pending) data.runtimeAlarmNotice = '';
          engineeringPendingChanged(pending, 'alarms');
        },
        onChanged:revision=>{
          if (!current() || revision !== revisionId || data.alarmRevisionId !== revisionId) return;
          draftChanged('alarm', revision);renderEngineering();
        }} : null,
    };
  }

  function resetSimpleScope() {
    const data = engineering;
    data.runtimeAfterPublication=null;
    data.resumeBuildDraft='';data.buildEquipmentTab='config';data.buildDraftError='';data.maintenanceEdit=null;
    stopSimplePolling();
    const generation = data.flow.generation + 1;
    data.flow = createPublicationState(generation);
    data.publicationInspection = null;
    data.dispatchingPublication = false;
    data.selectionSerial++;
    data.draftDiscoverySerial++;
    data.discoveringDrafts = false; data.draftsLoaded = false;
    data.draftCandidates = []; data.draftNext = null;
    data.editingMessage = ""; data.savedChangeKinds = [];
  }

  function cancelSimpleReview(returnToEditing = true) {
    const data = engineering;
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

  async function reviewOriginalPublication({includeMappingReview=true}={}) {
    const data = engineering, flow = data.flow, task = flow.task;
    if (flow.phase !== 'pending' || !task || data.pendingEdits || data.creatingDraft || data.discoveringDrafts) return;
    const project = data.projects.find(item => item.projectId === task.projectId);
    const generation = ++flow.generation;
    const client = simpleClient(undefined, generation); if (!client || !project) return;
    flow.client = client; flow.phase = 'preparing'; flow.review = null; flow.nodeOffline = false; data.showOriginalPublication = true;
    flow.message = '正在重新核对原任务的配置与发布来源…'; renderEngineering();
    try {
      if (task.revisionId !== data.channelRevisionId) {
        const draft = await client.readDraft(task.revisionId);
        if (data !== engineering || generation !== flow.generation) return;
        if (draft.basedOnRevisionId !== (project.activeRevisionId ?? null)) throw Object.assign(Error('原任务草稿基线已变化，请重新读取工程并检查当前草稿。'), {configurationIssue:true});
        flow.phase = 'pending';
        if (!adoptEngineeringDraft(draft)) throw Error('当前编辑状态已变化，请先处理未保存修改。');
        flow.task = task; flow.phase = 'preparing'; data.browsingPublished = false;
      }
      const review = await client.reviewExisting(task.publicationId, {projectStatus:project.status,
        expectedActiveRevisionId:project.activeRevisionId ?? null, reviewForwarding:includeMappingReview&&host.context?.business === 'forward'});
      if (data !== engineering || generation !== flow.generation) return;
      flow.review = review; flow.task = review.task; flow.phase = 'review'; flow.message = '配置检查通过。';
      data.publicationInspection = null;
      flow.nodeId = task.nodeId; flow.nodes = [task.nodeId]; renderEngineering();
    } catch (error) {
      if (data !== engineering || generation !== flow.generation || !flowFailure(error, '原任务核对失败。', false)) return;
      const recovery = await resolvePublicationReviewFailure({error, task, dispatchAttempted:flow.dispatchAttempted, query:value=>client.query(value)});
      if (data !== engineering || generation !== flow.generation) return;
      if (recovery.error?.status === 401) {expireSession(); return;}
      flow.review = null;
      if (recovery.kind === 'editable') {
        flow.task = recovery.task; data.publicationInspection = null; flow.phase = 'review_error';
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

  async function prepareSimplePublication({includeMappingReview=true,restore,impact,graph}={}) {
    const data = engineering;
    const flow = data.flow;
    if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || data.dispatchingPublication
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
      if (data !== engineering || flow.generation !== generation || data.channelRevisionId !== revisionId) return;
      if(impact&&(target.revisionRowVersion!==impact.revisionRowVersion||(project.activeRevisionId||'')!==impact.activeRevisionId))
        throw Error('草稿或运行版本已变化，本次未发布。请重新核对影响。');
      if(restore&&(target.revisionRowVersion!==restore.rowVersion||(project.activeRevisionId||'')!==restore.baseRevisionId))
        throw Error('还原版本或工程生效版本已变化，请核对当前工程。');
      const auxiliaryMms = host.context?.business === 'auxiliary' && target.channels.some(channel => channel.protocolId === 'iec61850');
      if((['central','forward','auxiliary'].includes(host.context?.business) || (restore&&target.nodes.length>1)) && target.nodes.length){
        const versions=await client.artifactVersions(revisionId,target.nodes[0]);
        if(data!==engineering||flow.generation!==generation)return;
        const useBundle=host.context?.business!=='auxiliary'||auxiliaryMms||versions.iec104ControlInventoryRequired===true||(restore&&target.nodes.length>1);
        if(versions.artifactFormat==='bundle_v1'&&useBundle){
          if(versions.bundlePreparationEnabled!==true)throw Error('当前草稿需要分区发布，但服务尚未启用。草稿已保留，尚未下发；请联系管理员启用分区发布后重新发布。');
          flow.phase='idle';flow.message='正在准备分区发布…';
          flow.partitionProgress=null;data.partitionContinue=null;
          data.partitionRestore=restore||null;data.partitionImpact=impact||null;
          data.partitionPublication=true;data.partitionPublishRequest=(data.partitionPublishRequest||0)+1;
          renderEngineering();return;
        }
      }
      if(graph && target.nodes.length>1) throw Error('图模联合发布涉及多个节点，请使用可同时发布这些节点的分区工件。');
      if(restore&&target.nodes.length>1)throw Error('还原配置涉及多个节点，当前发布格式无法同时应用这些节点。');
      flow.nodes = target.nodes;
      if (!target.channels.length) throw Error("尚未生成采集运行配置。请返回工程资料，补齐采集节点、装置连接和地址映射，再检查并生成。");
      if (!target.nodes.length) throw Error("请先为采集设备指定负责节点，并保存配置。");
      if (!target.nodes.includes(flow.nodeId)) flow.nodeId = target.nodes.length === 1 ? target.nodes[0] : "";
      if (!flow.nodeId) {flow.phase = "choose"; flow.message = "请选择一个发布目标节点，再检查配置。"; renderEngineering(); return;}
      dom.querySelector("#publication-create-node").value = flow.nodeId;
      let runtimeModelBase64;
      if (!restore && data.runtimeModelFile) {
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
        expectedActiveRevisionId: project.activeRevisionId ?? null, runtimeModelBase64, reviewForwarding: includeMappingReview&&host.context?.business === 'forward'});
      if (flow.generation !== generation) return;
      flow.review = review; flow.task = review.task; flow.phase = "review";
      data.publicationInspection = null;
      dom.querySelector("#publication-task-id").value = review.task.publicationId;
      dom.querySelector("#publication-create-id").value = review.task.publicationId;
      dom.querySelector("#publication-create-source-version").value = review.revisionRowVersion;
      dom.querySelector("#publication-create-artifact-version").value = review.artifactRowVersion;
      rememberSimplePublication(review.task);
      renderEngineering();
    } catch (error) {
      if (data === engineering && flow.generation === generation && flowFailure(error, "检查失败，请修正配置后再检查。", false)) {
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

  function checkOriginalPublication() {
    const flow = engineering.flow;
    if (flow.phase === 'restore_error' || flow.publishDenied) void restoreSimplePublication();
    else if (flow.manual && flow.phase === 'waiting') void loadPublicationTask();
    else if (flow.relatedPublicationId) void recoverRelatedPublication();
    else if (flow.phase === 'unknown') void reconcileSimplePublication();
    else if (['publishing','waiting'].includes(flow.phase)
        || (flow.task && flow.phase === 'error' && !['failed','rejected','expired'].includes(flow.task.status)))
      void pollSimplePublication({restart:true});
    else return false;
    return true;
  }

  function resumePublicationProgress() {
    const data = engineering, flow = data.flow;
    if (data.partitionPublication || hasBundlePublication({actorUserId:host.session?.user?.userId, projectId:data.selectedProjectId})) {
      data.partitionContinue?.(); return;
    }
    if (checkOriginalPublication()) return;
    if (flow.inline || ['pending','review'].includes(flow.phase)) {
      void publishSimpleConfiguration(undefined, {openMonitor:flow.openMonitor});
      return;
    }
    data.showOriginalPublication = true; data.showCompletedPublication = true; data.view = 'publication';
    renderEngineering();
    if (singlePageEngineering()) openInlineSection('publication');
  }

  async function cancelPendingPublication() {
    const data=engineering,flow=data.flow,task=flow.task;
    if(!task||task.status!=='pending_authorization'||flow.dispatchAttempted||flow.publishDenied||flow.publishClick||(simpleFlowLocked(data)&&flow.phase!=='review'))return;
    const client=flow.client||simpleClient();if(!client)return;
    flow.phase='cancelling';flow.message='正在取消未发布任务…';renderEngineering();
    try {
      const result=await client.cancel(task);
      if(disposed||data!==engineering)return;
      applySimpleTask(result);
    } catch(error) {
      if(disposed||data!==engineering)return;
      if(error.status===401){expireSession();return;}
      flow.phase='waiting';flow.message=error.message||'取消结果待核验，请查询原任务。';
      flow.client=client;renderEngineering();
    }
  }

  async function publishSimpleConfiguration(requestedRevision,{openMonitor=false,restore,section,graph}={}) {
    const data = engineering, flow = data.flow;
    const revisionId = requestedRevision || (flow.phase==='pending' ? flow.task?.revisionId : data.channelRevisionId);
    const originalPending = ()=>flow.phase==='pending' && flow.task?.revisionId===revisionId;
    if (data.dispatchingPublication || ['restoring','restore_error','preparing','submitting','publishing','waiting','unknown'].includes(flow.phase)
        || (flow.dispatchAttempted && flow.task && !['failed','rejected','expired'].includes(flow.task.status))) return;
    if (flow.publishClick || data.checkingPublicationImpact || !revisionId || (revisionId !== data.channelRevisionId && !originalPending()) || data.pendingEdits) return;
    let impact;
    if(section&&!restore&&['auxiliary','central'].includes(host.context?.business)){
      const projectId=data.selectedProjectId,epoch=host.epoch,view=data.view,maintenanceEdit=data.maintenanceEdit;
      const current=()=>!disposed&&data===engineering&&data.selectedProjectId===projectId&&host.epoch===epoch&&
        data.channelRevisionId===revisionId&&data.view===view&&data.maintenanceEdit===maintenanceEdit&&!data.pendingEdits&&!flow.publishDenied;
      data.checkingPublicationImpact=true;
      try{
        impact=await readPublicationImpact(projectId,revisionId);
        if(!current())return;
        if(graph) verifyGraphPublication(graph,impact);
        if(graph || needsPublicationImpactReview(impact,section)){
          if(!await confirmPublicationImpact(impact,section,dom.ownerDocument||document)||!current())return;
          const latest=await readPublicationImpact(projectId,revisionId);
          if(!current())return;
          if(!samePublicationImpact(impact,latest))throw Error('确认期间草稿或运行版本已变化，本次未发布。请重新点击「保存并生效」。');
        }
      }catch(error){
        if(current())flowFailure(error,'无法核对发布影响，本次未发布。');
        return;
      }finally{
        data.checkingPublicationImpact=false;
      }
    }
    if(graph && (!impact || graphRestorePending(data) || data.runtimeModelFile || flow.phase==='pending')) return;
    if(impact&&flow.phase==='review'&&(flow.review?.revisionRowVersion!==impact.revisionRowVersion||
        flow.review?.task.expectedActualRevision!==(impact.activeRevisionId||null))){
      showEngineeringError('原发布检查对应的草稿已变化，请返回编辑后重新检查。');
      return;
    }
    flow.publishClick = true;flow.inline=true;flow.openMonitor=openMonitor&&host.context?.business==='auxiliary';flow.startedAt=Date.now();
    if(restore){
      flow.nodeId='';flow.runtimeTarget=null;flow.partitionProgress=null;flow.inputProgress=null;
      if(flow.publishDenied){flow.phase='error';flow.message=publicationRecoveryStatus(flow).message;}
    }else data.view='setup';
    renderEngineering();
    try {
      await publishFromExplicitClick({
        current:()=>!disposed && data===engineering && (revisionId===data.channelRevisionId || originalPending()) && !data.pendingEdits && !flow.publishDenied,
        // The explicit one-click path immediately dispatches the server-validated
        // artifact. Full mapping browsing remains available on its own page and
        // in manual review; it must not scan every point before this dispatch.
        prepare:()=>flow.phase==='review' ? Promise.resolve() : prepareSimplePublication({includeMappingReview:false,restore,impact,graph}),
        ready:()=>flow.phase==='review' && flow.review?.task.revisionId===revisionId && !flow.dispatchAttempted,
        dispatch:()=>{
          if(impact&&(flow.review?.revisionRowVersion!==impact.revisionRowVersion||
              flow.review.task.expectedActualRevision!==(impact.activeRevisionId||null))){
            showEngineeringError('发布任务对应的版本变化，未下发。请返回编辑并重新核对。');
            return;
          }
          return confirmSimplePublication();
        },
      });
    } finally {
      flow.publishClick = false;
      if (data===engineering) renderEngineering();
    }
  }

  async function confirmSimplePublication() {
    const data = engineering, flow = data.flow, review = flow.review;
    const eligible = () => flow.phase === 'review' && flow.review === review && !data.pendingEdits
      && !flow.publishDenied && review?.task?.revisionId === data.channelRevisionId;
    if (!eligible()) return;
    data.showCompletedPublication = false;
    await submitPublication({task:review.task, review, eligible});
  }

  async function completePublicationRuntime(result,target) {
    const data=engineering,flow=data.flow,epoch=host.epoch,generation=flow.generation;
    if(flow.completingRuntime)return;flow.completingRuntime=true;
    const current=()=>!disposed&&data===engineering&&flow===data.flow&&generation===flow.generation&&epoch===host.epoch
      &&data.selectedProjectId===result.projectId&&host.path==='/engineering'&&flow.enterRuntimeOnComplete;
    const openMonitor=host.context?.business==='auxiliary'&&host.modules.has('equipment');
    flow.message=openMonitor?'发布完成，正在同步辅控主页…':'发布完成，正在同步本次通道的实时目录…';renderEngineering();
    try {
      if(data.projectLoadDone)await data.projectLoadDone;
      await recoverPublicationRead(async()=>{if(!await loadProjects(false,false))throw Object.assign(Error('正在同步发布目录'),data.projectLoadError||{status:503});},{current,attempts:12});
      if(!current())return;
      if(!data.projects.some(project=>project.projectId===result.projectId&&project.activeRevisionId===result.revisionId)){
        flow.message='当前生效版本已被另一发布更新，请核对本次发布结果。';showEngineeringError(flow.message);renderEngineering();return;
      }
      if(openMonitor){
        // A completed task confirms the commit. Wait for the same revision to open for runtime reads.
        const scope=createEquipmentScopeClient({projectId:result.projectId},fetch);
        await recoverPublicationRead(async()=>{
          const installation=await scope.installation();
          if(installation.runtimeReady!==true)
            throw Object.assign(Error('发布已完成，辅控运行目录尚未就绪。请稍后进入辅控主页，无需重新发布。'),{retryable:true});
          if(installation.revisionId!==result.revisionId)throw Error('辅控运行版本与本次发布不一致，请核对当前生效版本。');
        },{current,attempts:12});
        if(!current())return;
      }
      data.runtimeAfterPublication={projectId:result.projectId,revisionId:result.revisionId,target,openMonitor};enterPublishedRuntime();
    }catch(error){if(current()){
      if(error.status===401){expireSession();return;}
      flow.message=error.message||'暂时无法同步运行目录，请在此继续核验。';showEngineeringError(flow.message);renderEngineering();
    }}
    finally{flow.completingRuntime=false;}
  }

  function renderSimpleEngineering() {
    if (disposed) return;
    const data = engineering;
    const flow = data.flow;
    const project = data.projects.find(item => item.projectId === data.selectedProjectId);
    const central = host.context?.business === 'central';
    const locked = simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts;
    const start = dom.querySelector("#engineering-start-edit");
    dom.querySelector('#engineering-project-stage').hidden = host.context?.business === 'central' && data.view === 'screens' && data.browsingPublished;
    start.hidden = (!!data.channelRevisionId && !data.browsingPublished) || !project || central && ['screens','acquisition'].includes(data.view);
    start.disabled = !!data.pendingEdits || locked || !["active", "pending_activation"].includes(project?.status);
    start.textContent = "开始编辑";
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
    if (data.browsingPublished && flow.phase === 'idle') {
      dom.querySelector('#engineering-project-stage').textContent = '只读浏览';
    }
    const publicationNeedsAlert = flow.publishDenied || flow.nodeOffline || ['error','review_error','restore_error','unknown'].includes(flow.phase);
    const publicationAlert = publicationNeedsAlert ? flow.message : '';
    if (host.path === '/engineering' && publicationAlert !== data.lastPublicationAlert) {
      data.lastPublicationAlert = publicationAlert;
      showEngineeringError(publicationAlert);
    }
    const flowStatus = dom.querySelector("#publication-flow-status");
    const needsAttention = flow.nodeOffline || ["error", "review_error", "waiting", "unknown"].includes(flow.phase);
    flowStatus.hidden = !flow.message && !needsAttention && (flow.phase === 'completed' || central);
    flowStatus.textContent = flowStatus.hidden ? '' : flow.message || "检查通过后自动发布，完成后进入实时数据。";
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
    const runtimeButton=dom.querySelector('#publication-flow-runtime');
    runtimeButton.hidden=!(runtime.canOpenProject()&&flow.phase==='completed'&&flow.task?.status==='completed'&&project?.activeRevisionId===flow.task.revisionId);
    runtimeButton.textContent='检查采集与转发';
    runtimeButton.disabled=data.pendingEdits||locked;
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
      if (host.context?.business === 'forward') add('请核对点位的 IEC 104 地址和类型与实际装置一致；点表缺失时生成的是候选值。');
      const simulation = host.context?.patrolUdpSimulation;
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

  async function openRuntimeEngineering(reference) {
    if(!host.hasWorkspace('/engineering')||reference.projectId!==runtime.projectId)throw Error('当前没有对应工程配置权限。');
    const data=engineering,epoch=host.epoch;
    if(data.pendingEdits||simpleFlowLocked(data)||data.creatingDraft||data.discoveringDrafts||legacyPublicationBusy(data))throw Error('已有未保存编辑或待核验发布，请先处理当前配置。');
    if(data.loadingProjects)throw Error('正在读取工程权限，请稍后重试。');
    await loadProjects(false,false);
    if(epoch!==host.epoch||data!==engineering)return;
    const project=data.projects.find(p=>p.projectId===reference.projectId);
    if(!project||data.selectedProjectId!==reference.projectId)throw Error('当前配置工程与运行目标不一致，请重新核验工程权限。');
    if(project.activeRevisionId!==reference.revisionId)throw Error('已发布版本已变化，请返回运行监控重新选择目标。');
    if(data.pendingEdits||simpleFlowLocked(data))throw Error('当前编辑或发布状态已变化，请先处理。');
    data.runtimeReference=runtime.reference(reference);runtime.onConfigurationReference(data.runtimeReference);
    data.targetView=reference.destinationId?'forwarding':'setup';
    data.runtimeNavigationPending=true;
    if(!navigate('/engineering'))data.runtimeNavigationPending=false;
  }

  function openAuxiliaryEngineering(reference={}){
    const data=engineering,projectId=reference.projectId||runtime.projectId;
    if(data.pendingEdits||simpleFlowLocked()||data.creatingDraft||data.discoveringDrafts){data.editingMessage='已有未完成的工程编辑或发布，请先处理当前工作，再打开设备配置。';void navigate('/engineering');return;}
    if(data.selectedProjectId!==projectId){
      if(data.projects.some(project=>project.projectId===projectId)){const select=dom.querySelector('#project-select');select.value=projectId;select.dispatchEvent(new Event('change'));}
      else{stopSimplePolling();engineering=emptyEngineering();engineering.selectedProjectId=projectId;}
    }
    const next=engineering;next.placementStart=null;next.choosingPlacement=false;next.openReference=reference.projectId?runtime.reference(reference):null;
    next.controlSection=reference.controlSection==='lighting'?'lighting':'actions';
    next.targetView=['placement','equipment','control','alarms','screens','forwarding'].includes(reference.target)?(host.context?.business==='auxiliary'&&reference.target==='placement'?'equipment':reference.target):'';
    next.browsingPublished=true;next.view=['control','alarms','screens','forwarding'].includes(next.targetView)?'overview':next.targetView||'overview';runtime.onReturnReference(next.openReference);
    void navigate('/engineering');
  }

  function openSetupView() {
    if (unifiedNavigation && host.path !== '/engineering') { navigate('/engineering', () => {centralPendingEngineeringView = 'setup';}); return; }
    if(!canSelectEngineeringView('setup'))return;
    if(engineering.view!=='setup'&&(promptForwardingLeave(openSetupView)||promptMaintenanceLeave(openSetupView)))return;
    engineering.resumeBuildDraft='';
    rememberBuildStep(buildDraftScope(engineering),'setup');
    engineering.targetView='';
    engineering.view='setup';renderEngineering();
  }
  listen(dom.querySelector('#engineering-nav-setup'), 'click',openSetupView);
  listen(dom.querySelector('#engineering-other-settings summary'), 'click',event=>{if(firstSetupLocked())event.preventDefault();});
  function selectEngineeringView(id) {
      if (id === 'alarms' && host.hasWorkspace('/ops') && host.modules.has('alarms')) {
        if (host.path !== '/engineering' || canSelectEngineeringView(id))
          runtime.openAlarmRules(engineering.selectedProjectId || runtime.projectId);
        return;
      }
      if (unifiedNavigation && host.path !== '/engineering') { navigate('/engineering', () => {centralPendingEngineeringView = id;}); return; }
      if (!canSelectEngineeringView(id)) return;
      const destination=sharedEngineeringView(id)?singlePageView(id,host.context?.business):id;
      if (engineering.view !== destination) {
        const continueNavigation=()=>selectEngineeringView(id);
        if(promptForwardingLeave(continueNavigation)||promptMaintenanceLeave(continueNavigation))return;
      }
      // Policy navigation prepares its own verified draft, using the same
      // editing workflow as forwarding rather than depending on that page.
      if (singlePageEngineering() && ['alarms','control'].includes(id)
          && (engineering.browsingPublished || !engineering[`${id==='alarms'?'alarm':id}RevisionId`])) {
        void startSimpleEditing(id);
        return;
      }
      if (id==='forwarding' && !host.context?.localForward && host.context?.business!=='auxiliary' && !engineering.forwardingRevisionId) {
        engineering.targetView='forwarding';
        void startSimpleEditing();
        return;
      }
      if (engineering.view === id) {renderEngineeringView(); return;}
      if (id === 'overview') {
        if (engineering.pendingEdits || simpleFlowLocked()) return;
        engineering.browsingPublished = true;
      }
      if (["preparing", "submitting"].includes(engineering.flow.phase)) return;
      if (id !== "publication" && engineering.flow.phase === "review") cancelSimpleReview(false);
      if(engineering.openReference?.target&&id!==engineering.openReference.target){if(['equipment','placement'].includes(id)){engineering.targetView=id;engineering.openReference={...engineering.openReference,target:id};}else{engineering.targetView='';engineering.openReference=null;}}
      engineering.placementStart=null;
      const scope=id==='equipment'?buildDraftScope(engineering):null;
      if(scope){
        engineering.buildEquipmentTab='config';
        engineering.resumeBuildDraft='';
        rememberBuildStep(scope,'config');
      }
      engineering.view = id;
      renderEngineering();
  }
  for (const id of [...engineeringViews,'backup']) {
    listen(dom.querySelector(`#engineering-nav-${id}`), "click", () => selectEngineeringView(id));
  }
  listen(dom.querySelector("#engineering-open-publication"), "click", () => {
    const data = engineering;
    if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data) || legacyPublicationBusy(data)) return;
    engineering.view = "publication";
    renderEngineeringView();
    void publishSimpleConfiguration();
  });
  listen(dom.querySelector("#engineering-start-edit"), "click", () => {
    const view = engineering.view;
    engineering.targetView = ['alarms','control'].includes(view) || host.context?.business === 'central' && view === 'screens'
      ? view : engineering.openReference?.target || '';
    void startSimpleEditing();
  });
  listen(dom.querySelector("#publication-flow-prepare"), "click", () => {
    if (!checkOriginalPublication()) void publishSimpleConfiguration();
  });
  listen(dom.querySelector('#publication-flow-runtime'), 'click',()=>{
    const data=engineering,project=data.projects.find(p=>p.projectId===data.selectedProjectId),flow=data.flow;
    if(data.pendingEdits||flow.phase!=='completed'||flow.task?.status!=='completed'||project?.activeRevisionId!==flow.task.revisionId)return;
    runtime.openProject(project.projectId,{overview:true});
  });
  listen(dom.querySelector("#publication-flow-confirm"), "click", () => void publishSimpleConfiguration());
  listen(dom.querySelector("#publication-flow-cancel"), "click", () => cancelSimpleReview());
  listen(dom.querySelector("#publication-target-select"), "change", event => {
    const data = engineering;
    if (simpleFlowLocked(data) || !data.flow.nodes.includes(event.currentTarget.value)) return;
    data.flow.nodeId = event.currentTarget.value;
    renderEngineering();
  });
  listen(dom.querySelector("#engineering-draft-close"), "click", () => {
    dom.querySelector("#engineering-draft-selector").open = false;
    dom.querySelector("#draft-create-title").focus({preventScroll: true});
  });
  listen(dom.querySelector("#engineering-back-button"), "click", () => navigate("/workspaces"));
  function selectEngineeringProject(projectId, discover = true) {
    if (engineering.pendingEdits || simpleFlowLocked() || engineering.creatingDraft || engineering.discoveringDrafts) return false;
    resetSimpleScope();engineering.placementStart=null;engineering.openReference=null;engineering.targetView="";
    engineering.selectedProjectId = projectId;
    engineering.browsingPublished = true;
    const published = !!engineering.projects.find(project => project.projectId === projectId)?.activeRevisionId;
    if (engineering.view !== 'backup') engineering.view = published ? 'overview' : 'setup';
    engineering.browsingPublished = published;
    engineering.publicationCreateMessage = "";
    engineering.publicationLookupSerial++;
    engineering.loadingPublication = false;
    engineering.publicationCreateSerial++;
    engineering.creatingPublication = false;
    engineering.publicationSourceSerial++;
    engineering.loadingPublicationSource = false;
    engineering.publicationSource = null;
    engineering.draftArtifactSerial++;
    engineering.draftArtifact = null;
    engineering.loadingDraftArtifact = false;
    engineering.savingDraftArtifact = false;
    engineering.draftArtifactMessage = "";
    clearRuntimeModelFile();
    engineering.draftCreateSerial++;
    engineering.creatingDraft = false;
    engineering.draftCreateMessage = "";
    engineering.channelRevisionId = "";
    engineering.sealedRevisionId = "";
    engineering.channelRefreshVersion++;
    engineering.pointRevisionId = "";
    engineering.pointRefreshVersion++;
    engineering.bindingRevisionId = "";
    engineering.screenRevisionId = "";
    engineering.alarmRevisionId = "";
    engineering.equipmentRevisionId = "";
      engineering.controlRevisionId = "";
      engineering.forwardingRevisionId = "";
    engineering.alarmRefreshVersion++;
    engineering.equipmentRefreshVersion++;
      engineering.controlRefreshVersion++;
      engineering.forwardingRefreshVersion++;
    engineering.bindingRefreshVersion++;
    dom.querySelector("#draft-prepare-revision-version").value = "";
    dom.querySelector("#draft-prepare-artifact-version").value = "";
    dom.querySelector("#publication-create-source-version").value = "";
    dom.querySelector("#publication-create-artifact-version").value = "";
    renderEngineering();
    if (discover && !host.context?.localForward && engineering.view !== 'backup')
      void restoreSimplePublication();
    return true;
  }
  listen(dom.querySelector("#project-select"), "change", event => {
    const select=event.currentTarget,projectId=select.value;
    if(projectId!==engineering.selectedProjectId&&promptMaintenanceLeave(()=>selectEngineeringProject(projectId))){
      select.value=engineering.selectedProjectId;return;
    }
    if (!selectEngineeringProject(projectId)) select.value=engineering.selectedProjectId;
  });
  listen(dom.querySelector("#publication-task-form"), "submit", event => {
    event.preventDefault();
    void loadPublicationTask();
  });
  listen(dom.querySelector("#publication-create-form"), "submit", event => {
    event.preventDefault();
    void createPublicationTask();
  });
  listen(dom.querySelector("#draft-create-form"), "submit", event => {
    event.preventDefault();
    void createDraftRevision();
  });
  listen(dom.querySelector("#draft-find-button"), "click", () =>
    void findDraftRevision());
  listen(dom.querySelector("#publication-source-button"), "click", () =>
    void loadPublicationSource());
  listen(dom.querySelector("#draft-prepare-check"), "click", () =>
    void loadDraftArtifactVersions());
  listen(dom.querySelector("#draft-prepare-save"), "click", () =>
    void saveDraftArtifact());
  listen(dom.querySelector("#draft-runtime-model"), "change", event => {
    const file = event.currentTarget.files?.[0];
    if (file && (!file.size || file.size > 8 * 1024 * 1024)) {
      clearRuntimeModelFile();
      engineering.draftArtifactMessage = "请选择非空且不超过 8 MiB 的运行模型 JSON。";
    } else engineering.runtimeModelFile = file || null;
    renderEngineering();
  });
  listen(dom.querySelector("#draft-runtime-model-clear"), "click", () => {
    clearRuntimeModelFile(); renderEngineering();
  });
  listen(dom.querySelector("#publication-create-revision"), "input", clearPublicationSource);
  listen(dom.querySelector("#publication-create-node"), "input", clearPublicationSource);
  listen(dom.querySelector("#publication-dispatch-button"), "click", () =>
    void dispatchPublicationTask());
  listen(dom.querySelector("#load-more-projects"), "click", () =>
    void loadProjects(Boolean(engineering.projectCursor)));


  function leave() {
    if (errorDialog.open) errorDialog.close();
    if (engineering.flow.enterRuntimeOnComplete) {
      engineering.flow.enterRuntimeOnComplete = false;
      if (engineering.flow.task) rememberSimplePublication(engineering.flow.task);
    }
    engineering.runtimeAfterPublication = null;
  }

  function stop() {
    if(maintenanceLeaveDialog?.open)maintenanceLeaveDialog.close('stay');
    if (errorDialog.open) errorDialog.close();
    stopSimplePolling();
    requests.abort();
  }

  function reset({startInSetup = false} = {}) {
    forwardingLeaveHandler = null;
    centralPendingEngineeringView = null;
    alarmPublication = null;
    stop();
    ui.resetEngineering?.();
    engineering = emptyEngineering();
    // Even an active project opens setup. ProjectSetup still requires a draft to edit it.
    if (startInSetup) {
      engineering.view = 'setup';
    }
  }

  function suspend() {
    stop();
    engineering.choosingPlacement=false;
    if(host.path==='/engineering'&&engineering.openReference?.editPlacement)
      engineering.openReference={...engineering.openReference,editPlacement:false};
    if (engineering.runtimeAlarmProjectId) {
      engineering.runtimeAlarmProjectId = ''; engineering.runtimeAlarmStarting = false;
      delete engineering.pendingSources.alarms;
      engineering.pendingEdits = Object.values(engineering.pendingSources).some(Boolean);
    }
    ui.resetEngineering?.();
    if (engineering.flow.phase === 'restoring') engineering.flow.phase = 'idle';
    engineering.flow.partitionProgress = null;
    engineering.partitionContinue = null;
    engineering.loadingProjects = false;
    engineering.loadingPublication = false;
    engineering.loadingDraftArtifact = false;
    engineering.loadingPublicationSource = false;
    engineering.discoveringDrafts = false;
    ++engineering.draftDiscoverySerial;
  }

  function applyNavigation(changedWorkspace) {
    if(changedWorkspace&&host.path!=='/engineering')engineering.maintenanceEdit=null;
    if (host.path === '/engineering' && alarmPublication) {
      const intent = alarmPublication; alarmPublication = null;
      if (intent.projectId === engineering.selectedProjectId && intent.revisionId === engineering.alarmRevisionId)
        void publishSimpleConfiguration(intent.revisionId);
    }
    if (host.path === '/engineering' && centralPendingEngineeringView) {
      const target = centralPendingEngineeringView; centralPendingEngineeringView = null;
      if (['alarms','control'].includes(target) && (!engineering.loaded || engineering.loadingProjects)) {
        const data = engineering, epoch = host.epoch;
        const ready = data.loadingProjects ? data.projectLoadDone : loadProjects(false, false);
        void Promise.resolve(ready).then(() => {
          if (!disposed && data === engineering && epoch === host.epoch && host.path === '/engineering'
              && data.loaded && data.selectedProjectId) selectEngineeringView(target);
        });
      } else if (target === 'setup') openSetupView(); else selectEngineeringView(target);
    }
    if (changedWorkspace && host.path === '/engineering' && host.context?.business === 'forward' && engineering.flow.phase === 'completed' && engineering.view !== 'backup') {
      engineering.view = 'setup'; engineering.showCompletedPublication = false;
    }
  }

  function resumeRuntimeNavigation() {
    const runtimeData=engineering;
    if(host.path==='/engineering'&&host.modules.has('configuration')&&runtimeData.runtimeNavigationPending){
      runtimeData.runtimeNavigationPending=false;
      if(host.context?.business==='auxiliary'&&runtimeData.targetView==='forwarding'){
        runtimeData.view='forwarding';renderEngineering();return;
      }
      const runtimeEpoch=host.epoch;
      void startSimpleEditing().then(()=>{
        if(runtimeEpoch!==host.epoch||runtimeData!==engineering)return;
        runtimeData.view=runtimeData.targetView;renderEngineering();
        if(singlePageEngineering()&&runtimeData.runtimeReference?.destinationId&&runtimeData.forwardingRevisionId)openInlineSection('forwarding');
      });
    }
  }

  function updateVisibility(workspaceAllowed) {
    if (navigationSlot && engineeringSidebar) engineeringSidebar.hidden = unifiedNavigation
      ? !host.modules.has('configuration') || !host.hasWorkspace('/engineering')
      : host.path !== '/engineering' || !workspaceAllowed || (host.context?.business!=='forward' && singlePageEngineering() && singlePageSections.has(engineering.view));

    if (workspaceAllowed && host.path !== '/engineering') {
      ui?.updateIdentity?.({epoch: host.epoch, projectId: engineering.selectedProjectId,
        csrfToken: host.csrfToken, visible: false, onSessionExpired: expireSession,
        onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
    }
  }

  function renderRoute() {
    dom.querySelector("#engineering-panel").hidden = host.path !== "/engineering";
    if (host.path === "/engineering") {
      renderEngineering();
      if (!engineering.loaded && !engineering.loadingProjects && !engineering.projectLoadError) void loadProjects(false);
      resumeRuntimeNavigation();
    }
  }

  function handleNavigation(action) {
    if (!host.hasWorkspace('/engineering')) return;
    if (action.view === 'control' && canSelectEngineeringView('control'))
      engineering.controlSection = action.controlSection === 'lighting' ? 'lighting' : 'actions';
    if (action.view === 'setup') openSetupView();
    else if (action.view) selectEngineeringView(action.view);
    else navigate('/engineering');
  }

  function deactivate() {
    if (disposed) return;
    disposed = true;
    forwardingLeaveHandler = null;
    stop();
    listeners.abort();
    host.context?.setWorkspaceNavigationLock?.(false);
    restoreEngineeringSidebar();
  }

  function dispose() {
    deactivate();
    ui.disposeEngineering?.();
  }

  return {canNavigate, leave, reset, suspend, deactivate, dispose,
    applyNavigation, updateVisibility, renderRoute, renderEngineeringView,
    reportAuxiliaryFrame, selectEngineeringView, syncAlarmRulesNavigation, openRuntimeEngineering, openAuxiliaryEngineering, handleNavigation,
    alarmConfiguration, canLeaveAlarmConfiguration,
    get projectId() { return engineering.selectedProjectId; },
  };
}
