import React, {useEffect, useRef} from 'react';
import workspaceTemplate from './workspace.html?raw';
import {createScadaViews} from '../../src/channels/entry.jsx';
import {mountScadaController} from './controller.js';
import {mountOwnedScadaSurface} from './lifecycle.mjs';
import './scada.css';

/** The shared shell owns identity and routes; this host owns business views only. */
export default function ScadaWorkspace(props) {
  const container = useRef(null);
  const controller = useRef(null);
  const pending = useRef(props);
  pending.current = props;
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
  }, [props.session, props.context, props.workspace, props.visible, props.onNavigate, props.onLogout,
      props.onSessionExpired, props.onPassword]);
  return <div ref={container} className="scada-workspace" data-workspace={props.workspace}/>;
}
