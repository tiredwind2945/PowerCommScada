"use strict";

const API = Object.freeze({
  login: "/api/v1/auth/login",
  me: "/api/v1/auth/me",
  logout: "/api/v1/auth/logout",
  password: "/api/v1/auth/password",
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
    view: "overview", browsingPublished: true, editingRequested: false, pendingEdits: false, pendingSources: {}, draftPanelRevision: null, sealedRevisionId: "",
    loadingProjects: false, message: "",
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
    screenRevisionId: "", screenRefreshVersion: 0,
    alarmRevisionId: "", alarmRefreshVersion: 0,
    equipmentRevisionId: "", equipmentRefreshVersion: 0,
    forwardingRevisionId: "", forwardingRefreshVersion: 0,
    controlRevisionId: "", controlRefreshVersion: 0,
    publicationLookupSerial: 0, publicationCreateSerial: 0,
    publicationSourceSerial: 0,
    draftCandidates: [], draftNext: null, draftsLoaded: false,
    draftListBaseline: null, draftListVersion: "", discoveringDrafts: false,
    draftDiscoverySerial: 0, selectionSerial: 0, editingMessage: "", savedChangeKinds: [],
    flow: {phase: "idle", generation: 0, message: "", nodes: [], nodeId: "",
      review: null, task: null, client: null, pollTimer: null, polls: 0, querying: false} };
}

const publicationStatusNames = Object.freeze({
  pending_authorization: "待授权", preparing: "准备中", prepared: "已准备",
  activating: "激活中", node_applied_pending_commit: "节点已应用，待确认",
  completed: "已完成", rejected: "已拒绝", failed: "失败",
  actual_unknown: "节点实际状态未知", expired: "已过期"
});

const state = { session: null, csrfToken: "", engineering: emptyEngineering(), epoch: 0,
  opsView: "screen", opsProjectId: "", opsAutoSelectScreen: false, opsOpenPoint: null, opsOpenNonce: 0, diagnosticsOpenPoint: null, opsReturnReference: null,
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
function minimumPasswordCharacters() {
  const value = state.session?.minimumPasswordCharacters;
  return Number.isInteger(value) && value >= 15 && value <= 128 ? value : 15;
}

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
  stopSimplePolling();
  window.PowerCommChannelUI?.reset();
  stopOpsMonitor();
  state.session = payload;
  state.opsView = "screen";
  state.opsProjectId = "";
  state.opsOpenPoint = null;state.diagnosticsOpenPoint=null;state.opsReturnReference=null;
  state.csrfToken = typeof payload.csrfToken === "string" ? payload.csrfToken : "";
  state.engineering = emptyEngineering();
  clearRuntimeModelFile();
  state.epoch += 1;
}

function expireSession() {
  stopSimplePolling();
  window.PowerCommChannelUI?.reset();
  stopOpsMonitor();
  state.session = null;
  state.opsProjectId = "";
  state.opsOpenPoint = null;state.diagnosticsOpenPoint=null;state.opsReturnReference=null;
  state.csrfToken = "";
  state.engineering = emptyEngineering();
  clearRuntimeModelFile();
  state.epoch += 1;
  navigate("/login", true);
}

function internalWorkspacePath(path) {
  return typeof path === "string" && /^\/(ops|engineering|diagnostics)$/.test(path);
}

function navigate(path, replace = false) {
  if ((state.engineering.pendingSources.identity||state.engineering.pendingSources.placement) && window.location.pathname === "/engineering" && path !== "/engineering") {
    state.engineering.view = state.engineering.pendingSources.identity?"users":"placement"; renderEngineering(); return;
  }
  if (state.session?.user?.passwordChangeRequired && path !== "/password") path = "/password";
  if (!internalWorkspacePath(path) && path !== "/login" && path !== "/workspaces" && path !== "/password")
    path = "/workspaces";
  if (path !== "/engineering") stopSimplePolling();
  window.history[replace ? "replaceState" : "pushState"]({}, "", path);
  renderRoute();
}

function workspaces() {
  const items = state.session && Array.isArray(state.session.availableWorkspaces)
    ? state.session.availableWorkspaces : [];
  return items.filter(item => item && internalWorkspacePath(item.entryPath));
}

function routeAfterLogin() {
  if (state.session?.user?.passwordChangeRequired) { navigate("/password", true); return; }
  const items = workspaces();
  if (items.length === 1) navigate(items[0].entryPath, true);
  else navigate("/workspaces", true);
}

function showLogin() {
  document.querySelector("body").setAttribute("data-view", "login");
  document.querySelector("#header-session").hidden = true;
  loginView.hidden = false;
  shellView.hidden = true;
  passwordInput.value = "";
  window.setTimeout(() => passwordInput.focus(), 0);
}

function workspaceDescription(id) {
  return {
    ops: "查看接线图、设备状态和告警",
    engineering: "配置采集设备、点表和转发",
    diagnostics: "检查连接、查看日志、排查故障"
  }[id] || "进入授权工作区";
}

function renderWorkspaceCards(items) {
  workspaceList.replaceChildren();
  workspaceList.setAttribute("data-count", String(items.length));
  items.forEach((workspace, index) => {
    const link = document.createElement("a");
    link.className = "workspace-card";
    link.href = workspace.entryPath;
    link.addEventListener("click", event => {
      event.preventDefault();
      navigate(workspace.entryPath);
    });

    const icon = document.createElement("span");
    icon.className = "workspace-icon";
    icon.setAttribute("aria-hidden", "true");
    const iconImage = document.createElement("img");
    const iconName = {ops: "monitor", engineering: "gear", diagnostics: "wrench"}[workspace.id] || "buildings";
    iconImage.src = `/assets/home/${iconName}.svg`;
    iconImage.alt = "";
    iconImage.width = 32;
    iconImage.height = 32;
    icon.append(iconImage);
    const copy = document.createElement("div");
    copy.className = "workspace-copy";
    const title = document.createElement("h2");
    title.textContent = workspace.name;
    const description = document.createElement("p");
    description.textContent = workspaceDescription(workspace.id);
    const action = document.createElement("span");
    action.className = "workspace-entry-action";
    const actionLabel = document.createElement("span");
    actionLabel.textContent = `进入${workspace.name}`;
    const arrow = document.createElement("img");
    arrow.src = `/assets/home/${index === 0 ? "arrow-right-white" : "arrow-right"}.svg`;
    arrow.alt = "";
    arrow.width = 20;
    arrow.height = 20;
    action.append(actionLabel, arrow);
    copy.append(title, description);
    link.append(icon, copy, action);
    workspaceList.append(link);
  });
}

const engineeringViews = ["overview", "acquisition", "forwarding", "equipment", "control", "alarms", "screens", "placement", "publication", "users"];
function renderEngineeringView() {
  const view = state.engineering.view;
  document.querySelector('#engineering-setup-root').hidden = view !== 'setup';
  document.querySelector('#engineering-layout').hidden = view === 'setup';
  document.querySelector("#engineering-main").setAttribute("data-identity-view", String(view === "users"));
  if (state.engineering.renderedView !== view) {
    const main = document.querySelector("#engineering-main");
    main.scrollTop = 0;
    main.scrollLeft = 0;
    state.engineering.renderedView = view;
  }
  for (const id of engineeringViews) {
    document.querySelector(`#engineering-${id}-view`).hidden = id !== view;
    document.querySelector(`#engineering-nav-${id}`).setAttribute("aria-current", id === view ? "page" : "false");
  }
  const published = state.engineering.browsingPublished;
  document.querySelector('#engineering-main').setAttribute('data-published-view', String(published));
  for (const id of ['forwarding', 'control', 'alarms', 'screens', 'publication'])
    document.querySelector(`#engineering-nav-${id}`).hidden = published && (id !== 'publication' || !state.engineering.flow.task);
  document.querySelector('#engineering-nav-setup').hidden = published;document.querySelector('#engineering-nav-setup').disabled=state.engineering.pendingEdits||simpleFlowLocked();
  if (published && ['overview', 'acquisition', 'equipment'].includes(view)) {
    document.querySelector('#engineering-overview-view').hidden = false;
    document.querySelector('#engineering-acquisition-view').hidden = true;
    document.querySelector('#engineering-equipment-view').hidden = true;
  }
}
function engineeringPendingChanged(pending, source = "acquisition") {
  const data = state.engineering;
  data.pendingSources[source] = pending;
  const anyPending = Object.values(data.pendingSources).some(Boolean);
  if (data.pendingEdits === anyPending) return;
  data.pendingEdits = anyPending;
  if (!anyPending) retirePublishedDraft();
  renderEngineering();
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
function renderEngineering() {
  const data = state.engineering;
  const select = document.querySelector("#project-select");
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
  document.querySelector("#project-directory-message").textContent = data.message;
  const moreProjects = document.querySelector("#load-more-projects");
  moreProjects.hidden = !data.projectCursor && (data.loaded || data.loadingProjects);
  moreProjects.disabled = data.loadingProjects || data.pendingEdits;
  moreProjects.textContent = data.projectCursor ? "加载更多工程" : "重试加载工程";

  document.querySelector("#publication-task-button").disabled =
    !data.selectedProjectId || data.loadingPublication;
  const selectedProject = data.projects.find(item =>
    item.projectId === data.selectedProjectId);
  const canEditProject = selectedProject && ["active", "pending_activation"].includes(selectedProject.status);
  const flowLocked = simpleFlowLocked(data);
  const canCreate = canEditProject && !data.pendingEdits && !flowLocked && !data.discoveringDrafts;
  select.disabled ||= flowLocked || data.creatingDraft || data.discoveringDrafts;
  document.querySelector("#draft-create-id").disabled = data.pendingEdits || data.creatingDraft;
  document.querySelector("#draft-create-note").disabled = data.pendingEdits || data.creatingDraft;
  document.querySelector("#engineering-active-revision").textContent = selectedProject?.activeRevisionId || "尚未发布";
  document.querySelector("#engineering-draft-revision").textContent = data.sealedRevisionId
    ? `${data.sealedRevisionId}（已发布，当前编辑未提交）` : data.channelRevisionId || "未选择";
  document.querySelector("#engineering-node-status").textContent = "待核验";
  document.querySelector("#engineering-project-stage").textContent = data.channelRevisionId ? "工程草稿" : "未选草稿";
  if (window.PowerCommChannelUI?.icons) {
    for (const [id, name] of [["acquisition", "devices"], ["forwarding", "forward"], ["publication", "check"], ["settings", "gear"], ["back", "back"], ["notice", "info"], ["draft-close", "close"]]) {
      document.querySelector(`#engineering-icon-${id}`).src = window.PowerCommChannelUI.icons[name];
    }
  }
  renderEngineeringView();
  document.querySelector("#engineering-back-button").disabled = data.pendingEdits;
  if (data.draftPanelRevision !== data.channelRevisionId) {
    document.querySelector("#engineering-draft-selector").open = false;
    data.draftPanelRevision = data.channelRevisionId;
  }
  document.querySelector("#draft-create-button").disabled =
    !canCreate || data.creatingDraft;
  document.querySelector("#draft-find-button").disabled =
    !canCreate || data.creatingDraft;
  document.querySelector("#draft-create-message").textContent = data.draftCreateMessage;
  const projectId = data.selectedProjectId;
  const epoch = state.epoch;
  const current = () => state.epoch === epoch && state.engineering.selectedProjectId === projectId;
  const changed = (source, revisionId, options = {}) => {
    if (current() && state.engineering[`${source}RevisionId`] === revisionId) {
      draftChanged(source, revisionId);
      if (options.resultUnknown) data.editingMessage = "画面保存结果待核验，请重新读取草稿；发布检查需要重新执行。";
      renderEngineering();
    }
  };
  window.PowerCommChannelUI?.updateProjectSetup?.({
    project:selectedProject,projects:data.projects,drafts:data.draftCandidates,draftMore:data.draftNext,revisionId:data.channelRevisionId,csrfToken:state.csrfToken,epoch,
    visible:data.view==='setup'&&window.location.pathname==='/engineering',loading:data.loadingProjects||data.discoveringDrafts,
    locked:flowLocked||data.creatingDraft||Object.entries(data.pendingSources).some(([key,value])=>key!=='setup'&&value),directoryMessage:data.message,
    onSessionExpired:commonExpired,onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'setup');},
    onCommitted:result=>{
      if(!current())return;
      for(const editor of ['channel','point','binding','screen','alarm','equipment','forwarding','control']){data[`${editor}RevisionId`]=result.revisionId;data[`${editor}RefreshVersion`]++;}
      selectedProject.name=result.projectName;data.savedChangeKinds=['channel','point','equipment','screen'];
      document.querySelector('#publication-create-revision').value=result.revisionId;document.querySelector('#draft-create-id').value=result.revisionId;
      data.flow.phase='idle';data.flow.message='';data.flow.review=null;clearPublicationSource();renderEngineering();
    },
    onAdvanced:view=>{if(!current())return;data.view=view;renderEngineering();},
    onPublish:()=>{if(!current())return;data.view='publication';renderEngineering();void prepareSimplePublication();},
    onSelectDraft:async draft=>{await selectEngineeringDraft(draft);if(current()){data.view='setup';renderEngineering();}},
    onMoreDrafts:()=>void discoverEngineeringDrafts(true),
    onStartEditing:async()=>{await startSimpleEditing();if(current()){data.view='setup';renderEngineering();}},
    onRuntime:()=>{if(!current())return;state.opsProjectId=projectId;state.opsAutoSelectScreen=true;state.opsView='screen';void navigate('/ops');},
    onProjectChange:id=>{if(!current()||data.pendingEdits)return;const select=document.querySelector('#project-select');select.value=id;select.dispatchEvent(new Event('change'));}
  });
  window.PowerCommChannelUI?.updatePublishedConfiguration?.({
    project:selectedProject, epoch, draftRevisionId:data.channelRevisionId, hasDrafts:!!data.draftCandidates.length,
    onReturn:()=>returnToAuxiliaryDevice(data.openReference),openReference:data.openReference,section:data.view, visible:data.browsingPublished&&['overview','acquisition','equipment'].includes(data.view)&&window.location.pathname==='/engineering',
    onSessionExpired:commonExpired, onRefreshProject:()=>{if(current())void loadProjects(false);},
    onSection:view=>{if(current()&&!data.pendingEdits){data.view=view;renderEngineering();}},
    onRuntime:()=>{if(current()){state.opsProjectId=projectId;state.opsAutoSelectScreen=true;state.opsView='screen';void navigate('/ops');}}
  });
  function commonExpired(){if(current())expireSession();}
  const commonContext = {projectId,
    csrfToken: state.csrfToken, epoch: state.epoch, editable: !!canEditProject && !data.browsingPublished && !data.creatingDraft && !data.sealedRevisionId && !flowLocked && !data.discoveringDrafts,
    activeRevisionId: selectedProject?.activeRevisionId,
    onSessionExpired: () => {if (current()) expireSession();}};
  window.PowerCommChannelUI?.updateAcquisition({
    channel: {...commonContext, revisionId: data.channelRevisionId,
      refreshVersion: data.channelRefreshVersion, onChanged: revisionId => changed('channel', revisionId)},
    point: {...commonContext, revisionId: data.pointRevisionId,
      refreshVersion: data.pointRefreshVersion, onChanged: revisionId => changed('point', revisionId)},
    binding: {...commonContext, revisionId: data.bindingRevisionId,
      refreshVersion: data.bindingRefreshVersion, onChanged: revisionId => changed('binding', revisionId)},
    onPendingChange: engineeringPendingChanged,
    editingNotice: data.sealedRevisionId ? '当前修订已发布，未提交的编辑已保留。请取消当前编辑，再从已发布版本创建新草稿。' : ''});
  window.PowerCommChannelUI?.updateAlarms?.({...commonContext, revisionId: data.alarmRevisionId,
    refreshVersion: data.alarmRefreshVersion, visible: data.view === "alarms",
    onPendingChange: pending => engineeringPendingChanged(pending, "alarms"), onChanged: revisionId => changed("alarm", revisionId)});
  window.PowerCommChannelUI?.updateForwarding?.({...commonContext, actorUserId: state.session?.user?.userId, revisionId: data.forwardingRevisionId,
    refreshVersion: data.forwardingRefreshVersion, visible: data.view === "forwarding",
    onPendingChange: pending => engineeringPendingChanged(pending, "forwarding"), onChanged: revisionId => changed("forwarding", revisionId)});
  window.PowerCommChannelUI?.updateControl?.({...commonContext, actorUserId: state.session?.user?.userId, revisionId:data.controlRevisionId,
    refreshVersion:data.controlRefreshVersion, visible:data.view==="control", onPendingChange:pending=>engineeringPendingChanged(pending,"control"),onChanged:revisionId=>changed("control",revisionId)});
  window.PowerCommChannelUI?.updateEquipment?.({...commonContext, actorUserId: state.session?.user?.userId, revisionId: data.equipmentRevisionId,
    openReference:data.openReference,refreshVersion: data.equipmentRefreshVersion, visible: !data.browsingPublished&&data.view === "equipment"&&window.location.pathname==='/engineering',
    onPendingChange: pending => engineeringPendingChanged(pending, "equipment"), onChanged: revisionId => changed("equipment", revisionId)});
  window.PowerCommChannelUI?.updateIdentity?.({projectId, csrfToken: state.csrfToken, epoch: state.epoch, actorId: state.session?.user?.userId, activeRevisionId: selectedProject?.activeRevisionId,
    visible: window.location.pathname === "/engineering" && data.view === "users", onSessionExpired: () => {if (current()) expireSession();},
    onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
  window.PowerCommChannelUI?.updateEquipmentPlacement?.({...commonContext,project:selectedProject,revisionId:data.screenRevisionId,readOnly:data.browsingPublished,canStartEditing:!!canEditProject,
    pending:!!data.pendingSources.placement,openReference:data.openReference,visible:data.view==='placement'&&window.location.pathname==='/engineering',locked:flowLocked||data.creatingDraft||data.discoveringDrafts||Object.entries(data.pendingSources).some(([key,value])=>key!=='placement'&&value),
    onStartEditing:()=>{data.targetView='placement';void startSimpleEditing();},onReturn:()=>{if(!data.pendingEdits&&!simpleFlowLocked())returnToAuxiliaryDevice(data.openReference);},
    onPendingChange:pending=>{if(current())engineeringPendingChanged(pending,'placement');},onSaved:()=>{if(current()){draftChanged('screen',data.screenRevisionId);renderEngineering();}}});
  window.PowerCommChannelUI?.updateScreens?.({...commonContext, revisionId: data.screenRevisionId,
    refreshVersion: data.screenRefreshVersion, visible: data.view === "screens",
    onPendingChange: pending => engineeringPendingChanged(pending, "screens"), onChanged: (revisionId, options) => changed("screen", revisionId, options)});
  document.querySelector("#draft-prepare-check").disabled =
    !canCreate || data.loadingDraftArtifact || data.savingDraftArtifact;
  document.querySelector("#draft-prepare-save").disabled =
    !canCreate || !data.draftArtifact || (data.draftArtifact.artifactCurrent && !data.runtimeModelFile)
    || data.savingDraftArtifact;
  document.querySelector("#draft-prepare-save").textContent = data.runtimeModelFile ? "校验并保存高级工件" : "生成节点工件";
  document.querySelector("#draft-runtime-model").disabled = !canCreate || data.savingDraftArtifact;
  document.querySelector("#draft-runtime-model-clear").disabled = !data.runtimeModelFile || data.savingDraftArtifact;
  document.querySelector("#draft-runtime-model-summary").textContent = data.runtimeModelFile
    ? `${data.runtimeModelFile.name} · ${data.runtimeModelFile.size} 字节；工程 ${data.selectedProjectId} / 草稿 ${document.querySelector("#publication-create-revision").value.trim() || "待填写"} / 节点 ${document.querySelector("#publication-create-node").value.trim() || "待填写"}。保存将替换该节点完整工件，请核对所有通道与点位。`
    : "未选择文件，使用普通 IEC104 工件生成。";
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
  dispatchButton.disabled ||= data.pendingEdits || simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts
    || Boolean(data.flow.task && data.flow.task.publicationId === data.publication?.publicationId);
  dispatchButton.textContent = data.dispatchingPublication ? "正在受理…"
    : data.publication?.status === "actual_unknown" ? "核查节点实际配置" : "确认派发此任务";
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
  renderSimpleEngineering();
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
      document.querySelector("#draft-prepare-revision-version").value = "";
      document.querySelector("#draft-prepare-artifact-version").value = "";
      document.querySelector("#publication-create-source-version").value = "";
      document.querySelector("#publication-create-artifact-version").value = "";
    }
    data.message = data.openReference?.projectId&&!projects.some(item=>item.projectId===data.selectedProjectId)?"当前授权目录未包含目标工程；请加载更多工程或重新核对访问权限。":projects.length ? "" : "当前没有可读取的工程";
    const selected = projects.find(project => project.projectId === data.selectedProjectId);
    if (data.browsingPublished && selected && !selected.activeRevisionId) {
      data.browsingPublished = false;data.view = 'setup';
    }
  } catch (_) {
    if (epoch === state.epoch) data.message = "无法连接工程目录，请重试";
  } finally {
    if (epoch === state.epoch) {
      data.loadingProjects = false;
      renderEngineering();
      if (!append && !data.channelRevisionId && !data.pendingEdits && !simpleFlowLocked(data))
        void discoverEngineeringDrafts();
    }
  }
}


async function loadPublicationTask() {
  const data = state.engineering;
  const legacyTask = data.flow.legacyAwaiting ? data.flow.task : null;
  const publicationId = legacyTask?.publicationId || document.querySelector("#publication-task-id").value.trim();
  const projectId = data.selectedProjectId;
  if (!projectId || data.loadingPublication) return;
  if (legacyTask && legacyTask.projectId !== projectId) return;
  if (legacyTask) document.querySelector("#publication-task-id").value = publicationId;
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
  document.querySelector("#draft-runtime-model").value = "";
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
  if (!selected || data.creatingDraft || data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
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
    if (data.pendingEdits) {
      data.draftCreateMessage = `草稿 ${revisionId} 已创建；当前编辑已保留，请保存或取消后按 ID 核验以切换。`;
      void loadProjects(false);
      return;
    }
    document.querySelector("#publication-create-revision").value = revisionId;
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
  const revisionId = document.querySelector("#draft-create-id").value.trim();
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
    document.querySelector("#publication-create-revision").value = revisionId;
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

function draftChanged(source, revisionId) {
  const data = state.engineering;
  if (!data.savedChangeKinds.includes(source)) data.savedChangeKinds.push(source);
  data.editingMessage = "修改已保存，发布后生效。";
  if (data.flow.review) cancelSimpleReview(false);
  for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
    if (editor === source) continue;
    data[`${editor}RevisionId`] = revisionId;
    data[`${editor}RefreshVersion`]++;
  }
  document.querySelector("#publication-create-revision").value = revisionId;
  clearPublicationSource();
}

function channelDraftChanged(revisionId) { draftChanged("channel", revisionId); }
function pointDraftChanged(revisionId) { draftChanged("point", revisionId); }
function bindingDraftChanged(revisionId) { draftChanged("binding", revisionId); }

async function loadDraftArtifactVersions() {
  const data = state.engineering;
  const projectId = data.selectedProjectId;
  const revisionId = document.querySelector("#publication-create-revision").value.trim();
  const nodeId = document.querySelector("#publication-create-node").value.trim();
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
    clearRuntimeModelFile();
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
  if (data.pendingEdits || simpleFlowLocked(data) || data.discoveringDrafts) return;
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
  document.querySelector("#publication-task-id").value = task.publicationId;
  rememberSimplePublication(task);
}

function simpleFlowLocked(data = state.engineering) {
  return ["preparing", "review", "submitting", "publishing", "waiting", "unknown"].includes(data.flow.phase);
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
  if (!window.PowerCommChannelUI?.createEngineeringWorkflow) return null;
  return window.PowerCommChannelUI.createEngineeringWorkflow({projectId, csrfToken: state.csrfToken,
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
  for (const editor of ["channel", "point", "binding", "screen", "alarm", "equipment", "forwarding", "control"]) {
    data[`${editor}RevisionId`] = draft.revisionId;
    data[`${editor}RefreshVersion`]++;
  }
  document.querySelector("#publication-create-revision").value = draft.revisionId;
  document.querySelector("#draft-create-id").value = draft.revisionId;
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
      if (serial === data.draftDiscoverySerial && draft.basedOnRevisionId === page.activeRevisionId)
        adoptEngineeringDraft(draft);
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

async function selectEngineeringDraft(draft) {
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
    data.view = data.targetView||"acquisition";
  } catch (error) {if (data === state.engineering) flowFailure(error, "编辑版本核验失败。");}
  finally {if (data === state.engineering) {data.creatingDraft = false; renderEngineering();}}
}

async function startSimpleEditing() {
  const data = state.engineering;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data)) return;
  data.browsingPublished = false; data.editingRequested = true;
  if (data.channelRevisionId) {data.view = data.targetView||'acquisition';renderEngineering();return;}
  data.view = 'acquisition';
  await discoverEngineeringDrafts();
  if (data !== state.engineering) return;
  if (data.channelRevisionId) {data.view = data.targetView||"acquisition"; renderEngineering(); return;}
  if (!data.draftsLoaded) return;
  if (data.draftCandidates.length || data.draftNext) {renderEngineering(); return;}
  const client = simpleClient(); if (!client) return;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  data.creatingDraft = true; data.editingMessage = "正在准备编辑版本…"; renderEngineering();
  try {
    const draft = await client.createDraft(project);
    adoptEngineeringDraft(draft);
    data.view = data.targetView||"acquisition";
    data.draftsLoaded = false;
    void loadProjects(false);
  } catch (error) {
    if (data === state.engineering && flowFailure(error, "编辑版本准备失败。")) {
      if (error.revisionId) document.querySelector("#draft-create-id").value = error.revisionId;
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
  if (["submitting", "publishing", "waiting", "unknown"].includes(data.flow.phase)) {
    if (returnToEditing) {data.view = "acquisition"; renderEngineering();}
    return;
  }
  stopSimplePolling();
  data.flow.generation++;
  data.flow.review = null; data.flow.client = null;
  data.flow.phase = "idle"; data.flow.message = "";
  if (returnToEditing) data.view = "acquisition";
  renderEngineering();
}

function rememberSimplePublication(task) {
  const userId = state.session?.user?.userId;
  if (!userId) return;
  try {window.sessionStorage?.setItem(`powercomm-publication:${userId}:${task.projectId}`,
    JSON.stringify({publicationId: task.publicationId, revisionId: task.revisionId, nodeId: task.nodeId}));} catch (_) {}
}

async function restoreSimplePublication() {
  const data = state.engineering;
  if (data.flow.task || data.flow.phase !== "idle" || !data.selectedProjectId || !state.session?.user?.userId) return;
  let task;
  try {task = JSON.parse(window.sessionStorage?.getItem(`powercomm-publication:${state.session.user.userId}:${data.selectedProjectId}`) || "null");} catch (_) {return;}
  if (!task || ![task.publicationId, task.revisionId, task.nodeId].every(id => typeof id === "string" && pointIdPattern.test(id))
      || (data.channelRevisionId && task.revisionId !== data.channelRevisionId)) return;
  const client = simpleClient(); if (!client) return;
  const generation = data.flow.generation;
  try {
    const verified = await client.query(task);
    if (data !== state.engineering || generation !== data.flow.generation || data.flow.phase !== "idle"
        || data.flow.task || data.creatingDraft || (data.channelRevisionId && verified.revisionId !== data.channelRevisionId)) return;
    data.flow.client = client; applySimpleTask(verified);
  } catch (error) {if (error.status === 401) expireSession();}
}

async function prepareSimplePublication() {
  const data = state.engineering;
  const flow = data.flow;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || !data.channelRevisionId
      || legacyPublicationBusy(data)
      || ["preparing", "submitting", "publishing"].includes(flow.phase)) return;
  if (flow.phase === "unknown") {void reconcileSimplePublication(); return;}
  stopSimplePolling();
  const generation = ++flow.generation;
  const revisionId = data.channelRevisionId;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  flow.phase = "preparing"; flow.review = null; flow.task = null; flow.polls = 0;
  flow.message = "正在读取发布目标…";
  const client = simpleClient(message => {flow.message = message; renderEngineering();}, generation);
  if (!client) {flow.phase = "error"; flow.message = "发布组件尚未加载，请刷新页面。"; renderEngineering(); return;}
  flow.client = client; renderEngineering();
  try {
    const target = await client.targets(revisionId);
    if (data !== state.engineering || flow.generation !== generation || data.channelRevisionId !== revisionId) return;
    flow.nodes = target.nodes;
    if (!target.channels.length) throw Error("尚未生成采集运行配置。请返回工程资料，补齐采集节点、装置连接和地址映射，再检查并生成。");
    if (!target.nodes.length) throw Error("请先为采集设备指定负责节点，并保存配置。");
    if (!target.nodes.includes(flow.nodeId)) flow.nodeId = target.nodes.length === 1 ? target.nodes[0] : "";
    if (!flow.nodeId) {flow.phase = "choose"; flow.message = "请选择一个发布目标节点，再检查配置。"; renderEngineering(); return;}
    document.querySelector("#publication-create-node").value = flow.nodeId;
    let runtimeModelBase64;
    if (data.runtimeModelFile) {
      const file = data.runtimeModelFile;
      if (!file.size || file.size > 8 * 1024 * 1024) throw Error("请选择非空且不超过8 MiB的完整运行模型。");
      const bytes = new Uint8Array(await file.arrayBuffer());
      if (file !== data.runtimeModelFile || flow.generation !== generation) return;
      let binary = "";
      for (let offset = 0; offset < bytes.length; offset += 16384) binary += String.fromCharCode(...bytes.subarray(offset, offset + 16384));
      runtimeModelBase64 = btoa(binary);
    }
    const review = await client.prepare({revisionId, nodeId: flow.nodeId, channels: target.channels,
      revisionRowVersion: target.revisionRowVersion, projectStatus: project.status,
      expectedActiveRevisionId: project.activeRevisionId ?? null, runtimeModelBase64});
    if (flow.generation !== generation) return;
    flow.review = review; flow.task = review.task; flow.phase = "review";
    data.publication = review.task;
    document.querySelector("#publication-task-id").value = review.task.publicationId;
    document.querySelector("#publication-create-id").value = review.task.publicationId;
    document.querySelector("#publication-create-source-version").value = review.revisionRowVersion;
    document.querySelector("#publication-create-artifact-version").value = review.artifactRowVersion;
    rememberSimplePublication(review.task);
    renderEngineering();
  } catch (error) {
    if (data === state.engineering && flow.generation === generation && flowFailure(error, "检查失败，请修正配置后再检查。")) {
      flow.phase = "error"; flow.message = error.message || "检查失败，请重新核验。";
      if (error.task) {
        flow.phase = "waiting";
        flow.task = error.task; rememberSimplePublication({...error.task, projectId: data.selectedProjectId});
        document.querySelector("#publication-task-id").value = error.task.publicationId;
      }
      renderEngineering();
    }
  }
}

async function confirmSimplePublication() {
  const data = state.engineering;
  const flow = data.flow;
  if (flow.phase !== "review" || !flow.review || data.pendingEdits || flow.review.task.revisionId !== data.channelRevisionId) return;
  const review = flow.review;
  flow.phase = "submitting"; flow.message = "正在受理发布…"; renderEngineering();
  try {
    await flow.client.dispatch(review);
    if (data !== state.engineering) return;
    flow.phase = "publishing"; flow.message = "发布已受理，正在等待节点回执…";
  } catch (error) {
    if (data !== state.engineering || !flowFailure(error, "下发结果待核验。")) return;
    flow.phase = "publishing"; flow.message = "下发结果待核验，正在查询原任务；不会重复下发。";
  }
  flow.review = null; renderEngineering();
  await pollSimplePublication();
}

function applySimpleTask(task) {
  const data = state.engineering;
  const flow = data.flow;
  flow.task = task; data.publication = task;
  document.querySelector("#publication-task-id").value = task.publicationId;
  flow.message = task.status === "completed" ? "发布完成，节点已确认此版本。"
    : task.status === "actual_unknown" ? "节点实际配置待核验，请执行只读核查；系统不会重新下发。"
      : task.status === "pending_authorization" ? "任务尚未下发，请重新检查配置后确认发布。"
        : `发布状态：${publicationStatusNames[task.status] || task.status}`;
  if (task.status === "completed") {
    flow.phase = "completed";
    if (task.revisionId === data.channelRevisionId) {data.sealedRevisionId = task.revisionId; retirePublishedDraft();}
    data.editingMessage = flow.message;
    void loadProjects(false);
  } else if (task.status === "actual_unknown") flow.phase = "unknown";
  else if (["failed", "rejected", "expired"].includes(task.status)) flow.phase = "error";
  else if (task.status === "pending_authorization") flow.phase = "idle";
  else flow.phase = "publishing";
  renderEngineering();
}

async function pollSimplePublication() {
  const data = state.engineering;
  const flow = data.flow;
  const generation = flow.generation;
  if (!flow.task || !flow.client || flow.pollTimer !== null || flow.querying) return;
  flow.querying = true;
  const task = flow.task;
  try {
    const current = await flow.client.query(task);
    if (data !== state.engineering || generation !== flow.generation) return;
    applySimpleTask(current);
    if (flow.phase === "publishing" && window.location.pathname === "/engineering") {
      if (++flow.polls >= 120) {flow.phase = "waiting"; flow.message = "任务仍在处理中，点击查询进度继续核验。"; renderEngineering(); return;}
      flow.pollTimer = window.setTimeout(() => {flow.pollTimer = null; void pollSimplePublication();}, 1000);
    }
  } catch (error) {
    if (data === state.engineering && generation === flow.generation && flowFailure(error, "发布状态读取失败。")) {
      flow.phase = "waiting"; flow.message = "发布状态待核验，点击查询进度继续；不会重复下发。";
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
  const data = state.engineering;
  const flow = data.flow;
  const project = data.projects.find(item => item.projectId === data.selectedProjectId);
  const locked = simpleFlowLocked(data) || data.creatingDraft || data.discoveringDrafts;
  const start = document.querySelector("#engineering-start-edit");
  start.hidden = (!!data.channelRevisionId && !data.browsingPublished) || !project;
  start.disabled = !!data.pendingEdits || locked || !["active", "pending_activation"].includes(project?.status);
  start.textContent = data.channelRevisionId ? "继续编辑" : data.draftCandidates.length || data.draftNext ? "选择编辑版本" : "开始编辑";
  document.querySelector('#engineering-open-publication').hidden = data.browsingPublished;
  document.querySelector('#engineering-draft-selector').hidden = data.browsingPublished;
  document.querySelector("#engineering-open-publication").disabled = !data.channelRevisionId || data.pendingEdits || locked || legacyPublicationBusy(data);
  document.querySelector("#engineering-back-button").disabled = data.pendingEdits || locked;
  document.querySelector("#engineering-project-stage").textContent = data.pendingEdits ? "正在编辑"
    : flow.phase === "preparing" ? "检查中" : flow.phase === "review" ? "待确认"
      : ["submitting", "publishing"].includes(flow.phase) ? "发布中"
        : ["waiting", "unknown"].includes(flow.phase) ? "待核验"
          : flow.phase === "error" ? flow.task ? "发布未完成" : "检查未通过"
            : data.channelRevisionId ? "待发布" : project?.activeRevisionId ? "已发布" : "待配置";
  document.querySelector("#engineering-work-status").textContent = data.pendingEdits ? "正在编辑，请保存或取消当前修改。"
    : !data.channelRevisionId && (data.draftCandidates.length || data.draftNext) && ["completed", "idle"].includes(flow.phase)
      ? "已有保存的编辑版本，请选择后继续编辑。"
    : flow.phase !== "idle" && flow.message ? flow.message : data.editingMessage
      || (data.channelRevisionId ? "修改已保存，发布后生效。" : project?.activeRevisionId ? "当前使用已发布配置，点击开始编辑修改。" : "点击开始编辑，系统会准备编辑版本。");
  if (data.browsingPublished && flow.phase === 'idle') {
    document.querySelector('#engineering-project-stage').textContent = '只读浏览';
    document.querySelector('#engineering-work-status').textContent = '正在查看中心已发布配置；修改配置请点击开始编辑。';
  }
  const choices = document.querySelector("#engineering-draft-options");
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
  document.querySelector("#publication-flow-status").textContent = flow.message || "点击检查配置，系统会完成校验与发布准备。";
  const flowStatus = document.querySelector("#publication-flow-status");
  const needsAttention = ["error", "waiting", "unknown"].includes(flow.phase);
  flowStatus.classList.toggle("eg-inline-alert", needsAttention);
  flowStatus.setAttribute("role", needsAttention ? "alert" : "status");
  const target = document.querySelector("#publication-target-select");
  target.replaceChildren();
  if (flow.nodes.length !== 1) {
    const placeholder = document.createElement("option"); placeholder.value = ""; placeholder.textContent = "请选择目标节点"; target.append(placeholder);
  }
  for (const nodeId of flow.nodes) {const option = document.createElement("option"); option.value = nodeId; option.textContent = nodeId; target.append(option);}
  target.value = flow.nodeId;
  target.disabled = locked || flow.nodes.length < 2;
  const prepare = document.querySelector("#publication-flow-prepare");
  prepare.disabled = data.pendingEdits || data.creatingDraft || data.discoveringDrafts || flow.querying
    || ["preparing", "review", "submitting"].includes(flow.phase)
    || (flow.phase === "completed" && !data.channelRevisionId)
    || (!data.channelRevisionId && !flow.task);
  prepare.textContent = flow.phase === "completed" && !data.channelRevisionId ? "发布已完成"
    : flow.phase === "unknown" ? "核查节点状态" : ["publishing", "waiting"].includes(flow.phase) || (flow.task && flow.phase === "error") ? "查询进度" : "检查配置";
  const runtime=document.querySelector('#publication-flow-runtime');
  runtime.hidden=!(flow.phase==='completed'&&flow.task?.status==='completed'&&flow.nodes.length===1&&project?.activeRevisionId===flow.task.revisionId);
  runtime.disabled=data.pendingEdits||locked;
  const review = document.querySelector("#publication-flow-review");
  review.hidden = !flow.review;
  const confirm = document.querySelector("#publication-flow-confirm");
  confirm.hidden = flow.phase !== "review";
  confirm.disabled = flow.phase !== "review" || !flow.review || data.pendingEdits;
  confirm.textContent = flow.review?.activationRequired ? "确认首次启用并发布" : "确认发布";
  document.querySelector("#publication-flow-cancel").disabled = ["preparing", "submitting"].includes(flow.phase);
  if (flow.review) {
    const summary = document.querySelector("#publication-flow-summary"); summary.replaceChildren();
    const add = text => {const paragraph = document.createElement("p"); paragraph.textContent = text; summary.append(paragraph);};
    add(`工程：${project?.name || data.selectedProjectId} · 目标节点：${flow.review.task.nodeId}`);
    if (flow.review.channels.length && flow.review.channels.every(channel => /^(127\.|::1$)/.test(channel.iec104Client?.remoteAddress || ''))) add("隔离模拟评审：全部采集装置使用本机回环地址。现场参数仍需按实际装置核对。");
    add(`发布当前编辑版本的完整节点配置：${flow.review.channels.length} 个通道，其中 ${flow.review.channels.filter(channel => channel.enabled).length} 个配置启用。点表与输入绑定一并发布。`);
    for (const channel of flow.review.channels.slice(0, 8)) {
      const settings = channel.iec104Client;
      add(`${channel.channelId} · ${channel.protocolId} · ${settings ? `${settings.remoteAddress}:${settings.port}` : "高级运行模型"} · ${channel.enabled ? "配置启用" : "配置停用"}`);
    }
    if (flow.review.channels.length > 8) add(`另有 ${flow.review.channels.length - 8} 个通道，发布范围包含该节点全部配置。`);
    if (data.savedChangeKinds.length) add(`本次会话保存：${data.savedChangeKinds.map(kind => ({channel: "采集连接", point: "点表", binding: "输入绑定", screen: "监控画面", alarm: "告警规则", equipment: "站点与设备", forwarding: "转发配置", control: "控制策略"})[kind]).join("、")}。`);
    add(flow.review.activationRequired ? "首次启用：确认后将应用节点配置，可能开始连接已启用设备。" : "连接参数变化可能引起重连。确认后仅派发此任务，不自动重复下发。");
    document.querySelector("#publication-dispatch-button").hidden = true;
  }
  for (const id of engineeringViews)
    document.querySelector(`#engineering-nav-${id}`).disabled = ["preparing", "submitting"].includes(flow.phase)
      || Boolean(data.pendingSources.identity && id !== "users")||Boolean(data.pendingSources.placement&&id!=="placement");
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

function openOpsHistory(reference) {
  state.opsProjectId = reference.projectId;
  state.opsOpenPoint = {...reference, history: true, nonce: ++state.opsOpenNonce};
  state.opsView = "history";
  renderRoute();
}

function selectOpsProject(projectId) {
  if (state.opsProjectId === projectId) return;
  state.opsProjectId = projectId;
  state.opsOpenPoint = null;state.opsReturnReference=null;state.diagnosticsOpenPoint=null;
  renderRoute();
}

function renderOpsViews() {
  const visible = window.location.pathname === "/ops" && !!state.session;
  for (const view of ["screen", "realtime", "history", "alarms", "equipment", "control"])
    document.querySelector(`#ops-tab-${view}`)?.setAttribute("aria-selected", String(state.opsView === view));
  const screen = document.querySelector("#ops-screen-pane");
  const equipment = document.querySelector("#ops-equipment-pane");
  const data = document.querySelector("#ops-data-pane");
  const alarms = document.querySelector("#ops-alarm-tools");
  const advanced = document.querySelector("#ops-point-tools");
  if (screen) screen.hidden = state.opsView !== "screen";
  if (equipment) equipment.hidden = state.opsView !== "equipment";
  const control=document.querySelector("#ops-control-pane");if(control)control.hidden=state.opsView!=="control";
  if (data) {
    data.hidden = !["realtime", "history"].includes(state.opsView);
    data.setAttribute("aria-labelledby", `ops-tab-${state.opsView === "history" ? "history" : "realtime"}`);
  }
  if (alarms) { alarms.hidden = state.opsView !== "alarms"; if (state.opsView === "alarms") alarms.open = true; }
  if (advanced) advanced.hidden = state.opsView !== "realtime";
  if ((!visible || state.opsView !== "realtime") && state.ops.active) stopOpsMonitor();
  window.PowerCommChannelUI?.updateDataBrowser?.({epoch: state.epoch, visible: visible && !data?.hidden,
    mode: state.opsView === "history" ? "history" : "realtime", openPoint: state.opsOpenPoint,
    projectId: state.opsProjectId,onReturn:reference=>returnToAuxiliaryDevice(reference), onProjectChanged: selectOpsProject, onSessionExpired: expireSession});
}


function returnToAuxiliaryDevice(reference=state.opsReturnReference){
  if(!reference?.projectId)return;
  state.opsProjectId=reference.projectId;state.opsReturnReference={...reference,nonce:++state.opsOpenNonce};state.opsView='screen';void navigate('/ops');
}
function openAuxiliaryEngineering(reference={}){
  const data=state.engineering,projectId=reference.projectId||state.opsProjectId;
  if(data.pendingEdits||simpleFlowLocked()||data.creatingDraft||data.discoveringDrafts){data.editingMessage='已有未完成的工程编辑或发布，请先处理当前工作，再打开设备配置。';void navigate('/engineering');return;}
  if(data.selectedProjectId!==projectId){
    if(data.projects.some(project=>project.projectId===projectId)){const select=document.querySelector('#project-select');select.value=projectId;select.dispatchEvent(new Event('change'));}
    else{stopSimplePolling();state.engineering=emptyEngineering();state.engineering.selectedProjectId=projectId;}
  }
  const next=state.engineering;next.openReference=reference.projectId?{...reference,nonce:++state.opsOpenNonce}:null;
  next.targetView=reference.target==='placement'?'placement':reference.target==='equipment'?'equipment':'';
  next.browsingPublished=true;next.editingRequested=false;next.view=next.targetView||'overview';state.opsReturnReference=next.openReference;
  void navigate('/engineering');
}

function renderRoute() {
  if ((state.engineering.pendingSources.identity||state.engineering.pendingSources.placement) && window.location.pathname !== "/engineering") {
    state.engineering.view = state.engineering.pendingSources.identity?"users":"placement";
    window.history.replaceState({}, "", "/engineering");
  }
  if (state.session?.user?.passwordChangeRequired && window.location.pathname !== "/password") {
    navigate("/password", true); return;
  }
  if (window.location.pathname !== "/engineering") window.PowerCommChannelUI?.updateIdentity?.({epoch: state.epoch, projectId: state.engineering.selectedProjectId,
    csrfToken: state.csrfToken, visible: false, onSessionExpired: expireSession, onPendingChange: pending => engineeringPendingChanged(pending, "identity")});
  window.PowerCommChannelUI?.updateIdentityAudit?.({epoch: state.epoch, csrfToken: state.csrfToken, visible: window.location.pathname === "/diagnostics" && !!state.session, onSessionExpired: expireSession});
  window.PowerCommChannelUI?.updatePointDiagnostics?.({epoch: state.epoch, visible: window.location.pathname === "/diagnostics" && !!state.session,openPoint:state.diagnosticsOpenPoint,onReturn:()=>returnToAuxiliaryDevice(state.diagnosticsOpenPoint), onSessionExpired: expireSession});
  renderOpsViews();
  window.PowerCommChannelUI?.updateWorkspaceAlarmReminder?.({epoch:state.epoch,projectId:state.opsProjectId,
    visible:window.location.pathname==='/ops'&&!!state.session,onSessionExpired:expireSession,
    onOpenAlarms:()=>{state.opsView='alarms';renderRoute();}});
  window.PowerCommChannelUI?.updateControlRuntime?.({epoch:state.epoch,visible:window.location.pathname==="/ops"&&!!state.session&&state.opsView==="control",projectId:state.opsProjectId,
    actorUserId:state.session?.user?.userId,csrfToken:state.csrfToken,onProjectChanged:selectOpsProject,onSessionExpired:expireSession});
  window.PowerCommChannelUI?.updateEquipmentRuntime?.({epoch: state.epoch, visible: window.location.pathname === "/ops" && !!state.session && state.opsView === "equipment",
    projectId: state.opsProjectId, onProjectChanged: selectOpsProject, onSessionExpired: expireSession,
    onOpenPoint: reference => {state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference, nonce:++state.opsOpenNonce};state.opsView=reference.history?"history":"realtime";renderRoute();}});
  window.PowerCommChannelUI?.updateAlarmRuntime?.({workspaceReminder:true,onProjectChanged:selectOpsProject,epoch: state.epoch, csrfToken: state.csrfToken, visible: window.location.pathname === "/ops" && !!state.session && state.opsView === "alarms" && !!document.querySelector("#ops-alarm-tools")?.open, projectId:state.opsProjectId, onSessionExpired: expireSession});
  window.PowerCommChannelUI?.updateScreenRuntime?.({epoch: state.epoch, visible: window.location.pathname === "/ops" && !!state.session && state.opsView === "screen", projectId: state.opsProjectId, autoSelectFirst:state.opsAutoSelectScreen, onProjectChanged: selectOpsProject, onSessionExpired: expireSession, onOpenHistory: openOpsHistory,
    openReference:state.opsReturnReference,onOpenPoint: reference => {state.opsReturnReference=reference;state.opsProjectId=reference.projectId;state.opsOpenPoint={...reference,nonce:++state.opsOpenNonce};state.opsView=reference.history?"history":"realtime";renderRoute();},
    onOpenAlarms: () => {state.opsView="alarms";renderRoute();},
    userName:state.session?.user?.displayName||state.session?.user?.username||'',csrfToken:state.csrfToken,
    onOpenOpsView: view=>{if(["realtime","history","alarms","control","equipment"].includes(view)){state.opsView=view;renderRoute();}},
    onOpenDiagnostics:workspaces().some(workspace=>workspace.entryPath==='/diagnostics')?reference=>{state.diagnosticsOpenPoint=reference?.pointId?{...reference,nonce:++state.opsOpenNonce}:null;state.opsReturnReference=state.diagnosticsOpenPoint;void navigate('/diagnostics');}:undefined,
    onOpenWorkspaces:()=>void navigate('/workspaces'),onOpenPassword:()=>void navigate('/password'),onLogout:()=>document.querySelector('#logout-button').click(),
    onOpenEngineering: workspaces().some(workspace=>workspace.entryPath==='/engineering') ? openAuxiliaryEngineering : undefined});
  if (window.location.pathname !== "/ops" && state.ops.active) stopOpsMonitor();
  if (!state.session) {
    if (window.location.pathname !== "/login")
      window.history.replaceState({}, "", "/login");
    showLogin();
    return;
  }

  loginView.hidden = true;
  shellView.hidden = false;
  document.querySelector("#header-session").hidden = false;
  passwordPanel.hidden = window.location.pathname !== "/password";
  const user = state.session.user || {};
  document.querySelector("#session-user-name").textContent = user.displayName || user.username || "用户";
  document.querySelector("#welcome-copy").textContent =
    "选择你要做的工作。";

  const items = workspaces();
  document.querySelector("#home-context-status").textContent = `${items.length} 个工作区`;
  document.querySelector("#home-context").hidden = true;
  document.querySelector("#workspace-note").hidden = true;
  if (window.location.pathname === "/password") {
    document.querySelector("body").setAttribute("data-view", "password");
    document.querySelector("#welcome-copy").textContent = state.session.user?.passwordChangeRequired
      ? "首次登录须先修改初始密码，完成后重新登录。" : "管理你的账户密码。";
    document.querySelector("#password-policy-copy").textContent = `新密码至少 ${minimumPasswordCharacters()} 个字符，服务端拒绝常见弱口令。修改成功后，所有设备上的登录会话都会失效。`;
    for (const id of ["#new-password", "#confirm-password"]) document.querySelector(id).setAttribute("minlength", String(minimumPasswordCharacters()));
    document.querySelector("#back-from-password").hidden = !!state.session.user?.passwordChangeRequired;
    workspaceList.hidden = true;
    emptyWorkspaces.hidden = true;
    workspacePanel.hidden = true;
    document.querySelector("#shell-title").textContent = "账户安全";
    return;
  }
  const active = items.find(item => item.entryPath === window.location.pathname);
  if (active) {
    document.querySelector("body").setAttribute("data-view", "workspace");
    document.querySelector("#welcome-copy").textContent = `当前工作区：${active.name}`;
    workspaceList.hidden = true;
    emptyWorkspaces.hidden = true;
    workspacePanel.hidden = false;
    document.querySelector("#shell-title").textContent = "工作区";
    document.querySelector("#workspace-code").textContent = active.id.toUpperCase();
    document.querySelector("#workspace-title").textContent = active.name;
    const engineering = active.id === "engineering";
    const ops = active.id === "ops";
    const diagnostics = active.id === "diagnostics";
    document.querySelector("#workspace-placeholder").hidden = engineering || ops || diagnostics;
    document.querySelector("#diagnostics-panel").hidden = !diagnostics;
    document.querySelector("#ops-panel").hidden = !ops;
    document.querySelector("#engineering-panel").hidden = !engineering;
    if (engineering) {
      renderEngineering();
      if (!state.engineering.loaded && !state.engineering.loadingProjects)
        void loadProjects(false);
    }
    return;
  }

  if (items.length === 1) {
    navigate(items[0].entryPath, true);
    return;
  }

  if (state.ops.active) stopOpsMonitor();
  if (window.location.pathname !== "/workspaces")
    window.history.replaceState({}, "", "/workspaces");
  workspacePanel.hidden = true;
  document.querySelector("body").setAttribute("data-view", "workspaces");
  document.querySelector("#home-context").hidden = false;
  document.querySelector("#workspace-note").hidden = !items.some(item => item.id === "engineering");
  document.querySelector("#shell-title").textContent = items.length ? "选择工作区" : "工作区入口";
  if (!items.length)
    document.querySelector("#welcome-copy").textContent = "当前账号没有可用工作区。";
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

document.querySelector("#ops-alarm-tools")?.addEventListener("toggle", () => {
  window.PowerCommChannelUI?.updateAlarmRuntime?.({workspaceReminder:true,onProjectChanged:selectOpsProject,epoch: state.epoch, csrfToken: state.csrfToken,
    visible: window.location.pathname === "/ops" && !!state.session && state.opsView === "alarms" && !!document.querySelector("#ops-alarm-tools")?.open, projectId:state.opsProjectId,
    onSessionExpired: expireSession});
});
for (const view of ["screen", "realtime", "history", "alarms", "equipment", "control"]) {
  document.querySelector(`#ops-tab-${view}`)?.addEventListener("click", () => {
    state.opsView = view;
    state.opsOpenPoint = null;
    renderRoute();
  });
  document.querySelector(`#ops-tab-${view}`)?.addEventListener("keydown", event => {
    const views = ["screen", "realtime", "history", "alarms", "equipment", "control"];
    let next;
    if (event.key === "ArrowRight") next = views[(views.indexOf(view) + 1) % views.length];
    if (event.key === "ArrowLeft") next = views[(views.indexOf(view) + views.length - 1) % views.length];
    if (event.key === "Home") next = views[0];
    if (event.key === "End") next = views[views.length - 1];
    if (!next) return;
    event.preventDefault();
    state.opsView = next;
    state.opsOpenPoint = null;
    renderRoute();
    document.querySelector(`#ops-tab-${next}`)?.focus();
  });
}
document.querySelector("#ops-point-tools")?.addEventListener("toggle", () => {
  if (!document.querySelector("#ops-point-tools")?.open && state.ops.active) stopOpsMonitor();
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

document.querySelector('#engineering-nav-setup').addEventListener('click',()=>{
  if(state.engineering.pendingEdits||simpleFlowLocked())return;
  state.engineering.view='setup';renderEngineering();
});
for (const id of engineeringViews) {
  document.querySelector(`#engineering-nav-${id}`).addEventListener("click", () => {
    if(state.engineering.pendingSources.placement&&id!=='placement')return;
    if (id === 'overview') {
      if (state.engineering.pendingEdits || simpleFlowLocked()) return;
      state.engineering.browsingPublished = true;
    }
    if (["preparing", "submitting"].includes(state.engineering.flow.phase)) return;
    if (id !== "publication" && state.engineering.flow.phase === "review") cancelSimpleReview(false);
    if(state.engineering.openReference?.target&&id!==state.engineering.openReference.target){if(['equipment','placement'].includes(id)){state.engineering.targetView=id;state.engineering.openReference={...state.engineering.openReference,target:id};}else{state.engineering.targetView='';state.engineering.openReference=null;}}
    state.engineering.view = id;
    renderEngineering();
  });
}
document.querySelector("#engineering-open-publication").addEventListener("click", () => {
  const data = state.engineering;
  if (data.pendingEdits || data.creatingDraft || data.discoveringDrafts || simpleFlowLocked(data) || legacyPublicationBusy(data)) return;
  state.engineering.view = "publication";
  renderEngineeringView();
  void prepareSimplePublication();
});
document.querySelector("#engineering-start-edit").addEventListener("click", () => {state.engineering.targetView=state.engineering.openReference?.target||'';void startSimpleEditing();});
document.querySelector("#publication-flow-prepare").addEventListener("click", () => {
  const flow = state.engineering.flow;
  if (flow.legacyAwaiting) void loadPublicationTask();
  else if (flow.phase === "unknown") void reconcileSimplePublication();
  else if (["publishing", "waiting"].includes(flow.phase) || (flow.task && flow.phase === "error")) {
    stopSimplePolling(); flow.polls = 0; void pollSimplePublication();
  } else void prepareSimplePublication();
});
document.querySelector('#publication-flow-runtime').addEventListener('click',()=>{
  const data=state.engineering,project=data.projects.find(p=>p.projectId===data.selectedProjectId),flow=data.flow;
  if(data.pendingEdits||flow.phase!=='completed'||flow.task?.status!=='completed'||flow.nodes.length!==1||project?.activeRevisionId!==flow.task.revisionId)return;
  state.opsProjectId=project.projectId;state.opsAutoSelectScreen=true;state.opsView='screen';void navigate('/ops');
});
document.querySelector("#publication-flow-confirm").addEventListener("click", () => void confirmSimplePublication());
document.querySelector("#publication-flow-cancel").addEventListener("click", () => cancelSimpleReview());
document.querySelector("#publication-target-select").addEventListener("change", event => {
  const data = state.engineering;
  if (simpleFlowLocked(data) || !data.flow.nodes.includes(event.currentTarget.value)) return;
  data.flow.nodeId = event.currentTarget.value;
  renderEngineering();
});
document.querySelector("#engineering-draft-close").addEventListener("click", () => {
  document.querySelector("#engineering-draft-selector").open = false;
  document.querySelector("#draft-create-title").focus({preventScroll: true});
});
document.querySelector("#engineering-back-button").addEventListener("click", () => navigate("/workspaces"));
document.querySelector("#project-select").addEventListener("change", event => {
  if (state.engineering.pendingEdits || simpleFlowLocked() || state.engineering.creatingDraft || state.engineering.discoveringDrafts) {event.currentTarget.value = state.engineering.selectedProjectId; return;}
  resetSimpleScope();state.engineering.openReference=null;state.engineering.targetView="";
  state.engineering.selectedProjectId = event.currentTarget.value;
  state.engineering.browsingPublished = true;state.engineering.editingRequested = false;
  state.engineering.view = state.engineering.projects.find(project => project.projectId === event.currentTarget.value)?.activeRevisionId ? 'overview' : 'setup';
  if (state.engineering.view === 'setup') state.engineering.browsingPublished = false;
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
  document.querySelector("#draft-prepare-revision-version").value = "";
  document.querySelector("#draft-prepare-artifact-version").value = "";
  document.querySelector("#publication-create-source-version").value = "";
  document.querySelector("#publication-create-artifact-version").value = "";
  renderEngineering();
  void discoverEngineeringDrafts();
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
document.querySelector("#publication-source-button").addEventListener("click", () =>
  void loadPublicationSource());
document.querySelector("#draft-prepare-check").addEventListener("click", () =>
  void loadDraftArtifactVersions());
document.querySelector("#draft-prepare-save").addEventListener("click", () =>
  void saveDraftArtifact());
document.querySelector("#draft-runtime-model").addEventListener("change", event => {
  const file = event.currentTarget.files?.[0];
  if (file && (!file.size || file.size > 8 * 1024 * 1024)) {
    clearRuntimeModelFile();
    state.engineering.draftArtifactMessage = "请选择非空且不超过 8 MiB 的运行模型 JSON。";
  } else state.engineering.runtimeModelFile = file || null;
  renderEngineering();
});
document.querySelector("#draft-runtime-model-clear").addEventListener("click", () => {
  clearRuntimeModelFile(); renderEngineering();
});
document.querySelector("#publication-create-revision").addEventListener("input", clearPublicationSource);
document.querySelector("#publication-create-node").addEventListener("input", clearPublicationSource);
document.querySelector("#publication-dispatch-button").addEventListener("click", () =>
  void dispatchPublicationTask());
document.querySelector("#load-more-projects").addEventListener("click", () =>
  void loadProjects(Boolean(state.engineering.projectCursor)));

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
  if ([...next.value].length < minimumPasswordCharacters() || next.value === current.value) {
    message.textContent = `新密码至少需要 ${minimumPasswordCharacters()} 个字符，且不能与旧密码相同`;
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
