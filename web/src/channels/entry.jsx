import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaChannels} from './ScadaChannels.jsx';
import {ScadaPoints} from '../points/ScadaPoints.jsx';
import {ScadaBindings} from '../bindings/ScadaBindings.jsx';
import {ScadaAcquisition} from '../engineering/ScadaAcquisition.jsx';
import '../engineering-review/engineering-review.css';
import '../engineering/scada.css';
export {engineeringIcons as icons} from '../common/engineering-ui.jsx';
export {createEngineeringWorkflow} from '../engineering/workflow.mjs';
let root;
let pointRoot;
let bindingRoot;
let acquisitionRoot;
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
export function reset() {root?.render(null);pointRoot?.render(null);bindingRoot?.render(null);acquisitionRoot?.render(null);}
