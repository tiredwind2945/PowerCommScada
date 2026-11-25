import {AuxiliaryBusinessFrame} from '../../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import React, {useEffect, useRef, useState, useCallback} from 'react';
import workspaceTemplate from './workspace.html?raw';
import {createScadaViews} from './views.jsx';
import {mountScadaController} from './controller.js';
import {mountOwnedScadaSurface} from './lifecycle.mjs';
import './scada.css';
import {SystemInfoWorkspace} from '../../features/system-info/SystemInfoWorkspace.jsx';

/** The shared shell owns identity and routes; this host owns business views only. */
export default function ScadaWorkspace(props) {
  const [auxiliaryState,setAuxiliaryState] = useState({});
  const [auxiliaryAppearance,setAuxiliaryAppearance] = useState(null);
  const onAuxiliaryAppearance=useCallback(value=>setAuxiliaryAppearance(previous=>JSON.stringify(previous)===JSON.stringify(value)?previous:value),[]);
  const container = useRef(null);
  const controller = useRef(null);
  const pending = useRef(props);
  const systemInfo = props.path === '/system-info';
  pending.current = {...props, onAuxiliaryState:setAuxiliaryState, onAuxiliaryAppearance, visible: props.visible && !systemInfo};
  useEffect(() => mountOwnedScadaSurface({
    host: container.current, template: workspaceTemplate, getProps: () => pending.current,
    createViews: createScadaViews, mountController: mountScadaController,
    onMounted: mounted => { controller.current = mounted; },
    onUnmounted: mounted => { if (controller.current === mounted) controller.current = null; },
  }), []);
  useEffect(() => {
    let active = true;
    queueMicrotask(() => { if (active) controller.current?.update(pending.current); });
    return () => { active = false; };
  }, [props.session, props.context, props.workspace, props.path, props.visible, props.onNavigate, props.onLogout,
      props.onSessionExpired, props.onPassword]);
  const content=<><div ref={container} className="scada-workspace" data-workspace={props.workspace} hidden={systemInfo}/>{systemInfo && props.visible && <SystemInfoWorkspace context={props.context} onSessionExpired={props.onSessionExpired}/>}</>;
  return props.context?.business==='auxiliary'?<AuxiliaryBusinessFrame {...props} state={auxiliaryState} appearance={auxiliaryAppearance} onRuntimeAction={action=>container.current?.querySelector('.aux-prototype-host')?.shadowRoot?.querySelector(`[data-action="${action}"]`)?.click()} onAction={action=>controller.current?.auxiliaryNavigate(action)} onSystemInfo={()=>props.onNavigate('/system-info')}>{content}</AuxiliaryBusinessFrame>:content;
}
