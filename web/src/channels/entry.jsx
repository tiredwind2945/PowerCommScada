import {EquipmentPlacement} from '../engineering/EquipmentPlacement.jsx';
import {ProjectSetup} from '../engineering/ProjectSetup.jsx';
import {PublishedConfiguration} from '../engineering/PublishedConfiguration.jsx';
import {ControlEditor} from '../../features/control/ControlEditor.jsx';
import {ControlRuntime} from '../../features/control/ControlRuntime.jsx';
import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaChannels} from './ScadaChannels.jsx';
import {ScadaPoints} from '../points/ScadaPoints.jsx';
import {ScadaBindings} from '../bindings/ScadaBindings.jsx';
import {ScreenEditor} from '../../features/screens/ScreenEditor.jsx';
import {MonitorRuntime} from '../../features/auxiliary/MonitorRuntime.jsx';
import {AlarmEditor} from '../../features/alarms/AlarmEditor.jsx';
import {WorkspaceAlarmReminder} from '../../features/alarms/WorkspaceAlarmReminder.jsx';
import {AlarmRuntime} from '../../features/alarms/AlarmRuntime.jsx';
import {DataBrowser} from '../../features/data/DataBrowser.jsx';
import {IdentityAdmin, IdentityAuditWorkspace} from '../../features/identity/IdentityAdmin.jsx';
import {EquipmentEditor} from '../../features/equipment/EquipmentEditor.jsx';
import {EquipmentRuntime} from '../../features/equipment/EquipmentRuntime.jsx';
import {ForwardingEditor} from '../../features/forwarding/ForwardingEditor.jsx';
import {ScadaAcquisition} from '../engineering/ScadaAcquisition.jsx';
import {PointDiagnostics} from '../../features/diagnostics/PointDiagnostics.jsx';
import '../engineering-review/engineering-review.css';
import '../engineering/scada.css';
export {engineeringIcons as icons} from '../common/engineering-ui.jsx';
export {createEngineeringWorkflow} from '../engineering/workflow.mjs';
let setupRoot;
let publishedRoot;
let placementRoot;
export function updateEquipmentPlacement(context){
 const element=document.getElementById('equipment-placement-root');if(!element)return;
 placementRoot ||= createRoot(element);placementRoot.render(<EquipmentPlacement key={`${context.epoch}:${context.project?.projectId||''}`} context={context}/>);
}
export function updatePublishedConfiguration(context) {
  const element = document.getElementById('engineering-published-root');
  if (!element) return;
  publishedRoot ||= createRoot(element);
  publishedRoot.render(<PublishedConfiguration key={`${context.epoch}:${context.project?.projectId || ''}`} context={context}/>);
}
export function updateProjectSetup(context) {
  const element=document.getElementById('engineering-setup-root');
  if(!element)return;
  setupRoot ||= createRoot(element);
  setupRoot.render(<ProjectSetup key={`${context.epoch}:${context.project?.projectId||''}`} context={context}/>);
}
let root;
let pointRoot;
let bindingRoot;
let acquisitionRoot;
let screenRoot;
let screenRuntimeRoot;
let alarmRoot;
let alarmRuntimeRoot;
let dataBrowserRoot;
let identityRoot;
let identityAuditRoot;
let pointDiagnosticsRoot;
export function updatePointDiagnostics(context) {
  const element = document.getElementById('point-diagnostics-root');
  if (!element) return;
  pointDiagnosticsRoot ||= createRoot(element);
  pointDiagnosticsRoot.render(<PointDiagnostics key={context.epoch} context={context}/>);
}
export function updateIdentity(context) {
  const element = document.getElementById('identity-management-root');
  if (!element) return;
  identityRoot ||= createRoot(element);
  identityRoot.render(<IdentityAdmin key={`${context.epoch}:${context.projectId}`} context={context}/>);
}
export function updateIdentityAudit(context) {
  const element = document.getElementById('identity-audit-root');
  if (!element) return;
  identityAuditRoot ||= createRoot(element);
  identityAuditRoot.render(<IdentityAuditWorkspace key={context.epoch} context={context}/>);
}
let forwardingRoot;
export function updateForwarding(context) {
  const element = document.getElementById('forwarding-management-root');
  if (!element) return;
  forwardingRoot ||= createRoot(element);
  forwardingRoot.render(<ForwardingEditor key={`${context.epoch}:${context.projectId}:${context.revisionId}`} context={context}/>);
}
let equipmentRoot;
let equipmentRuntimeRoot;
export function updateEquipment(context) {
  const element = document.getElementById('equipment-management-root');
  if (!element) return;
  equipmentRoot ||= createRoot(element);
  equipmentRoot.render(<EquipmentEditor key={`${context.epoch}:${context.projectId}:${context.revisionId}`} context={context}/>);
}
export function updateEquipmentRuntime(context) {
  const element = document.getElementById('equipment-runtime-root');
  if (!element) return;
  equipmentRuntimeRoot ||= createRoot(element);
  equipmentRuntimeRoot.render(<EquipmentRuntime key={context.epoch} context={context}/>);
}
export function updateDataBrowser(context) {
  const element = document.getElementById('data-browser-root');
  if (!element) return;
  dataBrowserRoot ||= createRoot(element);
  dataBrowserRoot.render(<DataBrowser key={context.epoch} context={context}/>);
}
export function updateAlarms(context) {
  const element = document.getElementById('alarm-management-root');
  if (!element) return;
  alarmRoot ||= createRoot(element);
  alarmRoot.render(<AlarmEditor key={`${context.epoch}:${context.projectId}:${context.revisionId}`} context={context}/>);
}
export function updateAlarmRuntime(context) {
  const element = document.getElementById('alarm-runtime-root');
  if (!element) return;
  alarmRuntimeRoot ||= createRoot(element);
  alarmRuntimeRoot.render(<AlarmRuntime key={`${context.epoch}:${context.projectId||''}`} context={context}/>);
}
export function updateScreens(context) {
  const element = document.getElementById('screen-management-root');
  if (!element) return;
  screenRoot ||= createRoot(element);
  screenRoot.render(<ScreenEditor key={`${context.epoch}:${context.projectId}:${context.revisionId}`} context={context}/>);
}
export function updateScreenRuntime(context) {
  const element = document.getElementById('screen-runtime-root');
  if (!element) return;
  screenRuntimeRoot ||= createRoot(element);
  screenRuntimeRoot.render(<MonitorRuntime key={context.epoch} context={context}/>);
}
export function updateAcquisition(context) {
  const element = document.getElementById('acquisition-management-root');
  if (!element) return;
  acquisitionRoot ||= createRoot(element);
  acquisitionRoot.render(<ScadaAcquisition key={`${context.channel.epoch}:${context.channel.projectId}:${context.channel.revisionId}`} context={context}/>);
}
export function update(context) {
  const element = document.getElementById('channel-management-root');
  if (!element) return;
  root ||= createRoot(element);
  root.render(<ScadaChannels key={`${context.epoch}:${context.projectId}`} context={context}/>);
}
export function updatePoints(context) {
  const element = document.getElementById('point-management-root');
  if (!element) return;
  pointRoot ||= createRoot(element);
  pointRoot.render(<ScadaPoints key={`${context.epoch}:${context.projectId}`} context={context}/>);
}
export function updateBindings(context) {
  const element = document.getElementById('binding-management-root');
  if (!element) return;
  bindingRoot ||= createRoot(element);
  bindingRoot.render(<ScadaBindings key={`${context.epoch}:${context.projectId}`} context={context}/>);
}
let controlRoot,controlRuntimeRoot;
export function updateControl(context){const element=document.getElementById("control-management-root");if(!element)return;controlRoot ||= createRoot(element);controlRoot.render(<ControlEditor key={`${context.epoch}:${context.projectId}:${context.revisionId}`} context={context}/>);}
export function updateControlRuntime(context){const element=document.getElementById("control-runtime-root");if(!element)return;controlRuntimeRoot ||= createRoot(element);controlRuntimeRoot.render(<ControlRuntime key={context.epoch} context={context}/>);}
export function reset() {placementRoot?.render(null);publishedRoot?.render(null);setupRoot?.render(null);pointDiagnosticsRoot?.render(null);controlRoot?.render(null);controlRuntimeRoot?.render(null);identityRoot?.render(null);identityAuditRoot?.render(null);root?.render(null);pointRoot?.render(null);bindingRoot?.render(null);acquisitionRoot?.render(null);screenRoot?.render(null);screenRuntimeRoot?.render(null);alarmRoot?.render(null);alarmRuntimeRoot?.render(null);dataBrowserRoot?.render(null);equipmentRoot?.render(null);equipmentRuntimeRoot?.render(null);forwardingRoot?.render(null);}

let workspaceReminderRoot;
export function updateWorkspaceAlarmReminder(context){
 const element=document.getElementById('workspace-alarm-reminder-root');if(!element)return;
 workspaceReminderRoot ||= createRoot(element);
 workspaceReminderRoot.render(<WorkspaceAlarmReminder key={`${context.epoch}:${context.projectId||''}`} context={context}/>);
}
