import {businessModules} from '../../app/business-context.mjs';
import {mountEngineeringWorkspace} from '../../workspaces/engineering/controller.js';
import {mountOpsWorkspace} from '../../workspaces/ops/controller.js';
/** Native SCADA business controller hosted by the shared React AppShell.
 * Authentication, account forms, workspace selection and browser history are not owned here.
 */
export function mountScadaController({container, views, ...initial}) {
  let disposed = false;
  let cleaned = false;
  let currentPath = "/" + (initial.workspace || "ops");
  let callbacks = initial;
  let sessionIdentity;
  let sessionBusiness;
  let activeModules = new Set();

  const unifiedNavigation = ['forward','auxiliary','central'].includes(initial.context?.business);
  const state = {session:null, csrfToken:'', epoch:0};
  const host = {
    get context() { return callbacks.context; },
    get path() { return currentPath; },
    get modules() { return activeModules; },
    get session() { return state.session; },
    get csrfToken() { return state.csrfToken; },
    get epoch() { return state.epoch; },
    get onAuxiliaryAppearance() { return callbacks.onAuxiliaryAppearance; },
    hasWorkspace: path => Array.isArray(callbacks.context?.workspaces)
      && callbacks.context.workspaces.some(workspace => workspace.entryPath === path),
    onAuxiliaryState: frame => callbacks.onAuxiliaryState?.(frame),
    onLogout: () => callbacks.onLogout?.(),
  };
  const ops = mountOpsWorkspace({
    container, views, unifiedNavigation, host, navigate, canNavigate, expireSession, onChange:renderRoute,
    engineering: {
      openRuntimeEngineering: reference => engineering.openRuntimeEngineering(reference),
      openAuxiliaryEngineering: reference => engineering.openAuxiliaryEngineering(reference),
      selectEngineeringView: view => engineering.selectEngineeringView(view),
      syncAlarmRulesNavigation: () => engineering.syncAlarmRulesNavigation(),
      alarmConfiguration: projectId => engineering.alarmConfiguration(projectId),
      canLeaveAlarmConfiguration: () => engineering.canLeaveAlarmConfiguration(),
    },
  });
  const engineering = mountEngineeringWorkspace({container, views, unifiedNavigation, host, navigate, expireSession, runtime:ops,
    onAlarmConfigurationChanged:ops.renderRoute});

  function canNavigate(path, retry) {
    return disposed || engineering.canNavigate(path, retry);
  }
  function expireSession() {
    if (disposed) return;
    ++state.epoch; state.session = null;
    engineering.suspend();
    ops.suspend();
    views.reset();
    callbacks.onSessionExpired?.();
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
  function renderRoute() {
    if (disposed) return;
    ops.prepareRoute();
    engineering.reportAuxiliaryFrame();
    const workspaceAllowed = currentPath === '/engineering' ? activeModules.has('configuration')
      : currentPath === '/ops' ? ops.canAccess()
        : currentPath === '/diagnostics' && activeModules.has('identity');
    engineering.updateVisibility(workspaceAllowed);
    container.querySelector('#scada-capability-unavailable').hidden = workspaceAllowed;
    container.querySelector('#workspace-panel').hidden = !workspaceAllowed;
    if (!workspaceAllowed) return;
    if (activeModules.has('identity'))
      views.updateIdentityAudit?.({epoch:state.epoch, csrfToken:state.csrfToken, visible:false, onSessionExpired:expireSession});
    views.updatePointDiagnostics?.({business:callbacks.context?.business, localForward:!!callbacks.context?.localForward,
      onOpenConfiguration:host.hasWorkspace('/engineering') ? () => navigate('/engineering') : undefined,
      epoch:state.epoch, maintenanceTab:unifiedNavigation ? undefined : callbacks.context?.maintenanceTab,
      onMaintenanceTabChanged:callbacks.context?.onMaintenanceTabChanged, csrfToken:state.csrfToken,
      projectId:ops.projectId || engineering.projectId, canAudit:activeModules.has('identity'),
      visible:currentPath === '/diagnostics' && !!state.session, onSessionExpired:expireSession});
    ops.renderRoute();
    container.querySelector('#diagnostics-panel').hidden = currentPath !== '/diagnostics';
    engineering.renderRoute();
  }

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
      views.reset();
      engineering.reset({startInSetup: nextPath === '/engineering' && ['forward', 'auxiliary', 'central'].includes(next.context?.business)
        && nextModules.has('configuration')});
      ops.reset({path:nextPath, session:next.session});
      ++state.epoch;
      sessionIdentity = identity;
      sessionBusiness = next.context?.business;
    } else if (changedWorkspace || changedModules) {
      views.reset();
      ++state.epoch;
      engineering.suspend();
      ops.suspend();
    }
    state.session = next.session;
    state.csrfToken = typeof next.session?.csrfToken === "string" ? next.session.csrfToken : "";
    currentPath = nextPath;
    engineering.applyNavigation(changedWorkspace);
    ops.updateCapabilities();
    if (unifiedNavigation && nextPath !== '/engineering') engineering.renderEngineeringView();
    renderRoute();
  }
  function deactivate() {
    if (disposed) return;
    disposed = true;
    ++state.epoch;
    engineering.deactivate();
    state.session = null;
    ops.deactivate();
  }
  function dispose() {
    if (cleaned) return;
    cleaned = true;
    deactivate();
    engineering.dispose();
    ops.dispose();
    views.dispose();
  }
  update(initial);
  return {update, canNavigate, deactivate, dispose, auxiliaryNavigate(action = {}) {
    if (disposed || callbacks.context?.business !== 'auxiliary') return;
    if (action.workspace === 'engineering') engineering.handleNavigation(action);
    else if (action.workspace === 'ops') ops.handleNavigation(action);
    else if (action.workspace === 'diagnostics' && host.hasWorkspace('/diagnostics')) navigate('/diagnostics');
  }};
}
