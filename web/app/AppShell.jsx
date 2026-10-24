import {subscribeAuthorityInvalidation} from './authority-events.mjs';
import React, {useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {createContextRevalidator, createHostClient, createRequestScope, minimumPasswordCharacters} from './host-client.mjs';
import {createNativeRouter, resolveRoute, workspaceForPath} from './router.mjs';
import './app-shell.css';

const descriptions = {ops: '查看监控画面、设备状态和告警', engineering: '配置采集设备、点表和转发', diagnostics: '检查通信与运行记录', forward: '管理当前节点的采集、转发和运行配置'};

export function LoginForm({bearer = false, busy, message, onSubmit}) {
  const [revealing, setRevealing] = useState(false);
  return <section id="login-view" className="pc-login-layout" aria-labelledby="login-title">
    <div className="pc-login-intro"><p className="pc-eyebrow">POWERCOMM</p><h1>采集、转发与监控<br/>从一个入口开始</h1><p>{bearer ? '连接当前 Forward 节点，配置和运行状态由本地服务提供。' : '使用系统账户进入当前授权的工作区。'}</p></div>
    <div className="pc-login-card"><h2 id="login-title">{bearer ? '连接 Forward' : '登录控制台'}</h2>
      <form id="login-form" onSubmit={event => {event.preventDefault(); const form = event.currentTarget;
        const values = new FormData(form); const secret = String(values.get(bearer ? 'token' : 'password') || '');
        const username = String(values.get('username') || '').trim(); form.elements[bearer ? 'token' : 'password'].value = '';
        onSubmit({username, secret});}}>
        {!bearer && <><label htmlFor="username">用户名</label><input id="username" name="username" autoComplete="username" defaultValue="admin" maxLength={128} required autoFocus disabled={busy}/></>}
        <label htmlFor="password">{bearer ? '管理令牌' : '密码'}</label>
        <div className="pc-password-input"><input id="password" name={bearer ? 'token' : 'password'} type={revealing ? 'text' : 'password'} autoComplete={bearer ? 'off' : 'current-password'} maxLength={1024} required autoFocus={bearer} disabled={busy}/>
          <button id="toggle-password" type="button" aria-label={revealing ? '隐藏密码' : '显示密码'} onClick={() => setRevealing(value => !value)}>{revealing ? '隐藏' : '显示'}</button></div>
        <p id="login-message" role="alert" aria-live="polite">{message}</p>
        <button id="login-button" className="pc-primary" type="submit" disabled={busy}><span>{busy ? '正在验证…' : bearer ? '连接服务' : '进入系统'}</span></button>
      </form>
      {bearer && <p className="pc-help">管理令牌仅保留在本页内存中，刷新或退出后需要重新输入。</p>}
    </div>
  </section>;
}

export function WorkspaceSelector({workspaces, onSelect}) {
  return <section id="shell-view" className="pc-workspace-selector" aria-labelledby="shell-title"><h1 id="shell-title">{workspaces.length ? '选择工作区' : '工作区入口'}</h1>
    <p id="welcome-copy">{workspaces.length ? '选择本次要进入的工作区。' : '当前账号没有可用工作区。'}</p>
    <div id="workspace-list" className="pc-workspace-grid" data-count={workspaces.length}>{workspaces.map(item => <a className="workspace-card pc-workspace-card" key={item.id} href={item.entryPath} onClick={event => {event.preventDefault(); onSelect(item);}}>
      <h2>{item.name}</h2><p>{descriptions[item.id] || '进入授权工作区'}</p><span>进入工作区 →</span></a>)}</div>
    {!workspaces.length && <div id="empty-workspaces" className="pc-empty-state"><h2>暂无可用工作区</h2><p>账户已通过认证，请联系系统管理员分配工作区。</p></div>}
  </section>;
}

export function PasswordForm({session, busy, message, onSubmit, onBack}) {
  const minimum = minimumPasswordCharacters(session);
  const [validation, setValidation] = useState('');
  return <section id="password-panel" className="pc-login-card pc-password-card"><h1>修改密码</h1>
    {session.user?.passwordChangeRequired && <p>请先修改初始密码，再进入工作区。</p>}
    <form id="password-form" onSubmit={event => {event.preventDefault(); const form = event.currentTarget, values = new FormData(form);
      const current = String(values.get('currentPassword') || ''), next = String(values.get('newPassword') || '');
      if (next !== values.get('confirmPassword')) {setValidation('两次输入的新密码不一致'); return;}
      if ([...next].length < minimum || current === next) {setValidation(`新密码至少需要 ${minimum} 个字符，且不能与旧密码相同`); return;}
      setValidation(''); form.reset(); onSubmit(current, next);}}>
      <label htmlFor="current-password">当前密码</label><input id="current-password" name="currentPassword" type="password" autoComplete="current-password" required disabled={busy}/>
      <label htmlFor="new-password">新密码</label><input id="new-password" name="newPassword" type="password" autoComplete="new-password" required disabled={busy}/>
      <label htmlFor="confirm-password">确认新密码</label><input id="confirm-password" name="confirmPassword" type="password" autoComplete="new-password" required disabled={busy}/>
      <p id="password-message" role="alert">{validation || message}</p><button id="save-password-button" className="pc-primary" disabled={busy}>保存新密码</button>
    </form>
    {!session.user?.passwordChangeRequired && <button id="back-from-password" onClick={onBack}>返回工作区</button>}
  </section>;
}

export default function AppShell({registry, transport = globalThis.fetch, browser = window}) {
  const scope = useMemo(createRequestScope, []);
  const client = useMemo(() => createHostClient(registry, {transport, scope}), [registry, transport, scope]);
  const [state, setState] = useState({phase: 'loading', session: null, context: null, host: null, message: '', busy: false});
  const stateRef = useRef(state); stateRef.current = state;
  const [path, setPath] = useState(browser.location.pathname);
  const [selectedWorkspaceId, setSelectedWorkspaceId] = useState(null);
  const [lastWorkspace, setLastWorkspace] = useState(null);
  const [contextNotice, setContextNotice] = useState('');
  const [authorityPaused,setAuthorityPaused]=useState(false);
  const revalidator = useRef(null);
  const guards = useRef(new Set()), router = useRef(null);
  const canNavigate = useCallback(to => [...guards.current].every(guard => guard(to) !== false), []);
  const registerNavigationGuard = useCallback(guard => {guards.current.add(guard); return () => guards.current.delete(guard);}, []);
  useEffect(() => {
    const instance = createNativeRouter({browser, canNavigate, onChange: setPath}); router.current = instance;
    return () => {instance.close(); router.current = null;};
  }, [browser, canNavigate]);
  const expire = useCallback((message = '登录已失效，请重新登录。') => {
    scope.advance(); guards.current.clear(); setSelectedWorkspaceId(null); setLastWorkspace(null);
    setContextNotice(''); setAuthorityPaused(false);
    setState(current => ({...current, phase: 'ready', session: null, context: null, message: typeof message === 'string' ? message : '登录已失效，请重新登录。', busy: false}));
    router.current?.navigate('/login', {replace: true, force: true});
  }, [scope]);

  useEffect(()=>subscribeAuthorityInvalidation(()=>{if(registry.authKind!=='sessionCookie')return;scope.advance();guards.current.clear();setAuthorityPaused(true);setContextNotice('工程安全范围已变化，旧数据已清除。重新核验后继续。');}),[registry.authKind,scope]);

  useEffect(() => {
    const generation = scope.advance();
    async function boot() {
      try {
        const host = await client.discover();
        if (registry.authKind === 'bearerToken') {setState({phase: 'ready', host, session: null, context: null, message: '', busy: false}); return;}
        let session;
        try {session = await client.restore();} catch (error) {
          if (error.status !== 401) throw error;
          setState({phase: 'ready', host, session: null, context: null, message: '', busy: false}); return;
        }
        const context = await client.context(session);
        if (scope.current(generation)) setState({phase: 'ready', host, session, context, message: '', busy: false});
      } catch (error) {
        if (scope.current(generation)) setState({phase: 'error', session: null, context: null, host: null, message: error.message || '无法读取服务宿主。', busy: false});
      }
    }
    boot(); return () => scope.close();
  }, [client, registry.authKind, scope]);

  useEffect(() => {
    if (!state.session || !state.context) return undefined;
    const active = createContextRevalidator({client, scope, getSession: () => stateRef.current.session,
      getContext: () => stateRef.current.context, onUnauthorized: expire,
      onError: () => setContextNotice('暂时无法重新核验工作区权限；所有操作仍由服务端逐次检查。'),
      onChange: async context => {
        const session = registry.authKind === 'sessionCookie' ? await client.restore() : stateRef.current.session;
        scope.advance(); guards.current.clear(); setSelectedWorkspaceId(null); setLastWorkspace(null);
        setState(current => ({...current, session, context}));
        setContextNotice('授权上下文已变化，请重新选择当前可用工作区。');
        router.current?.navigate('/workspaces', {replace: true, force: true});
      }});
    revalidator.current = active;
    const refresh = () => active.refresh();
    const timer = browser.setInterval(refresh, 30000); browser.addEventListener('focus', refresh);
    return () => {active.close(); revalidator.current = null; browser.clearInterval(timer); browser.removeEventListener('focus', refresh);};
  }, [state.session, state.context, client, scope, browser, registry.authKind, expire]);

  const route = resolveRoute({registry, session: state.session, context: state.context, selectedWorkspaceId, path});
  useEffect(() => {
    if (state.phase !== 'ready') return;
    if (route.path !== path) router.current?.navigate(route.path, {replace: true, force: true});
    if (route.page === 'workspaces') setSelectedWorkspaceId(null);
    if (route.page === 'workspace') setLastWorkspace(route.workspace);
    browser.document.body.dataset.view = route.page === 'workspace' ? route.workspace : route.page;
  }, [state.phase, route.path, route.page, route.workspace, path, browser]);

  const navigate = useCallback(to => {
    if (!registry.documentRoutes.includes(to) || !canNavigate(to)) return false;
    const target = workspaceForPath(stateRef.current.context, registry, to);
    setSelectedWorkspaceId(target?.id || null);
    return router.current?.navigate(to, {force: true});
  }, [registry, canNavigate]);
  const login = async ({username, secret}) => {
    const generation = scope.advance(); setState(current => ({...current, busy: true, message: ''}));
    try {
      const session = registry.authKind === 'bearerToken' ? {token: secret} : await client.login(username, secret);
      const context = await client.context(session);
      if (!scope.current(generation)) return;
      setSelectedWorkspaceId(null); setLastWorkspace(null);
      setState(current => ({...current, session, context, message: '', busy: false}));
      router.current?.navigate('/workspaces', {replace: true, force: true});
    } catch (error) {
      if (scope.current(generation)) setState(current => ({...current, session: null, context: null, busy: false, message: error.message || '无法连接服务。'}));
    }
  };
  const logout = async () => {
    if (!canNavigate('/login')) return;
    const session = stateRef.current.session;
    // Clear local credentials immediately, including when the logout request fails.
    expire('');
    if (registry.authKind === 'sessionCookie') {
      setState(current => ({...current, busy: true}));
      const generation = scope.generation;
      try {await client.logout(session);} catch { /* The local session stays cleared. */ }
      finally {if (scope.current(generation)) setState(current => ({...current, busy: false}));}
    }
  };
  const password = async (currentPassword, newPassword) => {
    const generation = scope.generation; setState(current => ({...current, busy: true, message: ''}));
    try {await client.password(state.session, currentPassword, newPassword); if (scope.current(generation)) expire('密码已修改，请用新密码重新登录。');}
    catch (error) {
      if (!scope.current(generation)) return;
      if (error.status === 401) expire();
      else setState(current => ({...current, busy: false, message: error.message || '修改密码失败。'}));
    }
  };
  const refreshAuthorizationContext = useCallback(() => revalidator.current?.refresh(), []);
  const workspaceContext = useMemo(() => state.context && ({...state.context, requestGeneration: scope.generation, registerNavigationGuard,
    onAuthorizationChanged: refreshAuthorizationContext}), [state.context, scope, registerNavigationGuard, refreshAuthorizationContext]);
  const Workspace = registry.Workspace;
  const navigation = registry.navigation || state.context?.workspaces.map(item => ({id: item.id, label: item.name, path: item.entryPath}));
  const currentWorkspace = state.context?.workspaces.find(item => item.id === route.workspace);
  const contentVisible = route.page === 'workspace';
  const title = registry.productName || 'PowerComm';
  return <div className={`pc-app-shell host-${registry.hostKind === 'forwardLocal' ? 'forward' : 'scada'}`} data-host-kind={registry.hostKind}>
    <header className="pc-brand-bar"><a className="pc-brand" href="/workspaces" onClick={event => {event.preventDefault(); navigate('/workspaces');}}><span className="pc-brand-mark" aria-hidden="true">P</span><strong>{title}</strong><span>采集 · 转发 · 监控</span></a>
      {state.session && <div id="header-session" className="pc-session-tools">{registry.authKind === 'sessionCookie' && <button id="change-password-button" className="pc-account" onClick={() => navigate('/password')} title="修改账户密码"><span id="session-user-name">{state.session.user?.displayName || state.session.user?.username || '用户'}</span><small>修改密码</small></button>}
        <button id="logout-button" onClick={logout}>{registry.authKind === 'bearerToken' ? '断开连接' : '退出登录'}</button></div>}
    </header>
    {state.phase === 'loading' && <main className="pc-bootstrap-state" role="status">正在连接服务…</main>}
    {state.phase === 'error' && <main className="pc-bootstrap-state" role="alert"><h1>无法打开管理界面</h1><p>{state.message}</p><button onClick={() => browser.location.reload()}>重新连接</button></main>}
    {state.phase === 'ready' && <>
      {state.session && contextNotice && <p className="pc-context-notice" role="status">{contextNotice}</p>}
      {route.page === 'login' && <main><LoginForm bearer={registry.authKind === 'bearerToken'} busy={state.busy} message={state.message} onSubmit={login}/></main>}
      {route.page === 'workspaces' && <main><WorkspaceSelector workspaces={state.context?.workspaces || []} onSelect={item => navigate(item.entryPath)}/></main>}
      {route.page === 'password' && <main><PasswordForm session={state.session} busy={state.busy} message={state.message} onSubmit={password} onBack={() => navigate('/workspaces')}/></main>}
      {state.session && state.context && (lastWorkspace || route.workspace) && <div className="pc-workspace-layout" hidden={!contentVisible}>
        <nav className="pc-app-navigation" aria-label={registry.authKind === 'bearerToken' ? '采集转发导航' : '工作区导航'}>
          {state.context.workspaces.length > 1 && <button id="back-to-workspaces" className="pc-workspace-back" onClick={() => navigate('/workspaces')}>← 返回工作区</button>}
          {(navigation || []).filter(item => !item.module || state.context.modules.includes(item.module)).map(item => <a key={item.id} href={item.path} aria-current={path === item.path ? 'page' : undefined} onClick={event => {event.preventDefault(); navigate(item.path);}}>{item.label}</a>)}
        </nav>
        <main className="pc-workspace-main" aria-label={currentWorkspace?.name || '工作区'}>{authorityPaused?<section aria-label="安全范围重新核验"><p role="status">工程安全范围已变化，旧数据已清除。</p><button type="button" onClick={()=>{scope.advance();setAuthorityPaused(false);refreshAuthorizationContext();}}>重新核验并读取</button></section>:<Workspace key={scope.generation} session={state.session} context={workspaceContext} workspace={route.workspace || lastWorkspace} path={path} visible={contentVisible} onNavigate={navigate} onLogout={logout} onSessionExpired={expire} onPassword={() => navigate('/password')}/>}</main>
      </div>}
    </>}
  </div>;
}
