import {supportsReports} from '../../features/reports/client.mjs';
import {runtimeEntry} from '../../features/project/runtime-entry.mjs';
import {centralRuntimeCapabilities, centralRuntimeDefault} from '../../features/project/central-runtime-navigation.mjs';

const tabs = ['screen', 'realtime', 'history', 'alarms', 'control', 'equipment', 'reports'];

/** Owns the runtime views and navigation for one mounted SCADA surface. */
export function mountOpsWorkspace({container, views, unifiedNavigation, host, engineering,
  navigate, canNavigate, expireSession, onChange}) {
  // Keep the original tab elements and restore their placement on unmount.
  const opsTabs = container.querySelector('.ops-tabs');
  const opsPanel = container.querySelector('#ops-panel');
  const layout = container.closest?.('.pc-workspace-layout');
  const centralRuntimeSlot = layout?.querySelector('#central-runtime-navigation');
  const realtimeNavigationGroup = centralRuntimeSlot?.querySelector('#realtime-navigation-group');
  const realtimeTabSlot = realtimeNavigationGroup?.querySelector('#realtime-navigation-tab-slot');
  const monitorEntrySlot = layout?.closest('.pc-app-shell')?.querySelector('#auxiliary-monitor-entry-slot');
  const monitorEntry = unifiedNavigation && centralRuntimeSlot && monitorEntrySlot && host.context?.business === 'auxiliary'
    ? opsTabs?.querySelector('#ops-tab-screen') : null;
  const screenPane = container.querySelector('#ops-screen-pane');
  const monitorEntryClasses = ['pc-control', 'pc-control--primary'];
  let realtimeTabs;
  const originalOpsTabOrder = opsTabs ? [...opsTabs.children] : [];
  const centralLabels = {realtime:'实时数据', screen:host.context?.business==='central'?'接线图':'监控画面', history:'历史数据'};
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
  if (monitorEntry) {
    monitorEntry.firstChild.nodeValue = '进入监控';
    monitorEntry.classList.add(...monitorEntryClasses);
    monitorEntry.removeAttribute('role');
    monitorEntry.removeAttribute('aria-selected');
    monitorEntry.hidden = true;
    monitorEntrySlot.append(monitorEntry);
    screenPane.removeAttribute('role');
    screenPane.removeAttribute('aria-labelledby');
  }
  const centralExtraSlot = layout?.querySelector('#central-extra-navigation');
  let centralMoreRuntime;
  if (unifiedNavigation && opsTabs && centralRuntimeSlot) {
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
  const dom = {querySelector: selector => container.querySelector(selector) || opsTabs?.matches(selector) && opsTabs
    || opsTabs?.querySelector(selector) || realtimeTabs?.querySelector(selector) || centralMoreRuntime?.querySelector(selector)
    || (monitorEntry?.matches(selector) ? monitorEntry : null)};
  function restoreOpsNavigation() {
    if (centralRuntimeSlot && opsTabs?.parentNode === centralRuntimeSlot && opsPanel) {
      opsPanel.insertBefore(opsTabs, opsPanel.querySelector('#ops-reports-pane'));
      opsTabs.removeAttribute('aria-orientation');
      opsTabs.setAttribute('aria-label', '运行监控视图');
      if (monitorEntry) {
        monitorEntry.classList.remove(...monitorEntryClasses);
        monitorEntry.setAttribute('role', 'tab');
        monitorEntry.setAttribute('aria-selected', 'false');
        screenPane.setAttribute('role', 'tabpanel');
        screenPane.setAttribute('aria-labelledby', monitorEntry.id);
      }
      for (const [tab, label] of originalOpsTabLabels) tab.firstChild.nodeValue = label;
      for (const tab of originalOpsTabOrder) opsTabs.append(tab);
      realtimeTabs?.remove();
      centralMoreRuntime?.remove();
    }
  }
  let disposed = false;
  let state;
  const listeners = new AbortController();
  const viewModules = {updateReports:'monitoring', updateEquipmentRuntime:'equipment', updateDataBrowser:'monitoring',
    updateAlarmRuntime:'alarms', updateScreenRuntime:'screens', updateControlRuntime:'control',
    updateWorkspaceAlarmReminder:'alarms'};
  const ui = new Proxy(views, {get(target, name) {
    const module = name==='updateScreenRuntime'&&host.context?.business==='auxiliary'?'equipment':viewModules[name];
    if (module && !host.modules.has(module)) return () => {};
    return target[name];
  }});

  function rememberRuntimeSelection() {
    const holder = host.context?.runtimeSelection;
    if (!holder || !host.session?.user?.userId) return;
    holder.current = state.view === 'realtime' ? {
      actorUserId:host.session?.user?.userId, business:host.context?.business,
      projectId:state.projectId, publicationTarget:state.publicationTarget || null,
    } : null;
  }
  function availableRuntimeEntry() {
    return host.hasWorkspace('/ops')
      ? runtimeEntry(host.context?.business, host.modules) : null;
  }
  function openProject(projectId, {realtime = false, overview = false, publicationTarget = null} = {}) {
    const entry = availableRuntimeEntry();
    if (!entry || !projectId) return;
    const view = realtime && host.modules.has('monitoring') ? 'realtime' : entry.view;
    Object.assign(state, {projectId, openPoint:null, returnReference:null, configurationReference:null,
      publicationTarget, autoSelectScreen:view === 'screen', view});
    if (overview) {
      state.overviewRequest++;
      if (view === 'screen' && host.context?.business === 'auxiliary') {
        state.monitor.current = null;
        state.alarmLocation = null;
      }
    }
    if (realtime) {
      state.refreshVersion++;
      state.overviewRequest = 0;
    }
    void navigate('/ops', rememberRuntimeSelection);
  }
  function updateWorkspaceTheme() {
    const specialized = host.context?.business === 'central' && host.path === '/ops' && state.view === 'screen';
    container.toggleAttribute('data-central-specialized', specialized);
  }

  function openPoint(reference) {
    state.projectId = reference.projectId;
    state.openPoint = referenceWithNonce(reference);
    state.view = reference.history ? 'history' : 'realtime';
    onChange();
  }

  function openHistory(reference) {
    openPoint({...reference, history:true});
  }

  function selectProject(projectId) {
    if (state.projectId === projectId) return;
    state.projectId = projectId;
    state.openPoint = null;
    state.returnReference = null;
    onChange();
  }

  function openAlarmRules(projectId) {
    if (!host.hasWorkspace('/ops') || !host.modules.has('alarms')) return;
    if (projectId && projectId !== state.projectId && !engineering.canLeaveAlarmConfiguration()) return;
    const open = () => {
      if (projectId) state.projectId = projectId;
      state.view = 'alarms';
      state.alarmViewRequest = {rules:true};
      onChange();
    };
    if (host.path === '/ops') open(); else navigate('/ops', open);
  }

  function alarmViewActive() {
    return host.path === '/ops' && !!host.session && host.modules.has('alarms') && state.view === 'alarms';
  }

  function syncAlarmNavigation() {
    const rulesSelected = engineering.syncAlarmRulesNavigation();
    dom.querySelector('#ops-tab-alarms').setAttribute('aria-selected', String(alarmViewActive() && !rulesSelected));
  }

  function onAlarmRuleViewChanged(showingRules) {
    if (!alarmViewActive()) return;
    state.showingAlarmRules = showingRules;
    syncAlarmNavigation();
  }

  function renderRoute() {
    if (disposed) return;
    const context = host.context;
    const business = context?.business;
    const visible = host.path === '/ops' && !!host.session;
    const show = view => visible && state.view === view;
    if(!show('screen')) state.alarmLocation=null;
    const dataView = state.view === 'realtime' || state.view === 'history';
    const reports = supportsReports(business) && host.modules.has('monitoring');
    const canConfigure = host.hasWorkspace('/engineering');
    const canDiagnose = host.modules.has('pointDiagnostics');
    const onOpenConfiguration = canConfigure ? () => navigate('/engineering') : undefined;
    const common = {business, epoch:host.epoch, projectId:state.projectId,
      onProjectChanged:selectProject, onSessionExpired:expireSession};
    const account = {actorUserId:host.session?.user?.userId, csrfToken:host.csrfToken};

    if (centralMoreRuntime && visible && ['control','equipment'].includes(state.view)) centralMoreRuntime.open = true;
    for (const [view, id] of [['screen','ops-screen-pane'], ['equipment','ops-equipment-pane'],
      ['control','ops-control-pane'], ['alarms','ops-alarm-tools']]) {
      const pane = dom.querySelector(`#${id}`);
      if (pane) pane.hidden = state.view !== view;
    }
    const dataPane = dom.querySelector('#ops-data-pane');
    if (dataPane) {
      dataPane.hidden = !dataView;
      dataPane.setAttribute('aria-labelledby', `ops-tab-${state.view === 'history' ? 'history' : 'realtime'}`);
    }
    const reportPane = dom.querySelector('#ops-reports-pane');
    if (reportPane) reportPane.hidden = !reports || state.view !== 'reports';
    dom.querySelector('#ops-tab-reports').hidden = !reports;

    ui.updateReports?.({...common, ...account, visible:reports && show('reports')});
    ui.updateDataBrowser?.({...common, ...account, onOpenConfiguration,
      localForward:!!context?.localForward, projectId:context?.localForward ? 'local-project' : state.projectId,
      visible:visible && dataView, mode:state.view === 'history' ? 'history' : 'realtime',
      refreshVersion:state.refreshVersion, overviewRequest:state.overviewRequest, publicationTarget:state.publicationTarget,
      canDiagnose:!context?.localForward && canDiagnose, patrolUdpSimulation:context?.patrolUdpSimulation,
      openPoint:state.openPoint, runtimeReference:state.configurationReference, onReturn:returnToDevice,
      onConfigureRuntime:canConfigure ? engineering.openRuntimeEngineering : undefined});
    ui.updateWorkspaceAlarmReminder?.({epoch:host.epoch, projectId:state.projectId,
      visible, onSessionExpired:expireSession, settingsTarget:dom.querySelector('#ops-alarm-reminder-settings'),
      badgeTarget:dom.querySelector('#ops-alarm-reminder-status')});
    if (business !== 'auxiliary') {
      ui.updateControlRuntime?.({...common, ...account, visible:show('control')});
      ui.updateEquipmentRuntime?.({...common, visible:show('equipment'), onOpenPoint:openPoint});
    }
    ui.updateAlarmRuntime?.({...common, ...account, visible:show('alarms'), workspaceReminder:true, onOpenConfiguration,
      onLocateAlarm:business==='auxiliary' && host.modules.has('equipment') ? (reference,filters)=>{
        if(!alarmViewActive() || reference.projectId!==state.projectId || !engineering.canLeaveAlarmConfiguration()) return;
        state.alarmViewRequest={...state.alarmViewRequest,...filters};
        state.alarmLocation=referenceWithNonce(reference);
        state.view='screen';
        onChange();
      }:undefined,
      onAlarmTab:business==='auxiliary'?tab=>{
        const entry=history.state,route=entry?.auxiliaryRuntimeView;
        if(!alarmViewActive()||route?.view!=='alarms'||route.tab===tab)return;
        history.pushState({...entry,auxiliaryRuntimeView:{...route,tab}},'');
      }:undefined,
      alarmViewRequest:state.alarmViewRequest, onAlarmRuleViewChanged,
      ruleConfiguration:show('alarms')?engineering.alarmConfiguration(state.projectId):null});
    ui.updateScreenRuntime?.({...common, ...account, visible:show('screen'), embeddedShell:true,
      monitorNavigation:business==='auxiliary'?state.monitor:null,
      canEditPlacement:canConfigure&&host.modules.has('configuration')&&host.modules.has('equipment'),
      onCloseAlarmLocation:()=>{
        if(state.view!=='screen'||host.path!=='/ops')return;
        if(history.state?.auxiliaryRuntimeView?.fromAlarm)history.back();
        else {state.view='alarms';onChange();}
      },
      alarmLocation:show('screen')?state.alarmLocation:null,
      onAlarmLocationConsumed:reference=>{if(state.alarmLocation===reference) state.alarmLocation=null;},
      onAppearance:host.onAuxiliaryAppearance, autoSelectFirst:state.autoSelectScreen, openReference:state.returnReference,
      userName:host.session?.user?.displayName || host.session?.user?.username || '',
      onOpenScreenConfiguration:canConfigure && host.modules.has('configuration') && host.modules.has('screens')
        ? () => engineering.selectEngineeringView('screens') : undefined,
      onOpenHistory:openHistory,
      onOpenPoint:reference => {state.returnReference = reference; openPoint(reference);},
      onOpenAlarms:device => {
        state.alarmViewRequest=device?{device,search:device.name}:{rules:false};
        state.view='alarms';onChange();
      },
      onOpenOpsView:view => {
        if (['realtime','history','alarms','reports'].includes(view)) {
          if(view==='alarms') state.alarmViewRequest={rules:false};
          state.view = view; onChange();
        }
      },
      onOpenDiagnostics:canDiagnose ? reference => {
        if (!reference?.pointId) return;
        state.returnReference = reference;
        openPoint({...reference, diagnostics:true, history:false});
      } : undefined,
      onOpenWorkspaces:() => void navigate('/workspaces'), onOpenPassword:() => void navigate('/password'),
      onLogout:host.onLogout, onOpenEngineering:canConfigure ? engineering.openAuxiliaryEngineering : undefined});
    opsPanel.hidden = host.path !== '/ops';
  }

  function returnToDevice(reference = state.returnReference) {
    if (!reference?.projectId) return;
    state.projectId = reference.projectId;
    state.returnReference = referenceWithNonce(reference);
    state.view = 'screen';
    void navigate('/ops');
  }

  function referenceWithNonce(reference) {
    return {...reference, nonce:++state.openNonce};
  }

  function reset({path, session}) {
    suspend();
    const business = host.context?.business;
    const actorUserId = session?.user?.userId;
    const restored = path === '/ops' && business === 'auxiliary' && actorUserId
      ? host.context?.auxiliaryRuntimeView?.restore(actorUserId) : null;
    const view = tabs.includes(restored) ? restored : defaultView() || 'screen';
    state = {view, projectId:'', monitor:{entries:new Map()}, alarmViewRequest:null, showingAlarmRules:false, autoSelectScreen:business === 'central' && view === 'screen',
      openPoint:null, openNonce:0, returnReference:null, configurationReference:null,
      publicationTarget:null, overviewRequest:0, refreshVersion:0};
    const remembered = host.context?.runtimeSelection?.current;
    if (path === '/ops' && host.modules.has('monitoring') && session?.user?.userId
        && remembered?.actorUserId === session.user.userId && remembered.business === business) {
      state.view = 'realtime';
      state.projectId = remembered.projectId || '';
      // Revalidate this navigation hint against the authorized published directory.
      state.publicationTarget = remembered.publicationTarget || null;
    }
  }

  function defaultView() {
    const business = host.context?.business;
    return business === 'central' ? centralRuntimeDefault(host.modules) : runtimeEntry(business, host.modules)?.view;
  }

  function updateCapabilities() {
    const business = host.context?.business;
    const auxiliary = business === 'auxiliary';
    const capabilities = business === 'central' ? centralRuntimeCapabilities : {
      screen:auxiliary ? 'equipment' : 'screens', realtime:'monitoring', history:'history',
      alarms:'alarms', control:'control', equipment:'equipment', ...(supportsReports(business) ? {reports:'monitoring'} : {}),
    };
    const available = Object.keys(capabilities).filter(view =>
      !(auxiliary && (view === 'equipment' || view === 'control')) && host.modules.has(capabilities[view]));
    if (!available.includes(state.view)) state.view = defaultView() || available[0] || 'screen';
    for (const view of tabs)
      dom.querySelector(`#ops-tab-${view}`).hidden = (auxiliary && view === 'history') || !available.includes(view);
    if (monitorEntry && !host.hasWorkspace('/ops')) monitorEntry.hidden = true;
    if (realtimeNavigationGroup) realtimeNavigationGroup.hidden = !host.modules.has('monitoring');
    if (centralMoreRuntime) centralMoreRuntime.hidden = !available.includes('control') && !available.includes('equipment');
    dom.querySelector('.ops-tabs').hidden = available.length < (unifiedNavigation ? 1 : 2);
  }

  function canAccess() {
    return ['monitoring','equipment','screens','alarms','history'].some(name => host.modules.has(name))
      || (host.context?.business !== 'auxiliary' && host.modules.has('control'));
  }

  function prepareRoute() {
    // Auxiliary history opens in the realtime point browser with the exact point reference.
    if (host.context?.business === 'auxiliary' && state.view === 'history') state.view = 'realtime';
    updateWorkspaceTheme();
    if (host.path === '/ops') {
      rememberRuntimeSelection();
      const actorUserId = host.session?.user?.userId;
      if (host.context?.business === 'auxiliary' && actorUserId && host.hasWorkspace('/ops'))
        host.context.auxiliaryRuntimeView?.remember(actorUserId, state.view);
      if(state.alarmLocation && state.view==='screen' && history.state?.auxiliaryRuntimeView?.view==='screen')
        history.replaceState({...history.state,auxiliaryRuntimeView:{...history.state.auxiliaryRuntimeView,fromAlarm:true}},'');
    }
    for (const view of tabs) {
      if (view === 'alarms' || (monitorEntry && view === 'screen')) continue;
      dom.querySelector(`#ops-tab-${view}`)?.setAttribute('aria-selected', String(host.path === '/ops' && !!host.session && state.view === view));
    }
    if (!alarmViewActive()) state.showingAlarmRules = false;
    syncAlarmNavigation();
  }

  function handleNavigation(action) {
    if (!host.hasWorkspace('/ops') || !canNavigate('/ops')) return;
    if (state.view === 'alarms' && action.view !== 'alarms' && !engineering.canLeaveAlarmConfiguration()) return;
    if (action.view) state.view = action.view;
    if (host.path === '/ops') onChange(); else navigate('/ops');
  }

  function suspend() {
    if (state) state.showingAlarmRules = false;
    views.resetOps?.();
  }

  function deactivate() {
    if (disposed) return;
    disposed = true;
    listeners.abort();
    restoreOpsNavigation();
  }

  function dispose() {
    deactivate();
    views.disposeOps?.();
  }

  for (const view of tabs) {
    const tab = dom.querySelector(`#ops-tab-${view}`);
    tab?.addEventListener("click", () => {
      if (tab.hidden || (tab === monitorEntry && !host.hasWorkspace('/ops'))) return;
      if (state.view === 'alarms' && (view !== 'alarms' || state.showingAlarmRules) && !engineering.canLeaveAlarmConfiguration()) return;
      const select = () => {
        if (disposed) return;
        state.view = view;
        state.openPoint = null;
        if (view === 'realtime') state.overviewRequest++;
        if (view === 'alarms') state.alarmViewRequest = {rules:false};
        onChange();
      };
      if (host.path === '/ops') select(); else navigate('/ops', select);
    }, {signal:listeners.signal});
    if (tab === monitorEntry) continue;
    tab?.addEventListener("keydown", event => {
      const order = centralRuntimeSlot ? Object.keys(centralRuntimeCapabilities) : tabs;
      const views = order.filter(id => !(monitorEntry && id === 'screen') && !dom.querySelector(`#ops-tab-${id}`).hidden && (!centralMoreRuntime || centralMoreRuntime.open || !['control','equipment'].includes(id)));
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
    }, {signal:listeners.signal});
  }
  // Same-path navigation does not remount the host router. Reapply the
  // authorized tab and let its ordinary data loaders refresh the contents.
  globalThis.addEventListener('popstate',()=>{
    if(disposed||host.path!=='/ops'||location.pathname!=='/ops'||host.context?.business!=='auxiliary')return;
    const route=history.state?.auxiliaryRuntimeView;
    if(!route||route.actorUserId!==host.session?.user?.userId||!tabs.includes(route.view))return;
    if(!canNavigate('/ops')||!engineering.canLeaveAlarmConfiguration())return;
    state.alarmLocation=null;
    state.openPoint=null;
    if(route.view==='screen'){
      const saved=state.monitor.entries.get(route.position);
      state.monitor.current=saved;
      if(state.view==='screen'&&saved){state.monitor.restore?.(saved);return;}
    }
    if(route.view==='alarms')state.alarmViewRequest={...state.alarmViewRequest,rules:route.tab==='rules',history:route.tab==='history'};
    state.view=route.view;
    updateCapabilities();
    onChange();
  },{signal:listeners.signal});

  function openCentralRuntimeOverview() {
    if (disposed || host.context?.business !== 'central') return;
    if (state.view === 'alarms' && !engineering.canLeaveAlarmConfiguration()) return;
    const view = centralRuntimeDefault(host.modules);
    if (!view) return;
    Object.assign(state, {view, openPoint:null, autoSelectScreen:view === 'screen'});
    onChange();
  }
  globalThis.addEventListener('powercomm:central-runtime-overview', openCentralRuntimeOverview, {signal:listeners.signal});

  return {reset, suspend, deactivate, dispose, prepareRoute, renderRoute, updateCapabilities, handleNavigation, canAccess,
    get view() { return state.view; },
    get showingAlarmRules() { return alarmViewActive() && state.showingAlarmRules; },
    get projectId() { return state.projectId; },
    canOpenProject: () => Boolean(availableRuntimeEntry()), openProject, openAlarmRules, returnToDevice,
    reference: referenceWithNonce,
    onConfigurationReference: reference => { state.configurationReference = reference; },
    onReturnReference: reference => { state.returnReference = reference; },
  };
}
