import {readInstanceState,instanceMessages} from './instance-entry.mjs';
import {StationInitialization} from '../features/project/StationInformation.jsx';
import {subscribeAuthorityInvalidation} from '../shared/lifecycle/authority-events.mjs';
import React, {useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {Broadcast, Database, Fan, Thermometer, WarningCircle, Buildings, ChartLineUp, Desktop, Bell, Lightbulb, List, User, LockKey} from '@phosphor-icons/react';
import {createContextRevalidator, createHostClient, createRequestScope, minimumPasswordCharacters} from './host-client.mjs';
import {createNativeRouter, resolveRoute, workspaceForPath} from './router.mjs';
import {businessNames, businessModules, quickSetupWorkspace} from './business-context.mjs';
import {defaultWorkspace} from './default-entry.mjs';
import {WorkspaceNavigation} from './WorkspaceNavigation.jsx';
import {LocalForwardOperationOverlay} from '../features/project/LocalForwardOperationOverlay.jsx';
import './app-shell.css';
import '../features/common/workspace-ui.css';
import './management-theme.css';
import './central-theme.css';
import './central-navigation.css';
import './central-unified.css';
import '../shared/ui/controls.css';
import './technology-blue-theme.css';
import '../shared/ui/scrollbars.css';

const contextUnavailableNotice = '暂时无法核验工作区权限，系统将自动重试。';

function EntryMark() {
  return <span className="pc-entry-mark" aria-hidden="true"><svg viewBox="0 0 36 36" fill="none"><path d="M7 24.5 14 10l5 10 3.5-7 6.5 11.5" stroke="currentColor" strokeWidth="2.4" strokeLinecap="round" strokeLinejoin="round"/><path d="M9 28h18" stroke="currentColor" strokeWidth="2.4" strokeLinecap="round"/></svg></span>;
}

function EntryGraphic() {
  return <svg className="pc-entry-graphic" viewBox="0 0 620 390" fill="none" aria-hidden="true">
    <defs><linearGradient id="entry-line" x1="80" y1="350" x2="540" y2="30" gradientUnits="userSpaceOnUse"><stop stopColor="#2476C8" stopOpacity=".14"/><stop offset=".55" stopColor="#78C9FF" stopOpacity=".8"/><stop offset="1" stopColor="#C4E9FF" stopOpacity=".15"/></linearGradient></defs>
    <path d="M-30 258 310 50l340 208-340 208L-30 258Z" stroke="#8CCFFF" strokeOpacity=".14"/><path d="M33 258 310 89l277 169-277 169L33 258Z" stroke="#8CCFFF" strokeOpacity=".18"/><path d="m96 258 214-131 214 131-214 131L96 258Z" stroke="#8CCFFF" strokeOpacity=".24"/><path d="m159 258 151-92 151 92-151 92-151-92Z" stroke="#8CCFFF" strokeOpacity=".28"/>
    <path d="m35 258 148-90 127 78 128-78 149 90M183 168V89m127 157v103m128-181V89" stroke="url(#entry-line)" strokeWidth="1.5"/><path d="M310 245v-96m-22-14 22-13 22 13v28l-22 13-22-13v-28Z" stroke="#A9DCFF" strokeOpacity=".8" strokeWidth="1.5"/>
    <g fill="#B5E3FF"><circle cx="183" cy="168" r="4"/><circle cx="438" cy="168" r="4"/><circle cx="310" cy="245" r="5"/><circle cx="310" cy="349" r="3"/><circle cx="35" cy="258" r="3"/><circle cx="587" cy="258" r="3"/></g>
    <g fill="#173E6A" stroke="#85C8FF" strokeOpacity=".7"><rect x="162" y="67" width="42" height="42" rx="8"/><rect x="417" y="67" width="42" height="42" rx="8"/><rect x="288" y="329" width="44" height="44" rx="8"/></g><g stroke="#C1E4FF" strokeWidth="1.5" strokeLinecap="round"><path d="M174 89h18m-9-9v18M429 82h18m-18 7h18m-18 7h18M300 352l6-7 5 5 7-8"/></g>
  </svg>;
}

const loginBusinesses = [
  {id: 'forward', number: '01', name: '采集转发', description: '接入现场设备，管理通道和点表，将数据转发至上级系统。', tags: ['IEC 104 采集', '点表管理', '数据转发']},
  {id: 'auxiliary', number: '02', name: '辅控系统', description: '监视站内辅助设备，查看设备状态、告警与历史趋势。', tags: ['设备总览', '告警管理', '历史趋势']},
  {id: 'central', number: '03', name: '集控系统', description: '配置站点设备与监视画面；多站集中总览仍在规划。', tags: ['站点与设备', '监视画面', '多站总览规划中']},
];

function LoginBusinessScene({kind}) {
  if (kind === 'forward') return <div className="pc-showcase-scene pc-showcase-forward" aria-label="示意场景：IEC 104 数据进入采集点表，再转发给上级系统">
    <div className="pc-showcase-scene-head"><span>IEC 104 数据接入</span><small>数据流转示意</small></div>
    <div className="pc-showcase-flow"><div className="pc-showcase-node pc-showcase-source"><Broadcast/><strong>现场设备</strong><span>IEC 104</span></div><div className="pc-showcase-link"><i/><i/><i/></div><div className="pc-showcase-node pc-showcase-core"><Database/><strong>采集与点表</strong><span>值 · 质量 · 时间</span></div><div className="pc-showcase-link"><i/><i/><i/></div><div className="pc-showcase-node"><Desktop/><strong>上级系统</strong><span>数据转发</span></div></div>
    <div className="pc-showcase-info"><span><i/>通道配置</span><span><i/>点位映射</span><span><i/>通信维护</span></div>
  </div>;
  if (kind === 'auxiliary') return <div className="pc-showcase-scene pc-showcase-auxiliary" aria-label="示意场景：温湿度、照明设备、空调及告警信息集中展示">
    <div className="pc-showcase-scene-head"><span>辅助设备监视</span><small>设备状态示意</small></div>
    <div className="pc-showcase-devices">
      <div className="pc-aux-device"><div className="pc-aux-device-copy"><small>环境监测</small><strong>26.5 <em>℃</em></strong><span>温湿度</span></div><span className="pc-aux-device-icon pc-aux-temperature"><Thermometer aria-hidden="true"/></span></div>
      <div className="pc-aux-device"><div className="pc-aux-device-copy"><small>空调设备</small><strong>空调</strong><span>运行状态</span></div><span className="pc-aux-device-icon"><Fan className="pc-showcase-fan" aria-hidden="true"/></span></div>
      <div className="pc-aux-device"><div className="pc-aux-device-copy"><small>照明设备</small><strong>照明</strong><span>开关状态</span></div><span className="pc-aux-device-icon pc-aux-light"><Lightbulb aria-hidden="true"/></span></div>
    </div>
    <div className="pc-showcase-alert"><WarningCircle/><span>温度上限告警</span><small>示例</small></div>
  </div>;
  return <div className="pc-showcase-scene pc-showcase-central" aria-label="规划场景示意：多个站点汇聚到集中总览，可查看告警与趋势">
    <div className="pc-showcase-scene-head"><span>多站集中监视</span><small>规划场景示意</small></div>
    <div className="pc-central-network">
      <div className="pc-central-stations">
        {['站点 A', '站点 B', '站点 C'].map(site => <div className="pc-central-station-row" key={site}>
          <span className="pc-central-station"><Buildings aria-hidden="true"/><span>{site}<small>站点信息</small></span></span>
          <span className="pc-central-link" aria-hidden="true"><i/><i/></span>
        </div>)}
      </div>
      <div className="pc-central-console">
        <div className="pc-central-console-heading"><span className="pc-central-console-icon"><Desktop aria-hidden="true"/></span><span><strong>集中总览</strong><small>多站信息汇聚</small></span></div>
        <div className="pc-central-widgets">
          <span><Buildings aria-hidden="true"/><b>站点总览</b><small>集中监视</small></span>
          <span><Bell aria-hidden="true"/><b>告警</b><small>统一查看</small></span>
          <span><ChartLineUp aria-hidden="true"/><b>趋势</b><small>变化追踪</small></span>
        </div>
      </div>
    </div>
    <div className="pc-showcase-info"><span><i/>站点汇聚</span><span><i/>状态总览</span><span><i/>趋势查看</span></div>
  </div>;
}

function LoginBusinessOverview({fixedBusiness}) {
  const [activeIndex, setActiveIndex] = useState(0);
  const [reducedMotion, setReducedMotion] = useState(false);
  const active = loginBusinesses.find(item => item.id === fixedBusiness) || loginBusinesses[activeIndex];
  useEffect(() => {
    const media = window.matchMedia('(prefers-reduced-motion: reduce)');
    const update = () => setReducedMotion(media.matches);
    update(); media.addEventListener('change', update);
    return () => media.removeEventListener('change', update);
  }, []);
  useEffect(() => {
    if (reducedMotion || fixedBusiness) return undefined;
    const timer = window.setInterval(() => {
      if (!document.hidden) setActiveIndex(current => (current + 1) % loginBusinesses.length);
    }, 7000);
    return () => window.clearInterval(timer);
  }, [activeIndex, reducedMotion, fixedBusiness]);
  return <section className="pc-login-modules" aria-label="平台业务介绍">
    <div className="pc-showcase-carousel" role="region" aria-roledescription="轮播" aria-label="业务介绍">
      <div className="pc-carousel-topline"><span>BUSINESS OVERVIEW</span><span>{active.number} <i/> 03</span></div>
      <div className="pc-carousel-slide" key={active.id} role="group" aria-roledescription="幻灯片" aria-label={`${active.number} / 03：${active.name}`}>
        <div className="pc-carousel-copy"><span className="pc-carousel-icon"><BusinessIcon kind={active.id}/></span><div className="pc-carousel-copy-content"><h1>{active.name}</h1><p>{active.description}</p><div className="pc-showcase-tags">{active.tags.map(tag => <span key={tag}>{tag}</span>)}</div></div></div>
        <div className="pc-carousel-visual"><LoginBusinessScene kind={active.id}/></div>
      </div>
      {!fixedBusiness && <div className="pc-carousel-steps" aria-label="业务轮播导航">{loginBusinesses.map((item, index) => <button key={item.id} type="button" className="pc-carousel-step" aria-pressed={index === activeIndex} onClick={() => setActiveIndex(index)}><span>{item.number}</span><strong>{item.name}</strong><i aria-hidden="true"/></button>)}</div>}
    </div>
  </section>;
}

export function LoginForm({busy, message, onSubmit, businessSetting}) {
  const fixedBusiness = businessSetting?.state === 'fixed' ? businessSetting.business : null;
  const [revealing, setRevealing] = useState(false);
  if (!businessNames[fixedBusiness]) return <section className="pc-bootstrap-state" role="alert">实例尚未完成安装，请执行安装器。</section>;
  return <section id="login-view" className="pc-login-layout" aria-labelledby="login-title">
    <div className="pc-login-intro">
      {<div className="pc-login-brand"><EntryMark/><span><strong>PowerComm</strong><small>POWER COMMUNICATIONS</small></span></div>}
      <LoginBusinessOverview fixedBusiness={fixedBusiness}/><div className="pc-entry-bottom"><span>POWERCOMM SCADA</span><span>采集 · 转发 · 监控</span></div>
    </div>
    <div className="pc-login-panel"><div className="pc-login-card"><div className="pc-login-heading"><span className="pc-form-eyebrow">POWERCOMM / 统一业务入口</span><h2 id="login-title">登录平台</h2><p>{`登录${businessNames[fixedBusiness]}。`}</p></div>
      <form id="login-form" onSubmit={event => {event.preventDefault(); const form = event.currentTarget;
        const values = new FormData(form); const secret = String(values.get('password') || '');
        const username = String(values.get('username') || '').trim(); form.elements.password.value = '';
        onSubmit({username, secret});}}>
        <div className="pc-login-fixed-business"><span>当前业务</span><strong>{businessNames[fixedBusiness]}</strong></div>
        <label htmlFor="username">用户名</label><div className="pc-login-input"><User aria-hidden="true"/><input id="username" name="username" autoComplete="username" defaultValue="admin" placeholder="请输入用户名" maxLength={128} required autoFocus disabled={busy}/></div>
        <label htmlFor="password">密码</label>
        <div className="pc-password-input pc-login-input"><LockKey aria-hidden="true"/><input id="password" name="password" type={revealing ? 'text' : 'password'} autoComplete="current-password" placeholder="请输入密码" maxLength={1024} required disabled={busy}/>
          <button id="toggle-password" type="button" aria-label={revealing ? '隐藏密码' : '显示密码'} onClick={() => setRevealing(value => !value)}>{revealing ? '隐藏' : '显示'}</button></div>
        <p id="login-message" role="alert" aria-live="polite">{message}</p>
        <button id="login-button" className="pc-primary" type="submit" disabled={busy}><span>{busy ? '正在验证…' : '登录平台'}</span><span aria-hidden="true">→</span></button>
      </form>
    </div>{<p className="pc-login-panel-footer">POWERCOMM SCADA <span>·</span> 统一业务平台</p>}</div>
  </section>;
}

function BusinessIcon({kind}) {
  return <svg viewBox="0 0 48 48" fill="none" aria-hidden="true" stroke="currentColor" strokeWidth="1.7" strokeLinecap="round" strokeLinejoin="round">{kind === 'forward' ? <><rect x="6" y="8" width="13" height="13" rx="3"/><rect x="29" y="27" width="13" height="13" rx="3"/><path d="M19 14h7a6 6 0 0 1 6 6v2m-4-3 4 4 4-4M29 34h-7a6 6 0 0 1-6-6v-2m-4 3 4-4 4 4"/></> : kind === 'auxiliary' ? <><rect x="7" y="8" width="34" height="32" rx="5"/><path d="M13 25h6l3-8 5 14 3-6h5M13 15h3"/></> : <><rect x="5" y="7" width="38" height="26" rx="4"/><path d="M17 41h14M24 33v8M12 26l7-7 6 4 10-9M31 14h4v4"/></>}</svg>;
}

export function WorkspaceSelector({workspaces, onSelect, business, modules = []}) {
  const items = workspaces.filter(item => item.entryPath !== '/diagnostics' || modules.includes('identity')).map(item => ({id: item.id, label: item.entryPath === '/diagnostics' ? '日志与事件' : item.name, path: item.entryPath}));
  const quickSetup = ['forward', 'auxiliary', 'central'].includes(business) && modules.includes('configuration')
    ? workspaces.find(item => item.id === 'engineering' && item.entryPath === '/engineering') : null;
  return <div className={workspaces.length ? 'pc-workspace-layout' : ''}>
    {!!workspaces.length && <WorkspaceNavigation id="workspace-list" items={items} modules={[]} path="/workspaces" business={business}
      onNavigate={path => {const item = workspaces.find(workspace => workspace.entryPath === path); if (item) onSelect(item);}}/>}
    <main className="pc-workspace-main"><section id="shell-view" className="pc-workspace-selector" aria-labelledby="shell-title" data-count={workspaces.length}>
      {businessNames[business] && <p className="pc-workspace-business">{businessNames[business]}</p>}
      <h1 id="shell-title">{workspaces.length ? '选择工作区' : '工作区入口'}</h1>
      <p id="welcome-copy">{workspaces.length ? `从导航中选择工作区，继续使用${businessNames[business] || '当前业务'}。` : '当前账号没有可用工作区。'}</p>
      {quickSetup && <button type="button" className="pc-quick-setup-link" onClick={() => onSelect(quickSetup)}>快捷配置工程 <span aria-hidden="true">→</span></button>}
      {!workspaces.length && <div id="empty-workspaces" className="pc-empty-state"><h2>暂无可用工作区</h2><p>账户已通过认证，请联系系统管理员分配工作区。</p></div>}
    </section></main>
  </div>;
}

export function PasswordForm({session, busy, message, onSubmit, onBack}) {
  const minimum = minimumPasswordCharacters(session);
  const [validation, setValidation] = useState('');
  return <section id="password-panel" className="pc-login-card pc-password-card"><h1>修改密码</h1>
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
    <button id="back-from-password" onClick={onBack}>返回工作区</button>
  </section>;
}

export default function AppShell({registry, transport = globalThis.fetch, browser = window}) {
  const localForward = !!browser.document?.querySelector?.('meta[name="powercomm-profile"][content="forward-local"]');
  const scope = useMemo(createRequestScope, []);
  const client = useMemo(() => createHostClient(registry, {transport, scope}), [registry, transport, scope]);
  const [state, setState] = useState({phase: 'loading', session: null, context: null, host: null, message: '', busy: false});
  const stateRef = useRef(state); stateRef.current = state;
  const [path, setPath] = useState(browser.location.pathname);
  const [mcpDraft, setMcpDraft] = useState(() => {
    if (!localForward || browser.location.pathname !== '/engineering') return '';
    const value = new URLSearchParams(browser.location.search).get('mcpDraft') || '';
    return /^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/.test(value) ? value : '';
  });
  const initialMcpDraft = useRef(mcpDraft);
  const clearMcpDraft = useCallback(() => {
    initialMcpDraft.current = '';
    setMcpDraft('');
    if (browser.location.pathname === '/engineering' && new URLSearchParams(browser.location.search).has('mcpDraft'))
      browser.history.replaceState(browser.history.state,'','/engineering');
  }, [browser]);
  const [selectedWorkspaceId, setSelectedWorkspaceId] = useState(null);
  const [maintenanceTab, setMaintenanceTab] = useState('audit');
  const [lastWorkspace, setLastWorkspace] = useState(null);
  // A runtime destination is a UI hint, scoped to this signed-in shell. Keep
  // it across authorization-driven workspace remounts, never across login.
  const runtimeSelection = useRef(null);
  const auxiliaryRuntimeView = useMemo(() => ({
    restore(actorUserId) {
      if (browser.location.pathname !== '/ops') return null;
      const selection = browser.history.state?.auxiliaryRuntimeView;
      return selection?.actorUserId === actorUserId ? selection.view : null;
    },
    remember(actorUserId, view) {
      if (browser.location.pathname !== '/ops') return;
      const entry = browser.history.state;
      if (entry?.auxiliaryRuntimeView?.actorUserId === actorUserId && entry.auxiliaryRuntimeView.view === view) return;
      const sameUser=entry?.auxiliaryRuntimeView?.actorUserId===actorUserId;
      browser.history[sameUser?'pushState':'replaceState']({...entry, auxiliaryRuntimeView:{actorUserId,view}}, '');
    },
  }), [browser]);
  const [selectedBusiness, setSelectedBusiness] = useState(null);
  const [stationChecked,setStationChecked]=useState('');
  const [businessSetting, setBusinessSetting] = useState(null);
  const [contextNotice, setContextNotice] = useState('');
  const [authorityPaused,setAuthorityPaused]=useState(false);
  const [publicationAuthorityRecheck,setPublicationAuthorityRecheck]=useState(false);
  const [authorityInvalidation,setAuthorityInvalidation]=useState(0);
  const [workspaceNavigationLocked,setWorkspaceNavigationLock]=useState(false);
  const [centralMenuOpen,setCentralMenuOpen]=useState(false);
  const centralMenuToggle = useRef(null);
  useEffect(() => {
    if (!centralMenuOpen) return;
    const controls = browser.document?.getElementById('workspace-navigation')?.querySelectorAll('a[href],button:not(:disabled)');
    [...(controls || [])].find(control => control.getClientRects().length)?.focus();
  }, [centralMenuOpen, browser]);
  const revalidator = useRef(null);
  const guards = useRef(new Set()), router = useRef(null);
  const canNavigate = useCallback((to, retry) => [...guards.current].every(guard => guard(to, retry) !== false), []);
  const registerNavigationGuard = useCallback(guard => {guards.current.add(guard); return () => guards.current.delete(guard);}, []);
  useEffect(() => {
    const instance = createNativeRouter({browser, canNavigate, onChange: setPath}); router.current = instance;
    return () => {instance.close(); router.current = null;};
  }, [browser, canNavigate]);
  const expire = useCallback((message = '登录已失效，请重新登录。') => {
    runtimeSelection.current = null;
    if (stateRef.current.session) clearMcpDraft();
    scope.advance(); guards.current.clear(); setSelectedWorkspaceId(null); setLastWorkspace(null);
    setSelectedBusiness(null);
    setContextNotice(''); setAuthorityPaused(false);setWorkspaceNavigationLock(false);
    setStationChecked('');
    setState(current => ({...current, phase: 'ready', session: null, context: null, message: typeof message === 'string' ? message : '登录已失效，请重新登录。', busy: false}));
    router.current?.navigate('/login', {replace: true, force: true});
  }, [scope,clearMcpDraft]);

  useEffect(()=>subscribeAuthorityInvalidation(options=>{if(registry.authKind!=='sessionCookie')return;scope.advance();guards.current.clear();setAuthorityInvalidation(value=>value+1);setAuthorityPaused(true);setPublicationAuthorityRecheck(true);setContextNotice('正在自动核验当前权限并同步发布状态…');}),[registry.authKind,scope,browser]);

  useEffect(() => {
    const generation = scope.advance();
    async function boot() {
      try {
        const host = await client.discover();
        const setting = await client.businessSetting();
        if (!scope.current(generation)) return;
        setBusinessSetting(setting);
        if (setting.state === 'fixed' && registry.hostKind === 'scada') setSelectedBusiness(setting.business);
        let session;
        try {session = await client.restore();} catch (error) {
          if (error.status !== 401) throw error;
          setState({phase: 'ready', host, session: null, context: null, message: '', busy: false}); return;
        }
        const context = await client.context(session);
        if (scope.current(generation)) {
          const requestedPath = browser.location.pathname;
          const business = setting.state === 'fixed' ? setting.business : null;
          const restored = (business === 'auxiliary' || (localForward && initialMcpDraft.current)) && registry.documentRoutes.includes(requestedPath)
            ? workspaceForPath(context, registry, requestedPath) : null;
          const target = restored || (requestedPath === '/password' ? null : await defaultWorkspace(registry, context, business, transport, {localForward}));
          if (!scope.current(generation)) return;
          if (target) {
            setSelectedWorkspaceId(target.id);
            if (!restored) router.current?.navigate(target.entryPath, {replace: true, force: true});
          }
          setState({phase: 'ready', host, session, context, message: '', busy: false});
        }
      } catch (error) {
        if (scope.current(generation)) setState({phase: 'error', session: null, context: null, host: null, message: error.message || '无法读取服务宿主。', busy: false});
      }
    }
    boot(); return () => scope.close();
  }, [client, registry, browser, scope, localForward]);

  useEffect(() => {
    if (!state.session || !state.context) return undefined;
    let probe=0;
    const stopped=instanceMessages.SCADA_PLATFORM_STOPPED;
    const active = createContextRevalidator({client, scope, getSession: () => stateRef.current.session,
      getContext: () => stateRef.current.context, onUnauthorized: expire,
      onError: async error => {
        const current=++probe;
        if(error.status===404&&registry.hostKind==='scada'){
          try {
            const instance=await readInstanceState(transport);
            if(current!==probe)return;
            if(instance.phase==='failed'&&instance.code==='SCADA_PLATFORM_STOPPED'){
              setContextNotice(stopped);return;
            }
          } catch {}
        }
        if(current===probe)setContextNotice(contextUnavailableNotice);
      },
      onVerified: () => {++probe;setContextNotice(notice => [contextUnavailableNotice,stopped].includes(notice) ? '' : notice);},
      onChange: async (context, isCurrent) => {
        const session = registry.authKind === 'sessionCookie' ? await client.restore() : stateRef.current.session;
        if (!isCurrent()) return;
        const allowed = workspaceForPath(context, registry, browser.location.pathname);
        scope.advance(); guards.current.clear();
        setSelectedWorkspaceId(allowed?.id || null); setLastWorkspace(allowed?.id || null);
        setState(current => ({...current, session, context}));
        setAuthorityPaused(false); setContextNotice('');
        if (!allowed) router.current?.navigate('/workspaces', {replace: true, force: true});
      }});
    revalidator.current = active;
    const refresh = () => active.refresh();
    const timer = browser.setInterval(refresh, 30000); browser.addEventListener('focus', refresh);
    return () => {++probe;active.close(); revalidator.current = null; browser.clearInterval(timer); browser.removeEventListener('focus', refresh);};
  }, [state.session, state.context, client, scope, browser, registry.authKind, expire, transport]);

  const route = resolveRoute({registry, session: state.session, context: state.context, selectedWorkspaceId, path});
  useEffect(() => {
    if (state.phase !== 'ready') return;
    // The intermediate selector is unnecessary when the chosen business has
    // an authorized quick setup entry. This also handles password return,
    // authorization refresh and history without treating the URL as a grant.
    if (route.page === 'workspaces' && state.session && quickSetupWorkspace(registry, state.context, selectedBusiness)) {
      let cancelled = false;
      defaultWorkspace(registry, state.context, selectedBusiness, transport, {localForward}).then(target => {
        if (!cancelled && target && canNavigate(target.entryPath)) {
          setSelectedWorkspaceId(target.id);
          router.current?.navigate(target.entryPath, {replace:true, force:true});
        }
      }).catch(error=>{if(!cancelled && error.status===401) expire();});
      return ()=>{cancelled=true;};
    }
    if (route.path !== path) router.current?.navigate(route.path, {replace: true, force: true});
    if (route.page === 'workspaces') setSelectedWorkspaceId(null);
    if (route.page === 'workspace') setLastWorkspace(route.workspace);
    browser.document.body.dataset.view = route.page === 'workspace' ? route.workspace : route.page;
  }, [state.phase, state.session, state.context, route.path, route.page, route.workspace, path, browser, registry, selectedBusiness, canNavigate, localForward]);

  const navigate = useCallback(function go(to, afterNavigate) {
    if (!registry.documentRoutes.includes(to) || !canNavigate(to, () => go(to, afterNavigate))) return false;
    const target = workspaceForPath(stateRef.current.context, registry, to);
    setSelectedWorkspaceId(target?.id || null);
    const accepted = router.current?.navigate(to, {force: true});
    if (accepted) afterNavigate?.();
    return accepted;
  }, [registry, canNavigate]);
  const login = async ({username, secret}) => {
    const generation = scope.advance(); setState(current => ({...current, busy: true, message: ''}));
    let session;
    try {
      const setting = await client.businessSetting();
      if (!scope.current(generation)) return;
      setBusinessSetting(setting);
      if (setting.state !== 'fixed') throw Error('实例尚未完成安装，请执行安装器。');
      session = await client.login(username, secret);
      if (!scope.current(generation)) return;
      const context = await client.context(session);
      if (!scope.current(generation)) return;
      const selected = registry.hostKind === 'scada' ? setting.business : null;
      const target = (localForward && initialMcpDraft.current && workspaceForPath(context,registry,'/engineering'))
        || await defaultWorkspace(registry, context, selected, transport, {localForward});
      if (!scope.current(generation)) return;
      setSelectedWorkspaceId(target?.id || null); setLastWorkspace(null);
      if (registry.hostKind === 'scada') setSelectedBusiness(selected);
      setState(current => ({...current, session, context, message: '', busy: false}));
      router.current?.navigate(target?.entryPath || '/workspaces', {replace: true, force: true});
    } catch (error) {
      if(session && scope.current(generation)){
        try {await client.logout(session);} catch {}
        try {const current=await client.businessSetting();if(scope.current(generation))setBusinessSetting(current);} catch {}
      }
      if (scope.current(generation)) setState(current => ({...current, session: null, context: null, busy: false, message: error.message || '无法连接服务。'}));
    }
  };
  const logout = async () => {
    if (!canNavigate('/login', () => logout())) return;
    const session = stateRef.current.session;
    // Clear local credentials immediately, including when the logout request fails.
    expire('');
    if (registry.authKind === 'sessionCookie') {
      setState(current => ({...current, busy: true}));
      const generation = scope.generation;
      try {await client.logout(session);} catch { /* The local session stays cleared. */ }
      try {
        const setting = await client.businessSetting();
        if (scope.current(generation)) setBusinessSetting(setting);
      } catch (error) {
        if (scope.current(generation)) setState(current => ({...current, phase: 'error', message: error.message || '无法读取服务业务设置。'}));
      } finally {if (scope.current(generation)) setState(current => ({...current, busy: false}));}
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
  const [authorityChecking, setAuthorityChecking] = useState(false);
  useEffect(()=>{
    if(!authorityPaused||!publicationAuthorityRecheck)return;
    // Old privileged views remain unmounted until a fresh authenticated check
    // succeeds. Temporary failures retry here; no browser reload is required.
    let stopped=false, timer; let failures=0;
    const check=async()=>{
      const generation=scope.generation; setAuthorityChecking(true);
      try {
        const verified=await revalidator.current?.refresh();
        if(stopped||!scope.current(generation))return;
        if(verified){scope.advance();setContextNotice('');setAuthorityPaused(false);setPublicationAuthorityRecheck(false);}
        else if(++failures<12)timer=browser.setTimeout(check,[1000,2000,5000][Math.min(failures-1,2)]);
        else setPublicationAuthorityRecheck(false);
      } finally {if(!stopped)setAuthorityChecking(false);}
    };
    void check();return()=>{stopped=true;browser.clearTimeout(timer);};
  },[authorityPaused,publicationAuthorityRecheck,authorityInvalidation,scope,browser]);
  const refreshAuthorizationContext = useCallback(() => revalidator.current?.refresh(), []);
  const requestGeneration = scope.generation;
  const workspaceContext = useMemo(() => state.context && ({...state.context, business: selectedBusiness, localForward,
    modules: registry.hostKind === 'scada' ? businessModules(state.context.modules, selectedBusiness) : state.context.modules,
    maintenanceTab, onMaintenanceTabChanged:setMaintenanceTab, mcpDraft, clearMcpDraft, requestGeneration, registerNavigationGuard, setWorkspaceNavigationLock, onAuthorizationChanged: refreshAuthorizationContext, runtimeSelection, auxiliaryRuntimeView}),
    [state.context, selectedBusiness, maintenanceTab, registry.hostKind, requestGeneration, registerNavigationGuard, refreshAuthorizationContext, localForward, auxiliaryRuntimeView, mcpDraft, clearMcpDraft]);
  const Workspace = registry.Workspace;
  const rawNavigation = registry.navigation || state.context?.workspaces.map(item => ({id: item.id, label: item.name, path: item.entryPath})) || [];
  const maintenanceEntries = rawNavigation.filter(item => ['/engineering','/diagnostics'].includes(item.path));
  const maintenanceEntry = maintenanceEntries.find(item => item.path === '/engineering') || maintenanceEntries[0];
  const centralNavigation = ['forward','auxiliary','central'].includes(selectedBusiness);
  const diagnosticsEntry = maintenanceEntries.find(item => item.path === '/diagnostics');
  const systemInfoEntry = workspaceContext?.systemInfoReadable === true ? [{id:'systemInfo', label:'系统信息', path:'/system-info', group:'maintenance'}] : [];
  const navigation = centralNavigation
    ? rawNavigation.filter(item => !['/engineering','/diagnostics'].includes(item.path)).concat(diagnosticsEntry && workspaceContext?.modules.includes('identity') ? [
      {...diagnosticsEntry, id:'centralDiagnostics', label:'日志与事件', group:'maintenance', active:path === '/diagnostics'}
    ] : [], systemInfoEntry)
    : rawNavigation.filter(item => !['/engineering','/diagnostics'].includes(item.path)).concat(maintenanceEntry ? [{...maintenanceEntry, label:'配置与维护'}] : [], systemInfoEntry);
  const inMaintenance = ['/engineering','/diagnostics'].includes(path);
  const maintenanceTabs = [
    ...(maintenanceEntries.some(item=>item.path==='/engineering') ? [['engineering','工程配置','/engineering']] : []),
    ...(maintenanceEntries.some(item=>item.path==='/diagnostics') && workspaceContext?.modules.includes('identity') ? [['audit','操作与事件','/diagnostics']] : [])
  ];
  const currentWorkspace = state.context?.workspaces.find(item => item.id === route.workspace);
  const contentVisible = route.page === 'workspace';
  const title = registry.productName || 'PowerComm';
  const closeCentralMenu = () => {if(centralMenuOpen){setCentralMenuOpen(false);centralMenuToggle.current?.focus();}};
  const stationKey=state.session&&`${state.session.user.userId}:${state.session.csrfToken}:${selectedBusiness}`;
  if(state.phase==='ready'&&state.session&&selectedBusiness&&!localForward&&registry.hostKind==='scada'&&stationChecked!==stationKey) {
    return <div className="pc-app-shell host-scada" data-host-kind={registry.hostKind} data-business={selectedBusiness}>
      <header className="pc-brand-bar"><div className="pc-session-tools"><span>{state.session.user.username}</span><button id="logout-button" onClick={logout}>退出登录</button></div></header>
      <StationInitialization key={stationKey} business={selectedBusiness} session={state.session} fetchImpl={transport} onSessionExpired={expire} onComplete={created=>{
        if(created){setSelectedWorkspaceId('engineering');setLastWorkspace(null);router.current?.navigate('/engineering',{replace:true,force:true});}
        setStationChecked(stationKey);
      }}/>
    </div>;
  }
  // The shared login keeps its original palette; business themes start in the workspace.
  return <div className="pc-app-shell host-scada" data-host-kind={registry.hostKind} data-business={route.page === 'login' ? undefined : selectedBusiness || undefined}>
    <header className="pc-brand-bar">
      <div className="pc-header-leading">
        {centralNavigation && state.session && contentVisible && <button ref={centralMenuToggle} type="button" className="pc-central-menu-toggle" aria-label={centralMenuOpen?'关闭导航':'打开导航'} aria-expanded={centralMenuOpen} aria-controls="workspace-navigation" onClick={()=>setCentralMenuOpen(open=>!open)}><List size={22} aria-hidden="true"/></button>}
        <a className="pc-brand" href="/workspaces" onClick={event => {event.preventDefault(); navigate('/workspaces');}}>{selectedBusiness === 'central' ? <img className="pc-brand-mark pc-central-brand-mark" src="/assets/home/central-brand-mark.png" alt=""/> : <span className="pc-brand-mark" aria-hidden="true">P</span>}<strong>{title}</strong><span>采集 · 转发 · 监控</span></a>
        {centralNavigation && state.session && contentVisible && <div id="central-project-header-slot"/>}
      </div>
      {selectedBusiness === 'auxiliary' && state.session && <div id="auxiliary-monitor-entry-slot" hidden={!contentVisible} inert={workspaceNavigationLocked || undefined}/>}
      {state.session && <div id="header-session" className="pc-session-tools">{registry.authKind === 'sessionCookie' && (localForward?<span className="pc-account"><span id="session-user-name">{state.session.user?.displayName || state.session.user?.username || '用户'}</span></span>:<button id="change-password-button" className="pc-account" onClick={() => navigate('/password')} title="修改账户密码">{centralNavigation && <User size={20} aria-hidden="true"/>}<span id="session-user-name">{state.session.user?.displayName || state.session.user?.username || '用户'}</span><small>修改密码</small></button>)}
        <button id="logout-button" onClick={logout}>退出登录</button></div>}
    </header>
    {state.phase === 'loading' && <main className="pc-bootstrap-state" role="status">正在连接服务…</main>}
    {state.phase === 'error' && <main className="pc-bootstrap-state" role="alert"><h1>无法打开管理界面</h1><p>{state.message}</p><button onClick={() => browser.location.reload()}>重新连接</button></main>}
    {state.phase === 'ready' && <>
      {state.session && contextNotice && <p className="pc-context-notice" role="status">{contextNotice}</p>}
      {route.page === 'login' && <main><LoginForm businessSetting={businessSetting} busy={state.busy} message={state.message} onSubmit={login}/></main>}
      {route.page === 'workspaces' && <WorkspaceSelector workspaces={state.context?.workspaces || []} modules={workspaceContext?.modules || []} business={selectedBusiness} onSelect={item => navigate(item.entryPath)}/>}
      {route.page === 'password' && <main><PasswordForm session={state.session} busy={state.busy} message={state.message} onSubmit={password} onBack={() => navigate('/workspaces')}/></main>}
      {state.session && state.context && (lastWorkspace || route.workspace) && <div className="pc-workspace-layout" hidden={!contentVisible}>
        <WorkspaceNavigation id="workspace-navigation" items={navigation || []} modules={workspaceContext.modules} path={centralNavigation ? path : inMaintenance ? maintenanceEntry?.path : path} onNavigate={navigate} locked={workspaceNavigationLocked} business={selectedBusiness} mobileOpen={centralMenuOpen} onMobileNavigate={closeCentralMenu} centralCanOpenUsers={maintenanceEntries.some(item=>item.path==='/engineering') && workspaceContext.modules.includes('configuration') && workspaceContext.modules.includes('identity')}>
          {registry.hostKind === 'scada' && <div id="scada-engineering-navigation-slot"/>}
        </WorkspaceNavigation>
        <main className="pc-workspace-main" aria-label={path==='/system-info' ? '系统信息' : inMaintenance ? '配置与维护' : currentWorkspace?.name || '工作区'}>{inMaintenance && !centralNavigation && <div className="pc-maintenance-tabs pc-tabs" role="tablist" aria-label="配置与维护">{maintenanceTabs.map(([key,label,to])=><button className="pc-tab" key={key} type="button" role="tab" aria-selected={path===to && (to==='/engineering'||maintenanceTab===key)} onClick={()=>{const selectTab=()=>setMaintenanceTab(key === 'engineering' ? 'audit' : key);if(to===path)selectTab();else navigate(to,selectTab);}}>{label}</button>)}</div>}{authorityPaused?<section aria-label="安全范围重新核验"><h2>正在同步配置与发布状态</h2><p role="status">{publicationAuthorityRecheck?'正在自动重新核验当前权限，随后继续查询原发布进度…':'当前服务暂时无法核验，可在此继续查询。'}</p>{!publicationAuthorityRecheck&&<button type="button" disabled={authorityChecking} onClick={()=>setPublicationAuthorityRecheck(true)}>继续核验</button>}</section>:<Workspace key={`${requestGeneration}:${selectedBusiness || 'local'}`} session={state.session} context={workspaceContext} workspace={route.workspace || lastWorkspace} path={path} visible={contentVisible} onNavigate={navigate} onLogout={logout} onSessionExpired={expire} onPassword={() => navigate('/password')}/>}</main>
      </div>}
    </>}
    {localForward&&state.session&&<LocalForwardOperationOverlay/>}
  </div>;
}
