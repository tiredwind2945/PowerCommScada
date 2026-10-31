import {CalculatedValue} from '../calculations/CalculatedValue.jsx';
import React, {useEffect, useMemo, useRef, useState} from 'react';
import {Icon} from '../screens/ScreenUI.jsx';
import {createDataClient} from './client.mjs';
import {subscribePage} from './live.mjs';
import {pollDirectory} from './poll.mjs';
import {RetentionTaskPanel} from './RetentionTaskPanel.jsx';
import {HistoryRetentionPanel} from './HistoryRetentionPanel.jsx';
import {PAGE_SIZES, pageReferences, referenceKey, uniqueSource, readingStatus, qualityTone, valueLabel, kindLabel, qualityLabel, formatPointTime, exactPointTime, inputDate, historyRange, plotSamples} from './model.mjs';
import './data.css';

export function SimulationDataNotice({simulation, projectId, selectedProjectId, purpose, visible}) {
  if (!visible || purpose !== 'realtime' || !projectId || simulation?.simulatedInputDeclared !== true
      || simulation.projectId !== projectId || (selectedProjectId && selectedProjectId !== projectId)) return null;
  return <p className="pc-data-simulation" role="status">部署方声明：当前工程采集源为模拟测试，系统未验证采集来源。</p>;
}

function ValueDisplay({value}) {
  const numeric = ['int64', 'uint64', 'float64', 'decimal'].includes(value?.kind);
  const display = value?.kind === 'singlePoint' && typeof value.value === 'boolean' ? (value.value ? '状态 1' : '状态 0') : valueLabel(value);
  return <span className={numeric ? 'pc-data-exact-number' : undefined}>{display}</span>;
}
function Scatter({samples, range, name}) {
  const plot = plotSamples(samples, range);
  if (!plot) return <p className="pc-data-muted">当前页没有可绘制的数值样本，其他类型请查看原始记录。</p>;
  return <figure className="pc-data-plot"><figcaption>{name} <span>数值原始样本 · 接收 / 计算时间</span></figcaption><svg viewBox="0 0 640 210" role="img" aria-label={`${name}数值历史散点图`}><line x1="48" y1="16" x2="48" y2="176"/><line x1="48" y1="176" x2="592" y2="176"/><text x="4" y="24">{String(plot.maximum)}</text><text x="4" y="174">{String(plot.minimum)}</text>{plot.points.map((point, index) => <circle key={index} cx={point.x} cy={point.y} r="3.5" data-tone={point.tone}><title>{point.label}</title></circle>)}<text x="48" y="200">起始时间</text><text x="530" y="200">结束时间</text></svg></figure>;
}
function RawHistory({series}) {
  return <div className="pc-data-history-table"><table><thead><tr>{['点位', '值 / 类型', '质量', '源时间', '接收 / 计算时间', '记录来源 / 修订', '来源标识'].map(label => <th key={label}>{label}</th>)}</tr></thead><tbody>{series.flatMap(({pointId, name, samples}) => samples.map((sample, index) => <tr key={`${pointId}:${index}`}><td>{name}<small>{pointId}</small></td><td className="pc-data-value"><ValueDisplay value={sample.point.value}/><small>{kindLabel(sample.point.value?.kind)}</small></td><td><span className="pc-data-quality" data-tone={qualityTone(sample.point.quality)}>{qualityLabel(sample.point.quality)}</span></td><td title={exactPointTime(sample.point.sourceTime)}>{formatPointTime(sample.point.sourceTime)}</td><td title={exactPointTime(sample.point.receivedTime)}>{formatPointTime(sample.point.receivedTime)}</td><td>{sample.inputSource === 'calculated' ? '中心计算' : sample.inputSource === 'events' ? '持久事件' : '实时增量'}<small>{sample.configRevision}</small></td><td>{sample.sourceKind === 'calculated' ? '中心计算' : sample.nodeId}<small>序号 {sample.sequence}</small>{sample.sourceKind === 'calculated' && <details><summary>计算证据</summary><p>执行 {sample.executionId}</p><p>定义 {sample.definitionSha256}</p><p>依赖 {sample.dependencies.join('、')}</p>{sample.errorCode && <p>{sample.errorCode}</p>}<pre>{JSON.stringify(sample.evidence, null, 2)}</pre></details>}</td></tr>))}</tbody></table></div>;
}
function HistoryPanel({projectId, points, onClose, onAccessLost,onReturnDevice,csrfToken,actorUserId}) {
  const [source, setSource] = useState(points.length > 1 ? 'realtime' : points[0].historySources[0] || 'realtime');
  const [from, setFrom] = useState(inputDate(Date.now() - 3600000)), [through, setThrough] = useState(inputDate());
  const [mode, setMode] = useState('raw'), [bucketSeconds, setBucketSeconds] = useState(300), [gapSeconds, setGapSeconds] = useState(900);
  const [result, setResult] = useState(null), [range, setRange] = useState(null), [page, setPage] = useState(0), [busy, setBusy] = useState(false), [message, setMessage] = useState('');
  const sequence = useRef(0), abort = useRef(null), closeButton = useRef(null), callbacks = useRef({onClose, onAccessLost});
  callbacks.current = {onClose, onAccessLost};
  const client = useMemo(() => createDataClient({projectId,csrfToken}), [projectId,csrfToken]);
  async function query(next = false, explicitRange) {
    abort.current?.abort();abort.current = new AbortController();const requestId = ++sequence.current;
    const cursor = next ? result?.nextAfter : null;
    let window;
    try {window = next ? range : explicitRange || historyRange(from, through);if (!window || next && !cursor) return;}
    catch (reason) {setResult(null);setMessage(reason.message);return;}
    setBusy(true);setResult(null);setMessage('正在读取历史记录…');
    if (!next) {setRange(window);setPage(0);}
    try {
      const body = points.length > 1 ? await client.trends(points.map(point => point.pointId), window, abort.current.signal) : mode === 'aggregate' && source === 'realtime' ? await client.aggregate(points[0].pointId, window, bucketSeconds, gapSeconds, abort.current.signal) : await client.history(points[0].pointId, source, window, cursor, abort.current.signal);
      if (requestId !== sequence.current) return;
      setResult(body);setPage(value => next ? value + 1 : 1);
      const count = body.samples?.length ?? body.series.reduce((total, series) => total + series.samples.length, 0);
      const truncated = body.truncated ?? body.series.some(series => series.truncated);
      setMessage(body.aggregationBuckets ? `完整扫描 ${body.scannedCount} 条 · ${body.aggregationBuckets.length} 桶 · ${count} 条首尾/极值代表样本` : count ? `${count} 条原始记录${truncated ? ' · 时间窗内还有记录' : ' · 已到时间窗末尾'}` : '此来源和时间窗没有记录。历史记录须由已发布策略写入。');
    } catch (reason) {
      if (requestId !== sequence.current) return;
      setResult(null);setMessage(reason.status === 403 ? '当前会话没有这些点位的历史读取权限。' : reason.message || '历史查询暂不可用。');
      if ([401, 403].includes(reason.status)) callbacks.current.onAccessLost(reason);
    } finally {if (requestId === sequence.current) setBusy(false);}
  }
  async function exportSnapshot() {
    if (points.length !== 1 || !range) return;
    abort.current?.abort();abort.current = new AbortController();const requestId = ++sequence.current;
    setBusy(true);setMessage('正在读取完整查询快照并核验导出授权…');
    try {
      const body = await client.snapshotExport(points[0].pointId, source, range, abort.current.signal);
      if (requestId !== sequence.current) return;
      const url = URL.createObjectURL(new Blob([JSON.stringify(body)], {type: 'application/json'}));
      const link = globalThis.document.createElement('a');link.href = url;link.download = source === 'events' ? 'soe-history-snapshot.json' : 'history-snapshot.json';
      link.click();URL.revokeObjectURL(url);setMessage(`已导出 ${body.sampleCount} 条原始记录 · UTC · 一致快照`);
    } catch (reason) {
      if (requestId !== sequence.current) return;
      setMessage(reason.message || '快照导出未完成。');
      if ([401, 403].includes(reason.status)) {setResult(null);callbacks.current.onAccessLost(reason);}
    } finally {if (requestId === sequence.current) setBusy(false);}
  }
  useEffect(() => {
    closeButton.current?.focus();void query();
    const keyboard = event => {if (event.key === 'Escape') {event.preventDefault();callbacks.current.onClose();}};
    globalThis.document.addEventListener('keydown', keyboard);
    return () => {sequence.current++;abort.current?.abort();globalThis.document.removeEventListener('keydown', keyboard);};
  }, []);
  function clearResult() {sequence.current++;abort.current?.abort();setBusy(false);setResult(null);setPage(0);setMessage('时间或来源已改变，请重新查询。');}
  function quick(hours) {const now = Date.now();setFrom(inputDate(now - hours * 3600000));setThrough(inputDate(now));clearResult();}
  const series = result ? points.length === 1 ? [{pointId: points[0].pointId, name: points[0].name, samples: result.samples}] : result.series.map(item => ({...item, name: points.find(point => point.pointId === item.pointId)?.name || item.pointId})) : [];
  return <aside className="pc-data-history" role="dialog" aria-label={points.length > 1 ? '多点历史对比' : `${points[0].name}历史`}>
    <header><div><span className="pc-data-eyebrow">历史查询</span><h3>{points.length > 1 ? `${points.length} 个点位历史对比` : points[0].name}</h3></div><div>{onReturnDevice&&<button type="button" onClick={onReturnDevice}>返回设备详情</button>}<button ref={closeButton} type="button" aria-label="关闭历史侧栏" onClick={onClose}><Icon name="close"/></button></div></header>
    <p className="pc-data-muted">采集按接收时间、中心计算按计算时间查询。图表仅展示当前页数值样本，缺测处不连线。</p>
    <form className="pc-data-history-form" onSubmit={event => {event.preventDefault();void query();}}>
      <label>记录来源<select aria-label="历史记录来源" value={source} disabled={points.length > 1} onChange={event => {setSource(event.target.value);clearResult();}}><option value="realtime">采集 / 计算历史</option><option value="events">持久事件历史</option></select></label>
      {points.length === 1 && source === 'realtime' && <><label>查询方式<select aria-label="历史查询方式" value={mode} onChange={event => {setMode(event.target.value);clearResult();}}><option value="raw">原始分页</option><option value="aggregate">大窗分桶</option></select></label>{mode === 'aggregate' && <><label>分桶秒数<input aria-label="聚合分桶秒数" type="number" min="1" max="2678400" value={bucketSeconds} onChange={event => {setBucketSeconds(Number(event.target.value));clearResult();}}/></label><label>断点间隔秒数<input aria-label="聚合断点间隔秒数" type="number" min="1" max="315360000" value={gapSeconds} onChange={event => {setGapSeconds(Number(event.target.value));clearResult();}}/></label></>}</>}
      <label>起始时间<input type="datetime-local" step="1" aria-label="历史起始时间" value={from} onChange={event => {setFrom(event.target.value);clearResult();}} required/></label>
      <label>结束时间<input type="datetime-local" step="1" aria-label="历史结束时间" value={through} onChange={event => {setThrough(event.target.value);clearResult();}} required/></label>
      <div className="pc-data-history-actions"><button type="button" onClick={() => quick(1)}>最近 1 小时</button><button type="button" onClick={() => quick(24)}>最近 24 小时</button><button className="pc-data-primary" type="submit" disabled={busy}>查询历史</button></div>
    </form>
    {points.length > 1 && <p className="pc-data-muted">对比使用实时增量历史，总预算 100 条，按点均分；持久事件历史请单点查询。</p>}
    <p className="pc-data-note" role="status">{message}{page > 0 && ` · 第 ${page} 页`}</p>
    {result?.retainedFrom && <p className="pc-data-note">历史保留起点：{formatPointTime(result.retainedFrom)}。此前记录已按已确认策略清理，不代表此前没有发生变化。</p>}
    {points.length === 1 && <HistoryRetentionPanel key={`${projectId}:${points[0].pointId}:${source}`} client={client} projectId={projectId} pointId={points[0].pointId} kind={source === 'events' ? 'soe' : 'history'} actorUserId={actorUserId} onAccessLost={onAccessLost}/>}
    {result && <><div className="pc-data-legend"><span data-tone="good">良好</span><span data-tone="suspect">可疑 / 测试 / 替代</span><span data-tone="bad">无效 / 陈旧</span></div>{series.map(item => <Scatter key={item.pointId} samples={item.samples} range={range} name={item.name}/>)}{result.aggregationBuckets && <div className="pc-data-history-table"><table><thead><tr><th>桶起始（接收时间）</th><th>原始记录数</th><th>质量/来源/类型分段</th></tr></thead><tbody>{result.aggregationBuckets.map((bucket, index) => <tr key={index}><td>{formatPointTime(bucket.from)}</td><td>{bucket.missing ? '缺测' : bucket.count}</td><td>{bucket.segments.length}</td></tr>)}</tbody></table></div>}<h4>{result.aggregationBuckets ? '首尾/极值原样本（分段独立）' : '原始记录'}</h4>{series.some(item => item.samples.length) ? <RawHistory series={series}/> : null}<div className="pc-data-history-actions">{points.length === 1 && <button type="button" disabled={busy || !range} onClick={() => void exportSnapshot()}>导出完整原始查询（JSON）</button>}<button type="button" disabled={busy || !result.nextAfter} onClick={() => void query(true)}>下一页记录</button>{result.truncated && !result.nextAfter && <span>请缩小时间范围查看其他记录。</span>}</div></>}
  </aside>;
}

export function DataBrowser({context}) {
  const purpose = context.mode === 'history' ? 'history' : 'realtime';
  const [foreground, setForeground] = useState(!globalThis.document.hidden);
  const [projects, setProjects] = useState(null), [projectId, setProjectId] = useState(''), [projectName, setProjectName] = useState(''), [projectQuery, setProjectQuery] = useState(''), [projectSearch, setProjectSearch] = useState(''), [projectAfter, setProjectAfter] = useState(''), [projectTrail, setProjectTrail] = useState([]);
  const [channels, setChannels] = useState(null), [channelKey, setChannelKey] = useState(''), [channelAfter, setChannelAfter] = useState(''), [channelTrail, setChannelTrail] = useState([]);
  const [pointPage, setPointPage] = useState(null), [queryInput, setQueryInput] = useState(''), [query, setQuery] = useState(''), [pointKind, setPointKind] = useState(''), [exactPointId, setExactPointId] = useState(''), [after, setAfter] = useState(''), [trail, setTrail] = useState([]), [pageSize, setPageSize] = useState(32), [readings, setReadings] = useState({});
  const [selected, setSelected] = useState([]), [details, setDetails] = useState(null), [history, setHistory] = useState(null), [menu, setMenu] = useState(null), [refresh, setRefresh] = useState(0), [note, setNote] = useState(''), [failure, setFailure] = useState(false), [busy, setBusy] = useState(false), [projectBusy, setProjectBusy] = useState(false), [channelBusy, setChannelBusy] = useState(false);
  const callbacks = useRef(context), projectRef = useRef(projectId), pointRef = useRef(pointPage), historyReturn = useRef(null), menuRef = useRef(null), openNonce = useRef(null), pendingOpen = useRef(null);
  callbacks.current = context;projectRef.current = projectId;pointRef.current = pointPage;
  const visible = context.visible && foreground;
  const client = useMemo(() => createDataClient({projectId, purpose}), [projectId, purpose]);
  useEffect(() => {
    if (typeof context.projectId === 'string' && context.projectId !== projectRef.current) {
      setProjectId(context.projectId);setProjectName(context.projectName || '');
    }
  }, [context.projectId, context.projectName]);
  function accessLost(reason) {
    setReadings({});setPointPage(null);setChannels(null);setProjects(null);setDetails(null);setHistory(null);setSelected([]);setFailure(true);setNote(reason.status === 403 ? '当前授权已变化，请重新读取授权目录。' : reason.message);
    if (reason.status === 401) callbacks.current.onSessionExpired?.();
  }
  useEffect(() => {const change = () => {setForeground(!globalThis.document.hidden);setReadings({});setHistory(null);setDetails(null);};globalThis.document.addEventListener('visibilitychange', change);return () => globalThis.document.removeEventListener('visibilitychange', change);}, []);
  useEffect(() => {
    if (!visible) {setProjects(null);setPointPage(null);setChannels(null);setReadings({});setHistory(null);setDetails(null);return;}
    let stopped = false;const controller = new AbortController();setProjectBusy(true);setProjects(null);
    void client.projects({q: projectSearch, afterProjectId: projectAfter, limit: 32}, controller.signal).then(body => {
      if (stopped) return;setProjects(body);
      if (!projectRef.current && body.projects.length === 1 && !body.nextAfterProjectId && !projectAfter) chooseProject(body.projects[0]);
    }).catch(reason => {if (!stopped) {setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);}}).finally(() => {if (!stopped) setProjectBusy(false);});
    return () => {stopped = true;controller.abort();};
  }, [client, projectSearch, projectAfter, refresh, visible]);
  useEffect(() => {setChannelKey('');setChannelAfter('');setChannelTrail([]);setAfter('');setTrail([]);if (pendingOpen.current?.projectId !== projectId) {setQuery('');setQueryInput('');setExactPointId('');}setSelected([]);setDetails(null);setHistory(null);setPointPage(null);setReadings({});setMenu(null);}, [projectId, purpose]);
  useEffect(() => {
    setPointPage(null);setReadings({});setSelected([]);setDetails(null);setHistory(null);setMenu(null);
    if (!projectId || !visible) return;
    const controller = new AbortController();setBusy(true);setFailure(false);setNote('正在读取已发布点表…');
    const stop = pollDirectory(async (isActive, initial) => {
      try {
        const fields = exactPointId ? {projectId, exactPointId, limit: pageSize} : {projectId, channelKey, q: query, pointKind, afterPointId: after, limit: pageSize};
        const body = await client.points(fields, controller.signal);
        if (!isActive()) return;
        if (JSON.stringify(body) !== JSON.stringify(pointRef.current)) {setReadings({});setPointPage(body);setSelected([]);setDetails(null);setHistory(null);}
        const reference = pendingOpen.current;
        if (reference?.projectId === projectId) {
          pendingOpen.current = null;
          const point = body.points.find(point => point.pointId === reference.pointId);
          if (!point) throw new Error('此图元点位不在当前授权目录中。');
          setDetails(point);if ((reference.history || purpose === 'history') && point.canReadHistory) setHistory([point]);
        }
        if (initial) setNote(body.points.length ? purpose === 'realtime' ? '当前页实时同步；选择点位可查看详情或历史。' : '历史目录包含当前和已停用点位，选择点位查询记录。' : '没有符合当前权限和筛选条件的点位。');
        setFailure(false);
      } catch (reason) {if (isActive()) {setPointPage(null);setReadings({});setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);}}
      finally {if (isActive()) setBusy(false);}
    });
    return () => {stop();controller.abort();};
  }, [client, projectId, purpose, channelKey, query, pointKind, exactPointId, after, pageSize, refresh, visible]);
  const activeRevisionId = pointPage?.projectId === projectId && pointPage.purpose === purpose ? pointPage.activeRevisionId : null;
  useEffect(() => {
    setChannels(null);if (!projectId || !visible) return;
    let stopped = false;const controller = new AbortController();setChannelBusy(true);
    void client.channels({projectId, afterChannelKey: channelAfter, expectedActiveRevisionId: activeRevisionId, limit: 100}, controller.signal).then(body => {if (!stopped) setChannels(body);}).catch(reason => {if (!stopped) {setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);if (reason.status === 409) setRefresh(value => value + 1);}}).finally(() => {if (!stopped) setChannelBusy(false);});
    return () => {stopped = true;controller.abort();};
  }, [client, projectId, purpose, channelAfter, activeRevisionId, refresh, visible]);
  const usablePage = visible && pointPage?.projectId === projectId && pointPage.purpose === purpose ? pointPage : null;
  useEffect(() => {
    setReadings({});if (!usablePage || purpose !== 'realtime') return;
    return subscribePage({projectId, activeRevisionId: usablePage.activeRevisionId, points: usablePage.points}, next => {
      setReadings(next);
      if (Object.values(next).some(item => item.confirmed)) {setFailure(false);setNote('当前页已同步，实时有效性以采集状态和质量为准。');}
    }, reason => {
      setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);
      else if (reason.status === 409) {setPointPage(null);setRefresh(value => value + 1);}
    });
  }, [usablePage, purpose, projectId]);
  useEffect(() => {
    if (!menu) return;menuRef.current?.querySelector('button')?.focus();
    const outside = event => {if (!menuRef.current?.contains(event.target)) setMenu(null);};
    const key = event => {if (event.key === 'Escape') {setMenu(null);menu.target?.focus();}};
    globalThis.document.addEventListener('pointerdown', outside);globalThis.document.addEventListener('keydown', key);
    return () => {globalThis.document.removeEventListener('pointerdown', outside);globalThis.document.removeEventListener('keydown', key);};
  }, [menu]);
  useEffect(() => {
    const reference = context.openPoint;
    if (!reference || reference.nonce === openNonce.current || !visible) return;
    openNonce.current = reference.nonce;pendingOpen.current = reference;
    chooseProject({projectId: reference.projectId, name: reference.projectName || ''});
    setChannelKey('');setAfter('');setTrail([]);setQuery('');setPointKind('');setExactPointId(reference.pointId);setQueryInput('');setPointPage(null);setReadings({});
    setRefresh(value => value + 1);
  }, [context.openPoint, visible, purpose]);
  function chooseProject(project) {if (projectRef.current === project.projectId) setRefresh(value => value + 1);setProjectId(project.projectId);setProjectName(project.name);setHistory(null);setDetails(null);setReadings({});setPointPage(null);callbacks.current.onProjectChanged?.(project.projectId);}
  function selectChannel(key) {setRefresh(value => value + 1);setChannelKey(key);setAfter('');setTrail([]);setQuery('');setExactPointId('');setQueryInput('');setReadings({});setPointPage(null);}
  function showHistory(points, target) {historyReturn.current = target || globalThis.document.activeElement;setHistory(points);setMenu(null);}
  function closeHistory() {setHistory(null);historyReturn.current?.focus();}
  function toggle(point) {if (!point.canReadHistory || !point.historySources.includes('realtime')) return;setSelected(current => current.some(item => item.pointId === point.pointId) ? current.filter(item => item.pointId !== point.pointId) : current.length < 4 ? [...current, point] : current);}
  const groups = new Map();for (const channel of channels?.channels || []) {if (!groups.has(channel.nodeId)) groups.set(channel.nodeId, []);groups.get(channel.nodeId).push(channel);}
  const pointRows = usablePage?.points || [];
  const current = pointRows.filter(point => readingStatus(point, readings[referenceKey({nodeId: uniqueSource(point)?.nodeId, pointId: point.pointId})]) === '当前有效').length;
  function reading(point) {if(point.sourceStatus==='calculated')return readings[referenceKey({pointId:point.pointId})];const source = uniqueSource(point);return source ? readings[referenceKey({nodeId: source.nodeId, pointId: point.pointId})] : null;}
  function contextMenu(event, point) {event.preventDefault();const box = event.currentTarget.getBoundingClientRect();setMenu({point, target: event.currentTarget, x: Math.min(event.clientX || box.left + 20, globalThis.innerWidth - 190), y: Math.min(event.clientY || box.top + 20, globalThis.innerHeight - 100)});}
  return <section className="pc-data-app" aria-label={purpose === 'history' ? '历史数据浏览' : '实时数据浏览'}>
    {context.openPoint?.equipmentId&&context.openPoint.projectId===projectId&&!history&&<p className="pc-data-context">来自设备：{context.openPoint.equipmentName||context.openPoint.equipmentId} · {context.openPoint.pointId} <button type="button" onClick={()=>context.onReturn?.(context.openPoint)}>返回设备详情</button></p>}
    <header className="pc-data-heading"><div><span className="pc-data-eyebrow">运行监控 / {purpose === 'history' ? '历史查询' : '实时数据'}</span><h2>{purpose === 'history' ? '历史查询' : '实时点表'}</h2></div><span className="pc-data-readonly"><Icon name={purpose === 'history' ? 'history' : 'monitor'} size={16}/>{purpose === 'history' ? '独立历史目录' : '已发布配置 · 只读'}</span></header>
    <SimulationDataNotice simulation={context.patrolUdpSimulation} projectId={projectId} selectedProjectId={context.projectId} purpose={purpose} visible={visible}/>
    <div className="pc-data-projects"><form onSubmit={event => {event.preventDefault();setProjectSearch(projectQuery.trim());setProjectAfter('');setProjectTrail([]);}}><label className="pc-data-search"><Icon name="search" size={17}/><input aria-label="按名称搜索工程" placeholder="搜索工程名称" value={projectQuery} maxLength="128" onChange={event => setProjectQuery(event.target.value)}/></label><button type="submit" disabled={!visible || projectBusy}>查找工程</button></form><label>工程<select aria-label="选择授权数据工程" value={projectId} disabled={!visible || projectBusy} onChange={event => {const project = projects?.projects.find(item => item.projectId === event.target.value);if (project) chooseProject(project);else chooseProject({projectId:'',name:''});}}><option value="">选择工程</option>{projectId && !projects?.projects.some(item => item.projectId === projectId) && <option value={projectId}>{projectName || '当前工程'}</option>}{projects?.projects.map(project => <option key={project.projectId} value={project.projectId}>{project.name}</option>)}</select></label><button type="button" aria-label="上一页工程" disabled={!projectTrail.length || projectBusy} onClick={() => {setProjectAfter(projectTrail.at(-1));setProjectTrail(values => values.slice(0, -1));}}>‹</button><button type="button" aria-label="下一页工程" disabled={!projects?.nextAfterProjectId || projectBusy} onClick={() => {setProjectTrail(values => [...values, projectAfter]);setProjectAfter(projects.nextAfterProjectId);}}>›</button><button type="button" disabled={!visible || busy} onClick={() => setRefresh(value => value + 1)}><Icon name="refresh" size={16}/>重新同步</button></div>
    {projects && !projects.projects.length && <p className="pc-data-note">{projectSearch ? '没有匹配的授权工程。' : `当前账号没有可浏览${purpose === 'history' ? '历史' : '实时'}点位的工程。`}</p>}
    <div className="pc-data-body"><aside className="pc-data-tree" aria-label="通道目录"><h3><Icon name="layers" size={18}/>通道</h3><button className="pc-data-tree-all" type="button" aria-pressed={!channelKey} onClick={() => selectChannel('')} disabled={!projectId}><Icon name="grid" size={16}/>全部点位</button><div className="pc-data-tree-groups">{[...groups].map(([nodeId, list]) => <details key={nodeId} open><summary><Icon name="folder" size={16}/><span>节点 {nodeId}</span></summary>{list.map(channel => <button key={channel.channelKey} type="button" aria-pressed={channelKey === channel.channelKey} onClick={() => selectChannel(channel.channelKey)}><Icon name="link" size={15}/><span>{channel.name}{channel.archived && <small>历史通道</small>}</span></button>)}</details>)}{!groups.size && <p className="pc-data-muted">{channelBusy ? '读取通道中…' : projectId ? '暂无授权通道。未绑定点可在全部点位查看。' : '选择工程后显示通道。'}</p>}</div><div className="pc-data-tree-pages"><button type="button" disabled={!channelTrail.length || channelBusy} onClick={() => {setChannelAfter(channelTrail.at(-1));setChannelTrail(values => values.slice(0, -1));}}>上一页通道</button><button type="button" disabled={!channels?.nextAfterChannelKey || channelBusy} onClick={() => {setChannelTrail(values => [...values, channelAfter]);setChannelAfter(channels.nextAfterChannelKey);}}>下一页通道</button></div></aside>
      <main className="pc-data-main"><div className="pc-data-table-toolbar"><form onSubmit={event => {event.preventDefault();setRefresh(value => value + 1);setQuery(queryInput.trim());setExactPointId('');setChannelKey('');setAfter('');setTrail([]);}}><label className="pc-data-search"><Icon name="search" size={17}/><input aria-label="跨通道搜索点名" placeholder="跨通道搜索点名" value={queryInput} maxLength="128" onChange={event => setQueryInput(event.target.value)}/></label><button disabled={!projectId || busy} type="submit">搜索</button>{(query || exactPointId) && <button type="button" onClick={() => {setQuery('');setExactPointId('');setQueryInput('');setAfter('');setTrail([]);}}>清除</button>}</form><div><label>点位类型<select aria-label="筛选点位类型" value={pointKind} onChange={event => {setPointKind(event.target.value);setExactPointId('');setAfter('');setTrail([]);}}><option value="">全部</option><option value="signal">遥信</option><option value="measurement">遥测</option><option value="other">其他</option></select></label><span>{purpose === 'realtime' ? `${current} / ${pointRows.length} 点当前有效` : `${pointRows.length} 个授权点位`}</span><label>每页<select aria-label="点表每页行数" value={pageSize} onChange={event => {setPageSize(Number(event.target.value));setAfter('');setTrail([]);}}>{PAGE_SIZES.map(size => <option key={size} value={size}>{size}</option>)}</select></label></div></div>
        <p className={`pc-data-note${failure ? ' pc-data-error' : ''}`} role={failure ? 'alert' : 'status'}>{!visible ? '数据已暂停，返回页面后重新授权并同步。' : !projectId ? '按工程名称选择工程，浏览点位。' : note}</p>
        <div className={`pc-data-table${purpose === 'history' ? ' pc-data-history-directory' : ''}`}><table><thead><tr><th className="pc-data-check">对比</th><th>点位名称</th><th>{purpose === 'history' ? '点位类型' : '实时值 / 类型'}</th><th>单位</th>{purpose === 'realtime' ? <><th>质量</th><th>源时间</th><th>接收时间</th></> : <th>已有历史来源</th>}<th>{purpose === 'history' ? '目录状态' : '采集状态'}</th><th>操作</th></tr></thead><tbody>{pointRows.map(point => {const item = reading(point), state = purpose === 'realtime' ? item?.state : null, status = purpose === 'realtime' ? readingStatus(point, item) : ({active: '当前点位', archived: '历史点', disabled: '已停用', unbound: '未绑定', ambiguous: '来源冲突', calculated: '中心计算'})[point.sourceStatus];return <tr key={point.pointId} tabIndex="0" aria-label={`${point.name}，${status}`} onContextMenu={event => contextMenu(event, point)} onKeyDown={event => {if (event.key === 'ContextMenu' || event.shiftKey && event.key === 'F10') contextMenu(event, point);else if (event.key === 'Enter' && event.target === event.currentTarget) {event.preventDefault();setDetails(point);}}}>
          <td><input type="checkbox" aria-label={`对比 ${point.name}`} title={point.historySources.includes('realtime') ? '加入实时增量历史对比' : '此点没有可对比的实时增量历史，请使用单点历史'} checked={selected.some(item => item.pointId === point.pointId)} disabled={!point.canReadHistory || !point.historySources.includes('realtime') || selected.length >= 4 && !selected.some(item => item.pointId === point.pointId)} onChange={() => toggle(point)}/></td><td><button className="pc-data-point-name" type="button" onClick={() => setDetails(point)}>{point.name || point.pointId}</button>{point.metadataUnavailable && <small>名称资料缺失</small>}</td><td className="pc-data-value" data-current={status === '当前有效'}>{purpose === 'history' ? kindLabel(point.valueKind) : state ? <ValueDisplay value={state.point.value}/> : '—'}{purpose === 'realtime' && <small>{kindLabel(point.valueKind)}</small>}</td><td>{point.unit || '—'}</td>{purpose === 'realtime' ? <><td>{state ? <span className="pc-data-quality" data-tone={qualityTone(state.point.quality)}>{qualityLabel(state.point.quality)}</span> : '—'}</td><td title={state ? exactPointTime(state.point.sourceTime) : ''}>{state ? formatPointTime(state.point.sourceTime) : '—'}</td><td title={state ? exactPointTime(state.point.receivedTime) : ''}>{state ? formatPointTime(state.point.receivedTime) : '—'}</td></> : <td>{point.historySources.length ? point.historySources.map(source => source === 'events' ? '持久事件' : '实时增量').join(' / ') : '当前无已存记录'}</td>}<td><span className="pc-data-state" data-current={status === '当前有效'}>{status}</span></td><td><button type="button" disabled={!point.canReadHistory} title={point.canReadHistory ? '查看点位历史' : '当前账号没有历史权限'} onClick={event => showHistory([point], event.currentTarget)}><Icon name="history" size={15}/>历史</button></td>
        </tr>;})}</tbody></table>{!pointRows.length && <div className="pc-data-empty"><Icon name={purpose === 'history' ? 'history' : 'point'} size={34}/><strong>{busy ? '正在读取点位' : projectId ? '暂无点位' : '选择工程开始浏览'}</strong><span>{projectId ? '可切换通道，或按名称搜索全部授权点位。' : '无需输入工程、节点或逻辑点 ID。'}</span></div>}</div>
        <footer className="pc-data-table-foot"><div><button type="button" className="pc-data-primary" disabled={!selected.length} onClick={event => showHistory(selected, event.currentTarget)}><Icon name="history" size={16}/>历史对比 {selected.length ? `(${selected.length}/4)` : ''}</button>{selected.length > 0 && <button type="button" onClick={() => setSelected([])}>清除选择</button>}</div><div><button type="button" disabled={!trail.length || busy} onClick={() => {setAfter(trail.at(-1));setTrail(values => values.slice(0, -1));}}>上一页</button><span>第 {trail.length + 1} 页</span><button type="button" disabled={!usablePage?.nextAfterPointId || busy} onClick={() => {setTrail(values => [...values, after]);setAfter(usablePage.nextAfterPointId);}}>下一页</button></div></footer>
        {details && <section className="pc-data-details" aria-label="点位详情"><header><h3>{details.name} · 点位详情</h3><button type="button" aria-label="关闭点位详情" onClick={() => setDetails(null)}><Icon name="close" size={16}/></button></header>{details.sourceStatus==='calculated' && details.canReadRealtime && <CalculatedValue projectId={projectId} pointId={details.pointId} visible={context.visible} onSessionExpired={context.onSessionExpired}/>}<p>{details.sourceStatus === 'archived' ? '此点已从当前点表移除，历史记录仍可按权限查询。' : '当前已发布目录中的逻辑点。实时有效性以采集状态和质量为准。'}</p><button type="button" disabled={!details.canReadHistory} onClick={event => showHistory([details], event.currentTarget)}><Icon name="history" size={16}/>查看历史</button><details><summary>高级信息与稳定 ID</summary><dl><dt>工程 ID</dt><dd>{projectId}</dd><dt>逻辑点 ID</dt><dd>{details.pointId}<button type="button" onClick={() => {void globalThis.navigator.clipboard?.writeText(details.pointId).catch(() => {});}}>复制</button></dd><dt>元数据修订</dt><dd>{details.metadataRevisionId || '缺失'}</dd><dt>来源</dt><dd>{details.sources.length ? details.sources.map(source => <div key={JSON.stringify([source.nodeId, source.bindingId])}>{source.nodeId} / {source.channelId} / {source.bindingId} · {source.enabled ? '启用' : '停用'}</div>) : '无当前来源'}</dd></dl></details></section>}
      </main></div>
    {menu && <div className="pc-data-menu" ref={menuRef} role="menu" aria-label="点位操作" style={{left: menu.x, top: menu.y}}><button type="button" role="menuitem" disabled={!menu.point.canReadHistory} onClick={() => showHistory([menu.point], menu.target)}><Icon name="history" size={16}/>查看历史</button><button type="button" role="menuitem" onClick={() => {setDetails(menu.point);setMenu(null);menu.target?.focus();}}><Icon name="info" size={16}/>点位详情</button></div>}
    {purpose==='history'&&projectId&&visible&&<RetentionTaskPanel key={`retention:${context.actorUserId||''}:${projectId}`} projectId={projectId} actorUserId={context.actorUserId} csrfToken={context.csrfToken} points={pointRows} onAccessLost={accessLost}/>}
    {history && visible && <HistoryPanel csrfToken={context.csrfToken} actorUserId={context.actorUserId} key={`${projectId}:${history.map(point => point.pointId).join(',')}`} projectId={projectId} points={history} onClose={closeHistory} onAccessLost={accessLost} onReturnDevice={context.openPoint?.equipmentId&&context.openPoint.projectId===projectId?()=>context.onReturn?.(context.openPoint):undefined}/>}
  </section>;
}
