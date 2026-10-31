import React, {useCallback, useEffect, useState} from 'react';
import {ManagementWorkspace} from '../../forward/src/features/management/ManagementWorkspace.jsx';
import './forward.css';

const paths = {home: '/', acquisition: '/acquisition', points: '/points', forwarding: '/forwarding', status: '/communication', logs: '/logs', settings: '/configuration'};
const capabilities = {home: 'localRuntime', acquisition: 'acquisition', points: 'points', forwarding: 'forwarding', status: 'communication', logs: 'localLogs', settings: 'configuration'};
const ignoreSystem = () => {};
// A session may remount after its authorization context changes. Enter the
// shortcut only once per login, never every time the operator returns home.
const enteredSessions = new WeakSet();

export default function ForwardWorkspace({session, context, path = '/', onNavigate, onLogout, onSessionExpired}) {
  const active = Object.keys(paths).find(id => paths[id] === path) || 'home';
  const [initialQuickSetup, setInitialQuickSetup] = useState(false);
  const navigate = useCallback(page => {
    if (!Object.hasOwn(paths, page) || !context.modules.includes(capabilities[page])) return false;
    return onNavigate(paths[page]);
  }, [onNavigate, context.modules]);
  useEffect(() => {
    // AppShell first resolves /workspaces to the sole workspace's entry path.
    // Wait for that real path before making the one-time decision.
    if (!Object.values(paths).includes(path) || enteredSessions.has(session)) return;
    enteredSessions.add(session);
    if (path === '/' && context.modules.includes('configuration') && navigate('settings') !== false) setInitialQuickSetup(true);
  }, [path, session, context.modules, navigate]);
  if (!context.modules.includes(capabilities[active])) return <section role="alert"><h1>当前模块不可用</h1><p>当前服务未装配或未授权此模块。</p></section>;
  return <ManagementWorkspace canConfigure={context.modules.includes('configuration')} active={active} token={session.token} onNavigate={navigate} onSystem={ignoreSystem} initialQuickSetup={initialQuickSetup}
    onDisconnect={onLogout} onSessionExpired={onSessionExpired} onAuthorizationChanged={context.onAuthorizationChanged} registerNavigationGuard={context.registerNavigationGuard}/>;
}
