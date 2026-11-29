import {Reports} from '../../features/reports/Reports.jsx';
import '../../features/common/configuration-navigation.css';
import {PartitionPublicationEditor} from '../../features/publication/PartitionPublicationEditor.jsx';
import {PublicationBatchEditor} from '../../features/publication/PublicationBatchEditor.jsx';
import {EquipmentPlacement} from '../../workspaces/engineering/EquipmentPlacement.jsx';
import {ProjectSetup} from '../../workspaces/engineering/ProjectSetup.jsx';
import {PublishedConfiguration} from '../../workspaces/engineering/PublishedConfiguration.jsx';
import {ControlEditor} from '../../features/control/ControlEditor.jsx';
import {AuxiliaryControlEditor} from '../../features/auxiliary/v2/AuxiliaryControlEditor.jsx';
import {ControlRuntime} from '../../features/control/ControlRuntime.jsx';
import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaChannels} from '../../features/channels/ScadaChannels.jsx';
import {ScadaPoints} from '../../features/points/ScadaPoints.jsx';
import {ScadaBindings} from '../../features/bindings/ScadaBindings.jsx';
import {ScreenEditor} from '../../features/screens/ScreenEditor.jsx';
import {MonitorWorkspace} from '../../workspaces/ops/MonitorWorkspace.jsx';
import {AlarmEditor} from '../../features/alarms/AlarmEditor.jsx';
import {WorkspaceAlarmReminder} from '../../features/alarms/WorkspaceAlarmReminder.jsx';
import {AlarmRuntime} from '../../features/alarms/AlarmRuntime.jsx';
import {RealtimeDataWorkspace} from '../../features/data/RealtimeDataWorkspace.jsx';
import {DataBrowser} from '../../features/data/DataBrowser.jsx';
import {IdentityAdmin, IdentityAuditWorkspace} from '../../features/identity/IdentityAdmin.jsx';
import {AuxiliaryEquipmentWorkspace} from '../../workspaces/engineering/AuxiliaryEquipmentWorkspace.jsx';
import {EquipmentWorkspace} from '../../workspaces/engineering/EquipmentWorkspace.jsx';
import {EquipmentRuntime} from '../../features/equipment/EquipmentRuntime.jsx';
import {ForwardingEditor} from '../../features/forwarding/ForwardingEditor.jsx';
import {ScadaAcquisition} from '../../workspaces/engineering/ScadaAcquisition.jsx';
import {DiagnosticsWorkspace} from '../../features/diagnostics/DiagnosticsWorkspace.jsx';
import '../../workspaces/engineering/engineering.css';
import {engineeringIcons as icons} from '../../shared/ui/engineering-ui.jsx';
import {createEngineeringWorkflow} from '../../features/project/workflow.mjs';
export {icons, createEngineeringWorkflow};

function createViewRoots(container) {
  const roots = new Map();
  let disposed = false;
  let resetting = false;
  function render(id, Component, context, key) {
    if (disposed || resetting) return;
    if (context.visible === false) {
      const previous = roots.get(id);
      if (previous) { previous.unmount(); roots.delete(id); }
      return;
    }
    const element = container.querySelector(`#${id}`);
    if (!element) return;
    let root = roots.get(id);
    if (!root) { root = createRoot(element); roots.set(id, root); }
    root.render(<Component key={key} context={context}/>);
  }
  function reset() {
    const mounted = [...roots.values()];
    roots.clear();
    resetting = true;
    try { for (const root of mounted) root.unmount(); }
    finally { resetting = false; }
  }
  function dispose() { disposed = true; reset(); }
  return {render, reset, dispose};
}

/** Scoped business-view adapters. Identity and routing belong to AppShell. */
export function createScadaViews(container) {
  const {render, reset, dispose} = createViewRoots(container);
  const engineering = createViewRoots(container);
  const ops = createViewRoots(container);
  const renderEngineering = engineering.render;
  const renderOps = ops.render;
  return {icons, createEngineeringWorkflow, reset, dispose,
    resetEngineering: engineering.reset, disposeEngineering: engineering.dispose,
    resetOps: ops.reset, disposeOps: ops.dispose,
    updatePublicationBatch(context) { renderEngineering("publication-batch-root", context.partitioned?PartitionPublicationEditor:PublicationBatchEditor, context, `${context.epoch}:${context.projectId}`); },
    updateEquipmentPlacement(context) { renderEngineering("equipment-placement-root", EquipmentPlacement, context, `${context.epoch}:${context.project?.projectId||""}`); },
    updatePublishedConfiguration(context) { renderEngineering("engineering-published-root", PublishedConfiguration, context, `${context.epoch}:${context.project?.projectId||""}`); },
    updateProjectSetup(context) { renderEngineering("engineering-setup-root", ProjectSetup, context, `${context.epoch}:${context.project?.projectId||""}`); },
    updatePointDiagnostics(context) { render("point-diagnostics-root", DiagnosticsWorkspace, context, context.epoch); },
    updateIdentity(context) { renderEngineering("identity-management-root", IdentityAdmin, context, `${context.epoch}:${context.projectId}`); },
    updateIdentityAudit(context) { render("identity-audit-root", IdentityAuditWorkspace, context, context.epoch); },
    updateForwarding(context) { renderEngineering("forwarding-management-root", ForwardingEditor, context, `${context.epoch}:${context.projectId}:${context.revisionId}`); },
    updateEquipment(context) { renderEngineering("equipment-management-root", context.business==='auxiliary'?AuxiliaryEquipmentWorkspace:EquipmentWorkspace, context, `${context.epoch}:${context.projectId}:${context.revisionId}`); },
    updateEquipmentRuntime(context) { renderOps("equipment-runtime-root", EquipmentRuntime, context, context.epoch); },
    updateReports(context) { renderOps("reports-root", Reports, context, `${context.epoch}:${context.projectId||""}`); },
    updateDataBrowser(context) { renderOps("data-browser-root", context.mode !== 'history' ? RealtimeDataWorkspace : DataBrowser, context, `${context.epoch}:${context.refreshVersion||0}`); },
    updateAlarms(context) { renderEngineering("alarm-management-root", AlarmEditor, context, `${context.epoch}:${context.projectId}:${context.revisionId}`); },
    updateAlarmRuntime(context) {
      const tabsTarget = container.querySelector('#ops-alarm-view-tabs');
      renderOps('alarm-runtime-root', AlarmRuntime, {...context, tabsTarget}, `${context.epoch}:${context.projectId||''}`);
    },
    updateScreens(context) { renderEngineering("screen-management-root", ScreenEditor, {...context,visible:context.visible!==false&&context.business==='central'}, `${context.epoch}:${context.projectId}:${context.revisionId}`); },
    updateScreenRuntime(context) { renderOps("screen-runtime-root", MonitorWorkspace, context, context.epoch); },
    updateAcquisition(context) { renderEngineering("acquisition-management-root", ScadaAcquisition, context, `${context.channel.epoch}:${context.channel.projectId}:${context.channel.revisionId}`); },
    update(context) { renderEngineering("channel-management-root", ScadaChannels, context, `${context.epoch}:${context.projectId}`); },
    updatePoints(context) { renderEngineering("point-management-root", ScadaPoints, context, `${context.epoch}:${context.projectId}`); },
    updateBindings(context) { renderEngineering("binding-management-root", ScadaBindings, context, `${context.epoch}:${context.projectId}`); },
    updateControl(context) {
      const footerActions = container.querySelector('.engineering-project-bar:not([hidden]) #engineering-control-footer-actions');
      renderEngineering("control-management-root", context.business==='auxiliary'?AuxiliaryControlEditor:ControlEditor, {...context, footerActions}, `${context.epoch}:${context.projectId}:${context.revisionId}`);
    },
    updateControlRuntime(context) { renderOps("control-runtime-root", ControlRuntime, context, context.epoch); },
    updateWorkspaceAlarmReminder(context) { renderOps("workspace-alarm-reminder-root", WorkspaceAlarmReminder, context, `${context.epoch}:${context.projectId||""}`); },
  };
}
