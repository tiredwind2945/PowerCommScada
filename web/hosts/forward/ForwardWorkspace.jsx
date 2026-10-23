import React, {useCallback} from 'react';
import {ManagementWorkspace} from '../../forward/src/features/management/ManagementWorkspace.jsx';
import './forward.css';

const paths = {home: '/', acquisition: '/acquisition', points: '/points', forwarding: '/forwarding', status: '/communication', logs: '/logs', settings: '/configuration'};
const capabilities = {home: 'localRuntime', acquisition: 'acquisition', points: 'points', forwarding: 'forwarding', status: 'communication', logs: 'localLogs', settings: 'configuration'};
const ignoreSystem = () => {};

export default function ForwardWorkspace({session, context, path = '/', onNavigate, onLogout, onSessionExpired}) {
  const active = Object.keys(paths).find(id => paths[id] === path) || 'home';
  const navigate = useCallback(page => {if (Object.hasOwn(paths, page)) onNavigate(paths[page]);}, [onNavigate]);
  if (!context.modules.includes(capabilities[active])) return <section role="alert"><h1>当前模块不可用</h1><p>当前服务未装配或未授权此模块。</p></section>;
  return <ManagementWorkspace active={active} token={session.token} onNavigate={navigate} onSystem={ignoreSystem}
    onDisconnect={onLogout} onSessionExpired={onSessionExpired} onAuthorizationChanged={context.onAuthorizationChanged} registerNavigationGuard={context.registerNavigationGuard}/>;
}
