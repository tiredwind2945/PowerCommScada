import React, {useEffect, useMemo, useRef, useState} from 'react';
import {Badge, Dialog, EmptyState, Field, Icon} from './components.jsx';
import {DevicesView} from './Devices.jsx';
import {NewProjectWizard} from '../../features/auxiliary/engineering/NewProjectWizard.jsx';
import {PointsView, ForwardingView} from './DataViews.jsx';
import {cloneProject, createReviewProject, validateReviewProject} from './review-model.mjs';

const STORAGE_KEY = 'powercomm.engineering-review.v1';
const navigation = [
  {id: 'devices', label: '采集配置', icon: 'devices'},
  {id: 'forwarding', label: '转发配置', icon: 'forward'},
  {id: 'check', label: '检查与发布', icon: 'check'}
];
function loadReviewDraft() {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (raw && raw.length <= 2 * 1024 * 1024) {
      const saved = JSON.parse(raw);
      if (saved.reviewSchemaVersion === 1 && saved.project?.id === 'engineering-review'
          && Array.isArray(saved.project.devices) && Array.isArray(saved.project.points)
          && Array.isArray(saved.project.targets) && !validateReviewProject(saved.project).length)
        return {project: saved.project, saved: true};
    }
  } catch { /* A malformed local review copy is never used as a running project. */ }
  return {project: createReviewProject(), saved: false};
}

function CheckView({project, dirty, saved, checkResult, onCheck, onInspect, onPreview}) {
  return <>
    <div className="eg-page-heading"><div><h1>检查与发布</h1><p>先保存草稿，再检查修改内容。</p></div></div>
    <section className="eg-check-panel">
      <div className="eg-section-heading"><h2>配置摘要</h2><Badge tone="review">评审草稿</Badge></div>
      <dl className="eg-review-summary">
        <div><dt>采集设备</dt><dd>{project.devices.length} 台，草稿启用 {project.devices.filter(item => item.enabled).length} 台</dd></div>
        <div><dt>逻辑点</dt><dd>{project.points.length} 个</dd></div>
        <div><dt>转发去向</dt><dd>{project.targets.length} 个，映射 {project.targets.reduce((sum, target) => sum + target.mappings.length, 0)} 个点</dd></div>
        <div><dt>草稿保存</dt><dd>{dirty ? '有未保存修改' : saved ? '已保存在本浏览器' : '尚未保存评审副本'}</dd></div>
        <div><dt>已发布版本</dt><dd>—</dd></div>
        <div><dt>节点实际生效</dt><dd>未连接</dd></div>
      </dl>
      <div className="eg-editor-actions"><button className="eg-button eg-button-primary" onClick={onCheck}><Icon name="check"/>检查草稿</button><button className="eg-button eg-button-secondary" onClick={onPreview}>查看发布预览</button></div>
      <p className="eg-note">这里检查页面字段、地址和引用关系，不连接设备或执行协议预检。</p>
    </section>
    <section className="eg-check-panel">
      <div className="eg-section-heading"><h2>检查结果</h2>{checkResult && <Badge tone={checkResult.length ? 'warning' : 'success'}>{checkResult.length ? `${checkResult.length} 项待处理` : '页面字段检查通过'}</Badge>}</div>
      {checkResult === null ? <EmptyState title="尚未检查当前草稿">点击“检查草稿”，查看需要处理的问题。</EmptyState>
        : checkResult.length ? <ul className="eg-check-list">{checkResult.map((issue, index) => <li key={`${issue.id}-${index}`}><Icon name="info"/><span>{issue.message}</span><button className="eg-button eg-button-secondary" onClick={() => onInspect(issue)}>去修改</button></li>)}</ul>
        : <p className="eg-check-success"><Icon name="check"/>当前页面字段和引用关系未发现问题。</p>}
    </section>
    <section className="eg-check-panel eg-publish-panel">
      <div><h2>发布到现场节点</h2><p>实际服务未连接，已发布版本和节点状态仍待核验。</p></div>
      <button className="eg-button eg-button-primary" disabled title="本页面仅做交互评审，没有现场发布连接">发布到节点</button>
    </section>
  </>;
}

export function EngineeringReview() {
  const initial = useMemo(loadReviewDraft, []);
  const [project, setProject] = useState(initial.project);
  const [saved, setSaved] = useState(initial.saved);
  const [dirty, setDirty] = useState(false);
  const [session, setSession] = useState(null);
  const [access, setAccess] = useState('loading');
  const [view, setView] = useState(() => document.body.getAttribute('data-review-product') !== 'FORWARD' && new URLSearchParams(location.search).get('create') === 'auxiliary' ? 'create' : 'devices');
  const [selectedDevice, setSelectedDevice] = useState(initial.project.devices[0]?.id || '');
  const [deviceFilter, setDeviceFilter] = useState('');
  const [issue, setIssue] = useState(null);
  const [checkResult, setCheckResult] = useState(null);
  const [toast, setToast] = useState(null);
  const [preview, setPreview] = useState(false);
  const [projectDialog, setProjectDialog] = useState(false);
  const [projectName, setProjectName] = useState(project.name);
  const [resetDialog, setResetDialog] = useState(false);
  const toastTimer = useRef(null);
  const mainRef = useRef(null);
  const reviewProduct = document.body.getAttribute('data-review-product') === 'FORWARD' ? 'FORWARD' : 'SCADA';
  useEffect(() => {
    let live = true;
    fetch('/api/v1/auth/me', {credentials: 'same-origin', cache: 'no-store'})
      .then(async response => {
        if (response.status === 401) {location.assign('/login'); return;}
        if (!response.ok) throw new Error('session unavailable');
        const payload = await response.json();
        if (!live) return;
        if (!Array.isArray(payload.availableWorkspaces) || !payload.availableWorkspaces.some(item => item.id === 'engineering' && item.entryPath === '/engineering')) {setAccess('denied'); return;}
        setSession(payload); setAccess('ready');
      }).catch(() => {if (live) setAccess('error');});
    return () => {live = false;};
  }, []);
  useEffect(() => {
    if (!dirty) return undefined;
    const warn = event => {event.preventDefault(); event.returnValue = '';};
    window.addEventListener('beforeunload', warn);
    return () => window.removeEventListener('beforeunload', warn);
  }, [dirty]);
  useEffect(() => () => clearTimeout(toastTimer.current), []);
  useEffect(() => {mainRef.current?.scrollTo({top: 0, left: 0});}, [view, access]);
  const notify = (message, tone = 'info') => {
    clearTimeout(toastTimer.current); setToast({message, tone});
    toastTimer.current = setTimeout(() => setToast(null), 6000);
  };
  const changeProject = updater => {
    setProject(previous => typeof updater === 'function' ? updater(previous) : updater);
    setDirty(true); setCheckResult(null); setIssue(null);
  };
  const switchView = next => {setView(next); setIssue(null);};
  const openDevice = id => {setSelectedDevice(id); switchView('devices');};
  const openTotalPoints = () => {setDeviceFilter(''); switchView('points');};
  const openForward = id => {setDeviceFilter(id); switchView('forwarding');};
  const inspectIssue = item => {
    setIssue(item);
    const point = item.view === 'points' ? project.points.find(value => value.id === item.id) : null;
    const deviceExists = point && project.devices.some(device => device.id === point.deviceId);
    setView(deviceExists ? 'devices' : item.view);
    if (deviceExists) setSelectedDevice(point.deviceId);
    if (item.view === 'devices') setSelectedDevice(item.id);
    if (item.view === 'points' || item.view === 'forwarding') setDeviceFilter('');
  };
  const saveDraft = () => {
    const issues = validateReviewProject(project);
    if (issues.length) {setCheckResult(issues); inspectIssue(issues[0]); notify(issues[0].message, 'error'); return;}
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify({reviewSchemaVersion: 1, project: cloneProject(project)}));
      setSaved(true); setDirty(false); notify('评审草稿已保存在本浏览器，未改变现场配置。', 'success');
    } catch {notify('本浏览器无法保存评审副本，请保留当前页面。', 'error');}
  };
  const checkDraft = () => {
    const result = validateReviewProject(project); setCheckResult(result);
    notify(result.length ? `有 ${result.length} 项需要处理，请按提示修改。` : '页面字段和引用关系检查通过，未执行协议预检。', result.length ? 'error' : 'success');
  };
  const logout = async () => {
    try {await fetch('/api/v1/auth/logout', {method: 'POST', credentials: 'same-origin', headers: session?.csrfToken ? {'X-CSRF-Token': session.csrfToken} : {}});}
    finally {location.assign('/login');}
  };
  const userName = session?.user?.displayName || session?.user?.username || '用户';
  return <div className="eg-app">
    <header className="brand-bar">
      <a className="brand" href="/workspaces" aria-label="PowerCommSCADA 工作区入口"><img src="/assets/home/home-brand.png" width="38" height="38" alt=""/><strong>PowerCommSCADA</strong><span className="brand-subtitle">电力监控平台</span></a>
      {session && <div className="header-session"><a className="session-user" href="/password"><img src="/assets/home/user.svg" width="20" height="20" alt=""/><span>{userName}</span><small>修改密码</small></a><button className="session-logout" onClick={logout}>退出登录</button></div>}
    </header>
    {access !== 'ready' ? <main className="eg-access"><h1>{access === 'loading' ? '正在打开工程配置…' : access === 'denied' ? '没有工程配置访问权限' : '暂时无法读取会话'}</h1>{access !== 'loading' && <a href="/workspaces" className="eg-button eg-button-secondary">返回工作区</a>}</main>
      : <div className="eg-layout">
        <aside className="eg-sidebar">
          <h2>工程配置</h2>
          {reviewProduct === 'SCADA' && <button type="button" className={`eg-nav-item ${view === 'create' ? 'is-active' : ''}`} aria-current={view === 'create' ? 'page' : undefined} onClick={() => switchView('create')}><Icon name="plus"/><span>新建辅控工程</span></button>}
          <nav aria-label="工程配置模块">{navigation.map(item => {
            const active = view === item.id || (item.id === 'devices' && view === 'points');
            return <button key={item.id} className={`eg-nav-item ${active ? 'is-active' : ''}`} aria-current={active ? 'page' : undefined} onClick={() => switchView(item.id)}><Icon name={item.icon}/><span>{item.label}</span></button>;
          })}</nav>
          {reviewProduct === 'SCADA' && <details className="eg-more-settings"><summary><Icon name="gear"/>其他工程设置</summary><div>{['设备与模板', '画面组态', '策略与规则', '用户与权限'].map(name => <button key={name} className="eg-nav-future" disabled title="本轮评审先完成采集、点表和转发页面">{name}</button>)}</div></details>}
          <a className="eg-sidebar-back" href="/workspaces"><Icon name="back"/>返回工作区</a>
        </aside>
        <main className={`eg-main ${view === 'create' ? 'eg-new-project-main' : view === 'devices' || view === 'forwarding' ? 'eg-config-main' : ''}`} ref={mainRef}>
          {view !== 'create' && <>
          <div className="eg-projectbar">
            <div className="eg-project-name"><button className="eg-project-selector" onClick={() => {setProjectName(project.name); setProjectDialog(true);}} title="查看工程资料">{project.name}<Icon name="down"/></button><Badge tone="review">页面评审</Badge></div>
            <div className="eg-project-actions"><button className="eg-button eg-button-primary" onClick={saveDraft}>保存草稿</button><button className="eg-button eg-button-secondary" onClick={() => switchView('check')}>检查与发布</button></div>
          </div>
          <div className="eg-version-strip"><span>草稿：<strong>{dirty ? '有未保存修改' : saved ? '已保存评审副本' : '评审草稿'}</strong></span><span>已发布：<strong>—</strong></span><span>节点生效：<strong>未连接</strong></span></div>
          <div className="eg-review-notice"><Icon name="info"/><span>使用示例数据评审页面，修改不会连接现场设备。</span></div>
          </>}
          {reviewProduct === 'SCADA' && <NewProjectWizard hidden={view !== 'create'} onBack={() => switchView('devices')}/>}
          {view === 'devices' && <><div className="eg-page-heading"><div><h1>采集配置</h1><p>选设备，填连接参数，再录入点表。</p></div><button className="eg-button eg-button-secondary" onClick={openTotalPoints}><Icon name="points"/>工程总点表</button></div><DevicesView project={project} selectedId={selectedDevice} onSelect={setSelectedDevice} onChange={changeProject} onOpenPoints={openDevice} onOpenForward={openForward} notify={notify} issue={issue} pointIssue={issue?.view === 'points' ? {...issue, deviceId: project.points.find(point => point.id === issue.id)?.deviceId} : null} renderDevicePoints={id => <PointsView key={id} project={project} embedded fixedDeviceId={id} deviceFilter={id} onDeviceFilter={() => {}} onChange={changeProject} notify={notify} issue={issue} selectedPointId={issue?.view === 'points' ? issue.id : undefined}/>}/></>}
          {view === 'points' && <><div className="eg-page-heading"><div><h1>工程总点表</h1><p>跨设备查找点，配置单台设备可返回采集配置。</p></div><button className="eg-button eg-button-secondary" onClick={() => switchView('devices')}><Icon name="back"/>返回采集配置</button></div><PointsView project={project} deviceFilter={deviceFilter} onDeviceFilter={setDeviceFilter} onOpenDevice={openDevice} onChange={changeProject} notify={notify} issue={issue}/></>}
          {view === 'forwarding' && <><div className="eg-page-heading"><div><h1>转发配置</h1><p>选择已有的点，配置转发去向和地址。</p></div></div><ForwardingView project={project} deviceFilter={deviceFilter} onDeviceFilter={setDeviceFilter} onChange={changeProject} notify={notify} issue={issue}/></>}
          {view === 'check' && <CheckView project={project} dirty={dirty} saved={saved} checkResult={checkResult} onCheck={checkDraft} onInspect={inspectIssue} onPreview={() => {setCheckResult(validateReviewProject(project)); setPreview(true);}}/>}
        </main>
      </div>}
    <footer className="eg-footer"><span>工程配置评审 · 不连接现场</span>{view !== 'create' && <button className="eg-text-button" onClick={() => setResetDialog(true)}>恢复示例</button>}</footer>
    {toast && <div className={`eg-toast eg-toast-${toast.tone}`} role={toast.tone === 'error' ? 'alert' : 'status'}><Icon name={toast.tone === 'success' ? 'check' : 'info'}/><span>{toast.message}</span><button className="eg-icon-button" aria-label="关闭提示" onClick={() => setToast(null)}><Icon name="close"/></button></div>}
    {projectDialog && <Dialog title="工程资料" onClose={() => setProjectDialog(false)} footer={<><button className="eg-button eg-button-secondary" onClick={() => setProjectDialog(false)}>取消</button><button className="eg-button eg-button-primary" disabled={!projectName.trim()} onClick={() => {changeProject(previous => ({...previous, name: projectName.trim()})); setProjectDialog(false);}}>确认修改</button></>}><Field label="工程名称"><input value={projectName} maxLength={80} onChange={event => setProjectName(event.target.value)}/></Field><p className="eg-note">工程资料只修改当前评审草稿。</p></Dialog>}
    {resetDialog && <Dialog title="恢复示例工程" onClose={() => setResetDialog(false)} footer={<><button className="eg-button eg-button-secondary" onClick={() => setResetDialog(false)}>保留当前草稿</button><button className="eg-button eg-button-primary" onClick={() => {const seed = createReviewProject(); setProject(seed); setSelectedDevice(seed.devices[0].id); setDeviceFilter(''); setCheckResult(null); setIssue(null); setView('devices'); setDirty(true); setResetDialog(false); notify('已恢复示例内容；点击保存草稿可覆盖本浏览器的评审副本。');}}>恢复示例</button></>}><p>恢复当前页面的示例内容。已保存的评审副本会保留，直到你再次点击“保存草稿”。</p></Dialog>}
    {preview && <Dialog title="发布内容预览" wide onClose={() => setPreview(false)} footer={<button className="eg-button eg-button-secondary" onClick={() => setPreview(false)}>关闭预览</button>}><p className="eg-note">这里只查看将要发布的配置，不发送到现场节点。</p><table className="eg-data-table"><thead><tr><th>范围</th><th>草稿内容</th><th>运行状态</th></tr></thead><tbody><tr><td>采集设备</td><td>{project.devices.length} 台</td><td>未连接</td></tr><tr><td>逻辑点</td><td>{project.points.length} 个</td><td>未读取实时数据</td></tr><tr><td>转发去向</td><td>{project.targets.length} 个</td><td>未执行试发</td></tr></tbody></table>{checkResult?.length > 0 && <p className="eg-inline-error">草稿有 {checkResult.length} 项待处理，请先检查修改。</p>}</Dialog>}
  </div>;
}
