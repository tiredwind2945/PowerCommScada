import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {captureReceiveTimes} from './time-sort.mjs';
import {initialRealtimeOverview, publishedRuntimeChannel} from '../project/runtime-entry.mjs';
import {CurrentProjectState} from '../project/CurrentProject.jsx';
import {runtimeSelectedPoints} from '../forwarding/runtime-selection.mjs';
import {RuntimeStatus} from '../forwarding/RuntimeStatus.jsx';
import {PointDetailsContent} from './PointDetailsContent.jsx';
import {PointForwarding} from './PointForwarding.jsx';
import {ForwardChannelTree} from './ForwardChannelTree.jsx';
import {ForwardRuntimeOverview} from './ForwardRuntimeOverview.jsx';
import {createPortal} from 'react-dom';
import {CalculatedValue} from '../calculations/CalculatedValue.jsx';
import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {PointTypeTabs} from '../../shared/ui/PointTypeTabs.jsx';
import {Icon} from '../screens/ScreenUI.jsx';
import {createDataClient} from './client.mjs';
import {createLocalDataClient,localDestinationChannelId} from './local-client.mjs';
import {subscribeLocalPage} from './local-live.mjs';
import {subscribePage} from './live.mjs';
import {pollDirectory} from './poll.mjs';
import {readContinuousDirectory, virtualWindow, ROW_HEIGHT} from './continuous.mjs';
import {compactValueLabel, pageReferences, referenceKey, uniqueSource, readingStatus, qualityTone, valueLabel, kindLabel, qualityLabel, formatBeijingPointTime, exactPointTime, inputDate, historyRange, plotSamples} from './model.mjs';
import {sortPointDirectory} from './sort.mjs';
import {scanPointPages} from './page-index.mjs';
import {getCachedIndex,saveCachedIndex} from './index-cache.mjs';
import {channelDisplayName} from './directory-labels.mjs';
import {channelTreeObservation} from './channel-tree-model.mjs';
import './data.css';
import './central-prototype.css';
import '../../shared/ui/controls.css';

export function SimulationDataNotice({simulation, projectId, selectedProjectId, purpose, visible}) {
  if (!visible || purpose !== 'realtime' || !projectId || simulation?.simulatedInputDeclared !== true
      || simulation.projectId !== projectId || (selectedProjectId && selectedProjectId !== projectId)) return null;
  return <p className="pc-data-simulation" role="status">部署方声明：当前工程采集源为模拟测试，系统未验证采集来源。</p>;
}

function SortHeader({label, field, sort, onSort, className}) {
  const active = sort.key === field;
  const sortLabel = field === 'type' ? '点位类型' : label;
  return <th className={className} aria-sort={active ? sort.direction : 'none'}><button type="button" className="pc-data-sort" onClick={() => onSort(field)} title={`按${sortLabel}${active && sort.direction === 'ascending' ? '降序' : '升序'}排序`} aria-label={`${sortLabel}排序`}>{label}<span aria-hidden="true">{active ? sort.direction === 'ascending' ? '↑' : '↓' : '↕'}</span></button></th>;
}
export function ValueDisplay({value, compact = false, raw = false}) {
  const numeric = ['int64', 'uint64', 'float64', 'decimal'].includes(value?.kind);
  const single = value?.kind === 'singlePoint' && typeof value.value === 'boolean';
  const display = single ? (value.value ? '1' : '0')
    : compact && !raw ? compactValueLabel(value) : valueLabel(value);
  const title = single ? `单点原始值 ${display}` : valueLabel(value);
  return <span title={title} className={numeric ? 'pc-data-exact-number' : undefined}>{display}</span>;
}

function PointTime({time}) {
  const full = formatBeijingPointTime(time);
  const match = full.match(/^(\d{4}-\d{2}-\d{2}) (\d{2}:\d{2}:\d{2}\.\d{9}) UTC\+8(.*)$/);
  if (!match) return <span className="pc-data-time-empty">{full}</span>;
  return <span className="pc-data-time" title={`北京时间 ${full} · ${exactPointTime(time)}`} aria-label={full}><span>{match[2].replace(/(\.\d{3})0{6}$/, '$1')}</span>{match[1] !== inputDate().slice(0, 10) && <small>{match[1]}</small>}{match[3] && <small>{match[3].replace(/^ · /, '')}</small>}</span>;
}
export function ChannelDirectory({channels = [], channelKey, selectChannel, projectId, channelBusy, children}) {
  const groups = new Map();
  for (const channel of channels) {
    if (!groups.has(channel.nodeId)) groups.set(channel.nodeId, []);
    groups.get(channel.nodeId).push(channel);
  }
  return <aside className="pc-data-tree" aria-label="通道目录">
    <h3><Icon name="layers" size={18}/>采集通道</h3>
    <button className="pc-data-tree-all" type="button" aria-pressed={!channelKey} onClick={() => selectChannel('')} disabled={!projectId}><Icon name="grid" size={16}/>全部点位</button>
    <div className="pc-data-tree-groups">{[...groups].map(([nodeId, list], nodeIndex) => <details key={nodeId} open>
      <summary><Icon name="folder" size={16}/><span>{groups.size > 1 ? `采集节点 ${nodeIndex + 1}` : '采集节点'}</span><span className="pc-data-channel-count">{list.length}</span></summary>
      {list.map((channel, index) => <button key={channel.channelKey} type="button" title={channelDisplayName(channel, index, list.length)} aria-pressed={channelKey === channel.channelKey} onClick={() => selectChannel(channel.channelKey)}><Icon name="link" size={15}/><span>{channelDisplayName(channel, index, list.length)}{channel.archived && <small>历史通道</small>}</span></button>)}
    </details>)}{!groups.size && <p className="pc-data-muted">{channelBusy ? '读取通道中…' : projectId ? '暂无授权通道，未绑定点可在全部点位查看。' : '核验工程状态后显示通道。'}</p>}</div>
    {!!channels.length && <details className="pc-data-identifiers"><summary>查看完整标识</summary>{channels.map(channel => <dl key={channel.channelKey}><dt>{channelDisplayName(channel)}</dt><dd>节点：{channel.nodeId}</dd><dd>通道：{channel.channelId}</dd><dd>名称：{channel.name}</dd></dl>)}</details>}
    {children}
  </aside>;
}
function Scatter({samples, range, name}) {
  const plot = plotSamples(samples, range);
  if (!plot) return <p className="pc-data-muted">当前页没有可绘制的数值样本，其他类型请查看原始记录。</p>;
  return <figure className="pc-data-plot"><figcaption>{name} <span>数值原始样本 · 接收 / 计算时间</span></figcaption><svg viewBox="0 0 640 210" role="img" aria-label={`${name}数值历史散点图`}><line x1="48" y1="16" x2="48" y2="176"/><line x1="48" y1="176" x2="592" y2="176"/><text x="4" y="24">{String(plot.maximum)}</text><text x="4" y="174">{String(plot.minimum)}</text>{plot.points.map((point, index) => <circle key={index} cx={point.x} cy={point.y} r="3.5" data-tone={point.tone}><title>{point.label}</title></circle>)}<text x="48" y="200">起始时间</text><text x="530" y="200">结束时间</text></svg></figure>;
}
function RawHistory({series}) {
  return <div className="pc-data-history-table"><table><thead><tr>{['点位', '值 / 类型', '质量', '接收 / 计算时间', '记录来源 / 修订', '来源标识'].map(label => <th key={label}>{label}</th>)}</tr></thead><tbody>{series.flatMap(({pointId, name, samples}) => samples.map((sample, index) => <tr key={`${pointId}:${index}`}><td>{name}<small>{pointId}</small></td><td className="pc-data-value"><ValueDisplay value={sample.point.value}/><small>{kindLabel(sample.point.value?.kind)}</small></td><td><span className="pc-data-quality" data-tone={qualityTone(sample.point.quality)}>{qualityLabel(sample.point.quality)}</span></td><td title={exactPointTime(sample.point.receivedTime)}>{formatBeijingPointTime(sample.point.receivedTime)}</td><td>{sample.inputSource === 'calculated' ? '中心计算' : sample.inputSource === 'events' ? '持久事件' : '实时增量'}<small>{sample.configRevision}</small></td><td>{sample.sourceKind === 'calculated' ? '中心计算' : sample.nodeId}<small>序号 {sample.sequence}</small><details><summary>时标详情</summary><p>源时间（北京时间）：{sample.point.sourceTime ? formatBeijingPointTime(sample.point.sourceTime) : '未携带时标'}</p></details>{sample.sourceKind === 'calculated' && <details><summary>计算证据</summary><p>执行 {sample.executionId}</p><p>定义 {sample.definitionSha256}</p><p>依赖 {sample.dependencies.join('、')}</p>{sample.errorCode && <p>{sample.errorCode}</p>}<pre>{JSON.stringify(sample.evidence, null, 2)}</pre></details>}</td></tr>))}</tbody></table></div>;
}
export function HistoryPanel({projectId, points, onClose, onAccessLost,onReturnDevice,csrfToken,actorUserId,inline=false,pointPicker}) {
  const hasPoint = !!points[0]?.pointId;
  const [source, setSource] = useState(points.length > 1 ? 'realtime' : (['realtime','events'].includes(points[0].historyRecording) ? points[0].historyRecording : points[0].historySources[0]) || 'realtime');
  const [from, setFrom] = useState(inputDate(Date.now() - 3600000)), [through, setThrough] = useState(inputDate());
  const [mode, setMode] = useState('raw'), [bucketSeconds, setBucketSeconds] = useState(300), [gapSeconds, setGapSeconds] = useState(900);
  const [result, setResult] = useState(null), [range, setRange] = useState(null), [page, setPage] = useState(0), [busy, setBusy] = useState(false), [message, setMessage] = useState('');
  const sequence = useRef(0), abort = useRef(null), closeButton = useRef(null), callbacks = useRef({onClose, onAccessLost});
  callbacks.current = {onClose, onAccessLost};
  const client = useMemo(() => createDataClient({projectId,csrfToken}), [projectId,csrfToken]);
  async function query(next = false, explicitRange) {
    if (!hasPoint) {setMessage('请先选择点位。');return;}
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
      setMessage(body.aggregationBuckets ? `完整扫描 ${body.scannedCount} 条 · ${body.aggregationBuckets.length} 桶 · ${count} 条首尾/极值代表样本` : count ? `${count} 条原始记录${truncated ? ' · 时间窗内还有记录' : ' · 已到时间窗末尾'}` : '此来源和时间范围内没有记录。');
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
    if (!inline) {closeButton.current?.focus();void query();}
    const keyboard = event => {if (event.key === 'Escape') {event.preventDefault();callbacks.current.onClose();}};
    if (!inline) globalThis.document.addEventListener('keydown', keyboard);
    return () => {sequence.current++;abort.current?.abort();if (!inline) globalThis.document.removeEventListener('keydown', keyboard);};
  }, []);
  function clearResult() {sequence.current++;abort.current?.abort();setBusy(false);setResult(null);setPage(0);setMessage('时间或来源已改变，请重新查询。');}
  function quick(hours) {const now = Date.now();setFrom(inputDate(now - hours * 3600000));setThrough(inputDate(now));clearResult();}
  const series = result ? points.length === 1 ? [{pointId: points[0].pointId, name: points[0].name, samples: result.samples}] : result.series.map(item => ({...item, name: points.find(point => point.pointId === item.pointId)?.name || item.pointId})) : [];
  const hasSamples = series.some(item => item.samples.length);
  return <aside className={`pc-data-history${inline?' pc-data-history--inline':''}`} role={inline?'region':'dialog'} aria-label={points.length > 1 ? '多点历史对比' : `${points[0].name}历史`}>
    {(!inline || !pointPicker) && <><header><div><span className="pc-data-eyebrow">历史查询</span><h3>{points.length > 1 ? `${points.length} 个点位历史对比` : points[0].name}</h3></div><div>{onReturnDevice&&<button type="button" onClick={onReturnDevice}>返回设备详情</button>}<button ref={closeButton} type="button" aria-label={inline?"更换点位":"关闭历史侧栏"} onClick={onClose}>{inline?"更换点位":<Icon name="close"/>}</button></div></header><p className="pc-history-subtitle">按时间范围查看点位记录与变化趋势</p></>}
    {hasPoint && points.length === 1 && <p className="pc-data-note" role="status">{points[0].historyRecording === 'unsupported' ? '当前工程不支持新增历史记录；已有历史仍可查询。请检查业务类型和留史点数上限。' : points[0].historyRecording === 'disabled' ? '当前点位未开启历史记录。已有历史仍可查询；开启并发布后才开始记录。' : ['realtime','events'].includes(points[0].historyRecording) ? `已发布配置已开启${points[0].historyRecording === 'events' ? '事件' : '采集'}历史记录。此状态表示配置已启用，实际留存以查询结果为准。` : '历史记录策略状态暂未取得；查询结果仅代表所选时间范围。'}</p>}
    <form className="pc-data-history-form" onSubmit={event => {event.preventDefault();void query();}}>
      <div className="pc-history-form-heading"><h4>查询条件</h4><span>北京时间 UTC+8</span></div>
      <label className="pc-history-source-field">记录来源<select aria-label="历史记录来源" value={source} disabled={points.length > 1} onChange={event => {setSource(event.target.value);clearResult();}}><option value="realtime">采集 / 计算历史</option><option value="events">持久事件历史</option></select></label>
      <label>起始时间<input type="datetime-local" step="1" aria-label="历史起始时间" value={from} onChange={event => {setFrom(event.target.value);clearResult();}} required/></label>
      <label>结束时间<input type="datetime-local" step="1" aria-label="历史结束时间" value={through} onChange={event => {setThrough(event.target.value);clearResult();}} required/></label>
      {pointPicker}
      <div className="pc-data-history-actions"><button type="button" onClick={() => quick(1)}>最近 1 小时</button><button type="button" onClick={() => quick(24)}>最近 24 小时</button><button className="pc-data-primary" type="submit" disabled={busy || !hasPoint}><Icon name="search" size={16}/>{busy ? "查询中…" : "查询历史"}</button></div>
      {points.length === 1 && source === 'realtime' && <details className="pc-history-query-advanced"><summary>高级查询设置</summary><label>查询方式<select aria-label="历史查询方式" value={mode} onChange={event => {setMode(event.target.value);clearResult();}}><option value="raw">原始分页</option><option value="aggregate">大窗分桶</option></select></label>{mode === 'aggregate' && <><label>分桶秒数<input aria-label="聚合分桶秒数" type="number" min="1" max="2678400" value={bucketSeconds} onChange={event => {setBucketSeconds(Number(event.target.value));clearResult();}}/></label><label>断点间隔秒数<input aria-label="聚合断点间隔秒数" type="number" min="1" max="315360000" value={gapSeconds} onChange={event => {setGapSeconds(Number(event.target.value));clearResult();}}/></label></>}</details>}
    </form>
    {points.length > 1 && <p className="pc-data-muted">对比使用实时增量历史，总预算 100 条，按点均分；持久事件历史请单点查询。</p>}
    <p className="pc-data-note" role="status">{message}{page > 0 && ` · 第 ${page} 页`}</p>
    {result?.retainedFrom && <p className="pc-data-note">历史保留起点：{formatBeijingPointTime(result.retainedFrom)}。此前记录已按已确认策略清理，不代表此前没有发生变化。</p>}
    {inline && !result && !message && <><div className="pc-history-results-heading"><h4>查询结果</h4></div><div className="pc-history-empty pc-central-history-empty"><Icon name="history" size={28}/><strong>{hasPoint?'选择时间后查询':'选择点位和时间后查询'}</strong></div></>}
    {result && <section className="pc-history-results" aria-label="历史查询结果"><div className="pc-history-results-heading"><h4>查询结果</h4><span>{series.reduce((sum, item) => sum + item.samples.length, 0)} 条{result.aggregationBuckets ? "代表样本" : "当前页记录"} · 北京时间 UTC+8</span></div>{hasSamples && <><div className="pc-data-legend"><span data-tone="good">良好</span><span data-tone="suspect">可疑 / 测试 / 替代</span><span data-tone="bad">无效 / 陈旧</span></div>{series.map(item => <Scatter key={item.pointId} samples={item.samples} range={range} name={item.name}/>)}</>}{!hasSamples && <div className="pc-history-empty"><span className="pc-history-empty-icon"><Icon name="history" size={28}/></span><h4>此时间范围暂无历史记录</h4><p>可调整时间范围或切换记录来源后重试。</p></div>}{result.aggregationBuckets && <div className="pc-data-history-table"><table><thead><tr><th>桶起始（接收时间）</th><th>原始记录数</th><th>质量/来源/类型分段</th></tr></thead><tbody>{result.aggregationBuckets.map((bucket, index) => <tr key={index}><td>{formatBeijingPointTime(bucket.from)}</td><td>{bucket.missing ? '缺测' : bucket.count}</td><td>{bucket.segments.length}</td></tr>)}</tbody></table></div>}{hasSamples && <h4>{result.aggregationBuckets ? '首尾/极值原样本（分段独立）' : '原始记录'}</h4>}{series.some(item => item.samples.length) ? <RawHistory series={series}/> : null}<div className="pc-data-history-actions">{points.length === 1 && <button type="button" disabled={busy || !range} onClick={() => void exportSnapshot()}>导出完整原始查询（JSON）</button>}{result.nextAfter && <button type="button" disabled={busy} onClick={() => void query(true)}>下一页</button>}{result.truncated && !result.nextAfter && <span>请缩小时间范围查看其他记录。</span>}</div></section>}
    <details className="pc-history-help"><summary>查询说明</summary><p>采集按接收时间、中心计算按计算时间查询。图表仅展示当前页数值样本，缺测处不连线；记录时间以北京时间显示。</p></details>
  </aside>;
}

function PointDetailsFrame({children, pointId, onClose}) {
  const frame = useRef(null), callback = useRef(onClose);
  callback.current = onClose;
  useEffect(() => {
    const previous = globalThis.document.activeElement;
    frame.current?.querySelector('button')?.focus();
    const key = event => {if (event.key === 'Escape') {event.preventDefault();callback.current();}};
    globalThis.document.addEventListener('keydown', key);
    return () => {globalThis.document.removeEventListener('keydown', key);if (previous?.isConnected) previous.focus();};
  }, [pointId]);
  return <aside className="pc-data-detail-drawer" ref={frame} role="dialog" aria-label="点位详情侧栏">{children}</aside>;
}

function ChannelSummary({target, runtime, inputs, configuration}) {
  const [now,setNow]=useState(()=>performance.now());
  useEffect(()=>{const timer=setInterval(()=>setNow(performance.now()),1000);return()=>clearInterval(timer);},[]);
  const destination=target.destinationId ? configuration?.destinations?.find(item=>item.destinationId===target.destinationId) || {destinationId:target.destinationId} : undefined;
  const {summary}=channelTreeObservation({nodeId:target.nodeId,channelId:target.channelId,destination,runtime,inputs,now});
  return <div className="pc-data-channel-meta" aria-label="通道信息"><span>{summary.address}</span><span>{summary.recentLabel} {summary.recentValue}</span></div>;
}

function HistoryDirectory({enabled,hidden,children}) {
  return enabled ? <div hidden={hidden}>{children}</div> : <>{children}</>;
}

export function DataBrowser({context}) {
  const typeTabsId = useId();
  const purpose = context.mode === 'history' ? 'history' : 'realtime';
  const sharedRealtime = ['forward','auxiliary','central'].includes(context.business) && purpose === 'realtime';
  const pagedRealtime = sharedRealtime;
  const centralHistory = context.business === 'central' && purpose === 'history';
  const pagedCatalog = pagedRealtime || (context.business === 'central' && purpose === 'history');
  const rowHeight = sharedRealtime ? 44 : ROW_HEIGHT;
  const [targetFilter,setTargetFilter]=useState(null);
  const [pageIndex,setPageIndex]=useState(null),[indexEvidence,setIndexEvidence]=useState(null);
  const indexActions=useRef(null);
  const [publishedForwarding,setPublishedForwarding]=useState(null);
  const [runtimeSnapshot,setRuntimeSnapshot]=useState(null),[inputConfiguration,setInputConfiguration]=useState(null);
  const [localChannelStates,setLocalChannelStates]=useState(null);
  const [runtimeDetailRequest,setRuntimeDetailRequest]=useState(null);
  const [foreground, setForeground] = useState(!globalThis.document.hidden);
  const [projects, setProjects] = useState(null), [projectId, setProjectId] = useState(context.projectId || ''), [projectName, setProjectName] = useState(context.projectName || ''), [projectQuery, setProjectQuery] = useState(''), [projectSearch, setProjectSearch] = useState(''), [projectAfter, setProjectAfter] = useState(''), [projectTrail, setProjectTrail] = useState([]);
  const currentRevisionId = context.activeRevisionId || projects?.projects.find(project=>project.projectId===projectId)?.activeRevisionId;
  const [channels, setChannels] = useState(null), [channelKey, setChannelKey] = useState(''), [channelAfter, setChannelAfter] = useState(''), [channelTrail, setChannelTrail] = useState([]);
  const [channelError,setChannelError]=useState('');
  const [pointPage, setPointPage] = useState(null), [queryInput, setQueryInput] = useState(''), [query, setQuery] = useState(''), [pointKind, setPointKind] = useState(''), [exactPointId, setExactPointId] = useState(''), [readings, setReadings] = useState({});
  const [runtimeOverview,setRuntimeOverview]=useState(()=>initialRealtimeOverview(context));
  const [compareMode, setCompareMode] = useState(false), [directoryOpen, setDirectoryOpen] = useState(null);
  const [overviewOpen, setOverviewOpen] = useState(false);
  const [selected, setSelected] = useState([]), [details, setDetails] = useState(null), [history, setHistory] = useState(null), [menu, setMenu] = useState(null), [refresh, setRefresh] = useState(0), [note, setNote] = useState(''), [failure, setFailure] = useState(false), [busy, setBusy] = useState(false), [projectBusy, setProjectBusy] = useState(false), [channelBusy, setChannelBusy] = useState(false);
  const [projectError, setProjectError] = useState(null);
  const knownUnpublished = !!(sharedRealtime && projects?.projects.some(project => project.projectId === projectId && !project.activeRevisionId));
  const centralEmpty = sharedRealtime && context.visible && !projectBusy && !projectError && !failure && projects &&
    ((!projectId && !projectSearch && !projectAfter && projects.projects.length === 0 && !projects.nextAfterProjectId) || knownUnpublished);
  const restoredSelection = useRef('');
  const [pageCursor,setPageCursor]=useState(null);
  const pageKey=JSON.stringify([projectId,purpose,channelKey,targetFilter?.destinationId,query,pointKind,exactPointId,refresh,context.actorUserId,context.epoch]);
  const pagePosition=pageCursor?.key===pageKey?pageCursor:{key:pageKey,after:'',trail:[],revision:null};
  const pointAfter=pagedCatalog?pagePosition.after:'';
  const pageRevision=pagedCatalog?pagePosition.revision:null;
  const pointPageKey=JSON.stringify([pageKey,pointAfter,pageRevision]);
  const [sort, setSort] = useState({key:'ordinal', direction:'ascending'});
  const [timeSnapshot,setTimeSnapshot]=useState(null),[timeSortMessage,setTimeSortMessage]=useState('');
  function changeSort(key) {setTimeSnapshot(null);setTimeSortMessage('');setSort(current => ({key, direction:current.key === key && current.direction === 'ascending' ? 'descending' : 'ascending'}));setScrollTop(0);if (tableViewport.current) tableViewport.current.scrollTop = 0;setMenu(null);}
  const searchTimer = useRef(null);
  useEffect(() => () => clearTimeout(searchTimer.current), [projectId, purpose]);
  const [scrollTop, setScrollTop] = useState(0);
  const tableViewport = useRef(null);
  const [viewportHeight, setViewportHeight] = useState(620);
  useEffect(() => {
    if (!context.visible || purpose !== 'realtime') return;
    const viewport = tableViewport.current;
    if (!viewport) return;
    const app = viewport.closest('.pc-data-app');
    const main = viewport.closest('.pc-data-main') || viewport.closest('.pc-central-realtime');
    const footer = main?.querySelector('.pc-data-table-foot, .pc-table-pagination');
    let frame;
    const measure = () => {
      cancelAnimationFrame(frame);
      frame = requestAnimationFrame(() => {
        const top = viewport.getBoundingClientRect().top + window.scrollY;
        const bottomSpace = sharedRealtime ? 0 : 42;
        const height = Math.min(1800, Math.max(240, Math.floor(window.innerHeight - top - (footer?.getBoundingClientRect().height || 60) - bottomSpace)));
        setViewportHeight(height);
        viewport.style.height = `${height}px`;
      });
    };
    const observer = new ResizeObserver(measure);
    for (const element of [app, footer, app?.parentElement]) if (element) observer.observe(element);
    window.addEventListener('resize', measure);measure();
    return () => {observer.disconnect();window.removeEventListener('resize',measure);cancelAnimationFrame(frame);viewport.style.height='';};
  }, [context.visible, purpose, runtimeOverview, centralEmpty, projectError, !!projects]);
  useEffect(() => {
    if (!context.visible || !sharedRealtime || runtimeOverview) return;
    const viewport=tableViewport.current, toolbar=viewport?.closest('.pc-central-realtime')?.querySelector('.oc-realtime-overview');
    if(!viewport||!toolbar)return;
    let frame;
    const measure=()=>{cancelAnimationFrame(frame);frame=requestAnimationFrame(()=>{
      const box=viewport.getBoundingClientRect(),scale=viewport.offsetHeight?box.height/viewport.offsetHeight:1;
      const overlap=Math.max(0,(toolbar.getBoundingClientRect().bottom-box.top)/scale);
      const headHeight=(viewport.querySelector('thead')?.getBoundingClientRect().height||0)/scale;
      viewport.style.setProperty('--pc-table-header-offset',`${Math.min(overlap,Math.max(0,viewport.clientHeight-headHeight))}px`);
    });};
    const observer=new ResizeObserver(measure);observer.observe(toolbar);observer.observe(viewport);
    window.addEventListener('scroll',measure,{passive:true});window.addEventListener('resize',measure);measure();
    return()=>{cancelAnimationFrame(frame);observer.disconnect();window.removeEventListener('scroll',measure);window.removeEventListener('resize',measure);viewport.style.removeProperty('--pc-table-header-offset');};
  },[context.visible,sharedRealtime,runtimeOverview,centralEmpty,projectError,!!projects]);
  const callbacks = useRef(context), projectRef = useRef(projectId), pointRef = useRef(pointPage), historyReturn = useRef(null), menuRef = useRef(null), openNonce = useRef(null), pendingOpen = useRef(null);
  callbacks.current = context;projectRef.current = projectId;pointRef.current = pointPage;
  // Window/tab visibility does not end the current realtime view or its socket.
  // Route changes and authority epochs still dispose the view as before.
  const visible = context.visible && (purpose === 'realtime' || foreground);
  const localRefreshKey=context.localForward?`${context.visible}:${refresh}`:'';
  const clientProjectId=context.localForward?'':projectId;
  const client = useMemo(() => context.localForward?createLocalDataClient():createDataClient({projectId:clientProjectId, purpose}), [clientProjectId, purpose,context.localForward,localRefreshKey]);
  const remoteProjectClient = useMemo(() => createDataClient({purpose}), [purpose]);
  const projectClient = context.localForward ? client : remoteProjectClient;
  useEffect(() => {
    if (typeof context.projectId === 'string' && context.projectId !== projectRef.current) {
      setProjectId(context.projectId);setProjectName(context.projectName || '');
    }
  }, [context.projectId, context.projectName]);
  function accessLost(reason) {
    setReadings({});setPointPage(null);setIndexEvidence(null);setPageIndex(null);setChannels(null);setProjects(null);setDetails(null);setHistory(null);setSelected([]);setFailure(true);setNote(reason.status === 403 ? '当前授权已变化，请重新读取授权目录。' : reason.message);
    if (reason.status === 401) callbacks.current.onSessionExpired?.();
  }
  useEffect(() => {
    if (purpose === 'realtime') return;
    const change = () => {setForeground(!globalThis.document.hidden);setReadings({});setHistory(null);setDetails(null);};
    globalThis.document.addEventListener('visibilitychange', change);
    return () => globalThis.document.removeEventListener('visibilitychange', change);
  }, [purpose]);
  useEffect(() => {
    if (!visible) {setProjects(null);setPointPage(null);setChannels(null);setReadings({});setHistory(null);setDetails(null);return;}
    let stopped = false;const controller = new AbortController();setProjectBusy(true);setProjectError(null);setProjects(null);
    void projectClient.projects({q: projectSearch, afterProjectId: projectAfter, limit: 32}, controller.signal).then(body => {
      if (stopped) return;setProjects(body);if (!projectRef.current) setFailure(false);
      if (!projectRef.current && body.projects.length === 1 && !body.nextAfterProjectId && !projectAfter) chooseProject(body.projects[0]);
    }).catch(reason => {if (!stopped) {setProjectError({status:reason.status,message:reason.status === 403 ? (sharedRealtime ? '无法核验实时工程的数据访问范围，请检查工程发布状态和账号权限。' : centralHistory ? '无法核验历史工程的数据访问范围，请检查工程发布状态和账号权限。' : '当前授权已变化，请重新读取授权目录。') : reason.message || '工程目录读取失败。'});setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);}}).finally(() => {if (!stopped) setProjectBusy(false);});
    return () => {stopped = true;controller.abort();};
  }, [projectClient, projectSearch, projectAfter, refresh, visible]);
  useEffect(() => {setChannelKey('');setChannelAfter('');setChannelTrail([]);if (pendingOpen.current?.projectId !== projectId) {setQuery('');setQueryInput('');setExactPointId('');}setSelected([]);setDetails(null);setHistory(null);setPointPage(null);setReadings({});setMenu(null);}, [projectId, purpose]);
  useEffect(() => {
    setScrollTop(0);if (tableViewport.current) tableViewport.current.scrollTop = 0;
    setPointPage(null);setReadings({});setSelected([]);setDetails(null);setHistory(null);setMenu(null);
    if (!projectId || !visible || runtimeOverview || knownUnpublished || targetFilter && targetFilter.revisionId !== currentRevisionId) {setBusy(false);return;}
    const controller = new AbortController();setBusy(true);setFailure(false);setNote('正在读取已发布点表…');
    const stop = pollDirectory(async (isActive, initial) => {
      try {
        const fields = exactPointId ? {projectId, exactPointId} : {projectId, channelKey, q: query, pointKind,...(targetFilter?.destinationId?{destinationId:targetFilter.destinationId}:{})};
        const body = pagedCatalog
          ? await client.points({...fields,limit:100,...(exactPointId?{}:{afterPointId:pointAfter,...(pagedRealtime?{order:'source'}:{})}),...((pageRevision||sharedRealtime&&currentRevisionId)?{expectedActiveRevisionId:pageRevision||currentRevisionId}:{})},controller.signal)
          : await readContinuousDirectory(client, fields, controller.signal, isActive);
        if (!isActive() || !body) return;
        const taggedBody={...body,__pageKey:pointPageKey};
        if (context.localForward || JSON.stringify(taggedBody) !== JSON.stringify(pointRef.current)) {setReadings({});setPointPage(taggedBody);setSelected([]);setDetails(null);setHistory(null);}
        const reference = pendingOpen.current;
        if (reference?.projectId === projectId) {
          pendingOpen.current = null;
          const point = body.points.find(point => point.pointId === reference.pointId);
          if (!point) throw new Error('此图元点位不在当前授权目录中。');
          setDetails(point);if ((reference.history || purpose === 'history') && point.canReadHistory) setHistory([point]);
        }
        if (initial) setNote(body.points.length ? purpose === 'realtime' ? '本页点位实时同步；选择点位可查看详情或历史。' : '历史目录包含当前和已停用点位，选择点位查询记录。' : '没有符合当前权限和筛选条件的点位。');
        setFailure(false);
      } catch (reason) {if (isActive()) {setPointPage(null);setReadings({});setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);}}
      finally {if (isActive()) setBusy(false);}
    }, globalThis, purpose === 'history' ? 60000 : 0, () => !globalThis.document.hidden);
    return () => {stop();controller.abort();};
  }, [client, projectId, purpose, channelKey, targetFilter?.destinationId, targetFilter?.revisionId, currentRevisionId, query, pointKind, exactPointId, refresh, visible, pagedCatalog, sharedRealtime, runtimeOverview, knownUnpublished, pointAfter, pageRevision]);
  const pointRevisionId = pointPage?.projectId === projectId && pointPage.purpose === purpose ? pointPage.activeRevisionId : null;
  const activeRevisionId = sharedRealtime ? (channels?.projectId===projectId&&channels.activeRevisionId===currentRevisionId?channels.activeRevisionId:null) : pointRevisionId;
  useEffect(()=>{
    if(!context.localForward||!visible||!currentRevisionId)return;
    let stopped=false,timer;const abort=new AbortController();setLocalChannelStates(null);
    const load=async()=>{try{
      const snapshot=await client.configuration(abort.signal);if(stopped||`local-g${snapshot.generation}`!==currentRevisionId)return;
      const inputs={projectId,revisionId:currentRevisionId,channels:snapshot.configuration.channels.map(c=>({id:c.id,nodeId:'local-node',enabled:c.enabled,protocol:c.protocol,settings:{remoteAddress:c.address,port:c.port,commonAddress:c.commonAddress}}))};
      const destinations=snapshot.configuration.destinations.map(d=>({destinationId:d.id,nodeId:'local-node',name:d.name,enabled:d.enabled,protocol:d.protocol,[d.protocol]:d.protocol==='udpSender'?{remoteAddress:d.address,remotePort:d.port}:{listenAddress:d.address,port:d.port,commonAddress:d.commonAddress}}));
      setInputConfiguration(inputs);setPublishedForwarding({projectId,revisionId:currentRevisionId,configuration:{destinations}});
      const sourceIds=(channels?.channels||[]).map(c=>c.channelId);
      const outputIds=await Promise.all(destinations.map(async d=>({destinationId:d.destinationId,channelId:await localDestinationChannelId(d.destinationId)})));
      const ids=[...new Set([...sourceIds,...outputIds.map(d=>d.channelId)])],states=[];
      for(let offset=0;offset<ids.length;offset+=256)states.push(...(await client.channelsStatus(ids.slice(offset,offset+256),snapshot)).channels);
      if(!stopped){const byId=new Map(states.map(c=>[c.id,c.state]));setLocalChannelStates({observedAt:performance.now(),states:Object.fromEntries([...sourceIds.map(id=>[`input:${id}`,byId.get(id)||'unavailable']),...outputIds.map(d=>[`output:${d.destinationId}`,byId.get(d.channelId)||'unavailable'])])});}
    }catch{if(!stopped)setLocalChannelStates(null);}finally{if(!stopped)timer=window.setTimeout(load,2000);}};
    void load();return()=>{stopped=true;abort.abort();window.clearTimeout(timer);};
  },[context.localForward,visible,currentRevisionId,client,projectId,channels]);
  useEffect(() => {
    setChannels(null);setChannelError('');if (!projectId || !visible || knownUnpublished) return;
    let stopped = false;const controller = new AbortController();setChannelBusy(true);
    void client.channels({projectId, afterChannelKey: channelAfter, expectedActiveRevisionId: sharedRealtime?currentRevisionId:pointRevisionId, limit: 100}, controller.signal).then(body => {if (!stopped) setChannels(body);}).catch(reason => {if (!stopped) {setChannelError(reason.message||'通道目录读取失败。');setFailure(true);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);if (reason.status === 409) setRefresh(value => value + 1);}}).finally(() => {if (!stopped) setChannelBusy(false);});
    return () => {stopped = true;controller.abort();};
  }, [client, projectId, purpose, channelAfter, sharedRealtime, currentRevisionId, sharedRealtime?null:pointRevisionId, refresh, visible, knownUnpublished]);
  const usablePage = visible && pointPage?.projectId === projectId && pointPage.purpose === purpose && pointPage.__pageKey===pointPageKey && !runtimeOverview ? pointPage : null;
  const cacheKey=JSON.stringify([projectId,purpose,channelKey,targetFilter?.destinationId||'',query,pointKind,activeRevisionId]);
  const indexKey=JSON.stringify([pageKey,activeRevisionId]);
  const currentPageFingerprint=usablePage?.activeRevisionId===activeRevisionId?usablePage?.indexFingerprint:'';
  const fingerprint=currentPageFingerprint || (indexEvidence?.key===indexKey ? indexEvidence.fingerprint : '');
  useEffect(()=>{if(currentPageFingerprint)setIndexEvidence({key:indexKey,fingerprint:currentPageFingerprint});},[indexKey,currentPageFingerprint]);
  const singlePage=usablePage && usablePage.activeRevisionId===activeRevisionId && !pointAfter && !usablePage.nextAfterPointId;
  const usableIndex=singlePage ? {count:usablePage.points.length,cursors:[''],complete:true}
    : (pageIndex?.key===indexKey && pageIndex.fingerprint===fingerprint ? pageIndex : null);
  useEffect(()=>{
    setPageIndex(null);
    if(!pagedRealtime||!visible||runtimeOverview||!projectId||!activeRevisionId||exactPointId||!fingerprint)return;
    let storage;if(!context.localForward)try {storage=globalThis.sessionStorage;} catch {}
    const cached=getCachedIndex(storage,context.actorUserId,cacheKey,fingerprint);
    if(cached){setPageIndex({key:indexKey,...cached});return;}
    const controller=new AbortController();
    const fields={projectId,channelKey,q:query,pointKind,order:'source',...(targetFilter?.destinationId?{destinationId:targetFilter.destinationId}:{})};
    let scanning=false,target=null;
    async function load(page=null){
      if(page!==null)target=page;
      if(scanning)return;
      scanning=true;
      const pending={key:indexKey,cursors:[''],count:0,complete:false,fingerprint};
      setPageIndex(pending);
      try {
        const result=await scanPointPages({client,fields,revision:activeRevisionId,fingerprint,signal:controller.signal});
        if(controller.signal.aborted)return;
        saveCachedIndex(storage,context.actorUserId,cacheKey,result);
        const destination=target==='last'?result.cursors.length:target;
        const navigationError=destination>result.cursors.length?`请输入 1–${result.cursors.length} 的页码。`:'';
        setPageIndex({key:indexKey,...result,navigationError});
        if(destination!==null&&!navigationError)setPageCursor({key:pageKey,after:result.cursors[destination-1],trail:result.cursors.slice(0,destination-1),revision:activeRevisionId});
      } catch(reason) {
        if(controller.signal.aborted)return;
        setPageIndex({...pending,error:reason.message||'分页统计失败'});
        if([401,403].includes(reason.status))accessLost(reason);
        else if(reason.status===409)setRefresh(value=>value+1);
      } finally {scanning=false;target=null;}
    }
    indexActions.current={key:indexKey,fingerprint,load,cancelNavigation(){target=null;}};
    if(client.completePointIndex)void load();
    return ()=>{indexActions.current=null;controller.abort();};
  },[client,indexKey,cacheKey,fingerprint,pagedRealtime,visible,runtimeOverview,projectId,activeRevisionId,exactPointId,context.actorUserId]);
  const filteredDirectory=useMemo(()=>{
    const points=usablePage?.points||[];
    return targetFilter?.destinationId ? (targetFilter.revisionId===activeRevisionId?points:[]) : runtimeSelectedPoints(points,targetFilter,activeRevisionId);
  },[usablePage,targetFilter,activeRevisionId]);
  const pageNumber=pagePosition.trail.length+1;
  useEffect(()=>{
    if(sort.key!=='receivedTime'||!usablePage||!visible){setTimeSnapshot(null);if(!visible||!usablePage)setTimeSortMessage('');return;}
    const controller=new AbortController();let stopped=false;
    setTimeSortMessage('');
    void captureReceiveTimes({client,projectId,revisionId:activeRevisionId,points:filteredDirectory,signal:controller.signal}).then(times=>{
      if(!stopped)setTimeSnapshot({page:usablePage,sort,times});
    }).catch(reason=>{if(!stopped&&reason.name!=='AbortError'){setTimeSnapshot(null);setSort({key:'ordinal',direction:'ascending'});setTimeSortMessage(`接收时间排序失败：${reason.message||'读取失败'}。`);if([401,403].includes(reason.status))accessLost(reason);}});
    return ()=>{stopped=true;controller.abort();};
  },[client,projectId,activeRevisionId,usablePage,filteredDirectory,sort,visible]);
  const sortedPoints = useMemo(() => sortPointDirectory(filteredDirectory, sort.key==='receivedTime' && (timeSnapshot?.page!==usablePage||timeSnapshot?.sort!==sort) ? {key:'ordinal'} : sort, pagedCatalog ? (pageNumber-1)*100 : 0, timeSnapshot?.times), [filteredDirectory, sort, pagedCatalog, pageNumber, timeSnapshot, usablePage]);
  const windowRange = sharedRealtime ? {start:0,end:filteredDirectory.length} : virtualWindow(filteredDirectory.length, scrollTop, viewportHeight, rowHeight);
  useEffect(()=>{setScrollTop(0);if(tableViewport.current)tableViewport.current.scrollTop=0;},[targetFilter]);
  useEffect(()=>{setTargetFilter(null);},[projectId]);
  function navigatePage(target){
    const actions=indexActions.current;
    if(actions?.key===indexKey&&actions.fingerprint===fingerprint)actions.cancelNavigation();
    if(usableIndex?.navigationError)setPageIndex({...pageIndex,navigationError:''});
    const page=target==='last'?usableIndex?.cursors.length:target;
    if(target==='last'&&!usableIndex?.complete){requestIndex(target);return;}
    if(page===pageNumber)return;
    if(page===1){setPageCursor({...pagePosition,after:'',trail:[],revision:activeRevisionId});return;}
    if(usableIndex?.complete&&page<=usableIndex.cursors.length){setPageCursor({...pagePosition,after:usableIndex.cursors[page-1],trail:usableIndex.cursors.slice(0,page-1),revision:activeRevisionId});return;}
    if(page===pageNumber-1){const trail=pagePosition.trail.slice();const after=trail.pop();setPageCursor({...pagePosition,after,trail});}
    else if(page===pageNumber+1&&usablePage?.nextAfterPointId)setPageCursor({...pagePosition,after:usablePage.nextAfterPointId,trail:[...pagePosition.trail,pagePosition.after],revision:usablePage.activeRevisionId});
    else if(!usableIndex?.complete)requestIndex(target);
  }
  function requestIndex(target=null){
    const actions=indexActions.current;
    if(!usableIndex?.complete&&usablePage&&actions?.key===indexKey&&actions.fingerprint===fingerprint)void actions.load(target);
  }
  const indexStatus=usableIndex?.error?'页数统计失败':usableIndex?'正在统计总页数…':'总页数未统计';
  function showRuntimePoints(target){
    setRuntimeOverview(false);
    const key=target.destinationId?'':target.channelKey||channels?.channels.find(c=>c.nodeId===target.nodeId&&c.channelId===target.channelId)?.channelKey;
    if(!target.destinationId&&!key){setFailure(true);setNote('无法核验采集通道，请刷新目录。');return;}
    const next={...target,revisionId:target.revisionId||activeRevisionId,channelKey:key||''};
    if(!context.localForward)try {globalThis.sessionStorage?.setItem(`forward-runtime:${projectId}:${next.revisionId}`,JSON.stringify({channelKey:next.channelKey,destinationId:next.destinationId||''}));} catch {}
    setTargetFilter(next);setDirectoryOpen(false);setDetails(null);setChannelKey(key||'');setQuery('');setQueryInput('');setExactPointId('');setPointKind('');
  }
  function showOverview(){setRuntimeOverview(true);try {globalThis.sessionStorage?.removeItem(`forward-runtime:${projectId}:${currentRevisionId}`);} catch {}setTargetFilter(null);setChannelKey('');setQuery('');setQueryInput('');setExactPointId('');setPointKind('');setDetails(null);}
  useEffect(()=>{if(['forward','auxiliary'].includes(context.business)&&context.refreshVersion)setRuntimeOverview(false);},[context.business,context.refreshVersion]);
  useEffect(()=>{if(sharedRealtime&&visible&&context.overviewRequest){restoredSelection.current=`forward-runtime:${projectId}:${currentRevisionId}`;showOverview();}},[context.overviewRequest,sharedRealtime,visible,projectId,currentRevisionId]);
  useEffect(()=>{if(!sharedRealtime||!visible)return;const overview=()=>showOverview();globalThis.addEventListener('powercomm:forward-runtime-overview',overview);return()=>globalThis.removeEventListener('powercomm:forward-runtime-overview',overview);},[sharedRealtime,visible,projectId,currentRevisionId]);
  useEffect(()=>{
    if(context.localForward||!sharedRealtime||!visible||!projectId||!activeRevisionId||!channels)return;
    const key=`forward-runtime:${projectId}:${activeRevisionId}`;
    if(restoredSelection.current===key)return;
    const target=context.publicationTarget;
    if(target?.projectId===projectId&&target.revisionId===activeRevisionId&&target.channelId){
      const channel=publishedRuntimeChannel(channels,target,projectId,activeRevisionId);
      if(channel){restoredSelection.current=key;showRuntimePoints({...channel,revisionId:activeRevisionId,name:channelDisplayName(channel,channels.channels.indexOf(channel),channels.channels.length)});}
      return;
    }
    let saved;try {saved=JSON.parse(globalThis.sessionStorage?.getItem(key)||'null');} catch {saved=null;}
    if(!saved){restoredSelection.current=key;return;}
    if(saved.destinationId){
      if(publishedForwarding?.projectId!==projectId||publishedForwarding?.revisionId!==activeRevisionId)return;
      const destination=publishedForwarding.configuration.destinations.find(item=>item.destinationId===saved.destinationId);
      restoredSelection.current=key;
      if(destination)showRuntimePoints({destinationId:destination.destinationId,nodeId:destination.nodeId,name:destination.name,revisionId:activeRevisionId});
    }else{
      const channel=channels.channels.find(item=>item.channelKey===saved.channelKey);
      restoredSelection.current=key;
      if(channel)showRuntimePoints({...channel,name:channelDisplayName(channel,channels.channels.indexOf(channel),channels.channels.length),revisionId:activeRevisionId});
    }
  },[sharedRealtime,visible,projectId,activeRevisionId,channels,publishedForwarding,context.publicationTarget]);

  const windowPoints = useMemo(() => sortedPoints.slice(windowRange.start, windowRange.end), [sortedPoints, windowRange.start, windowRange.end]);
  const subscribedPoints = useMemo(() => {
    const points = sharedRealtime ? filteredDirectory : windowPoints;
    return details && !points.some(point => point.pointId === details.pointId) ? [...points, details] : points;
  }, [sharedRealtime, filteredDirectory, windowPoints, details]);
  // The authorized auxiliary catalog already identifies the current page.
  // Only a validated socket snapshot confirms readings. A failed first
  // frame still goes through the point-set HTTP diagnostic in live.mjs.
  const webSocketFirst=context.business==='auxiliary'&&!context.localForward&&!!currentRevisionId
    &&usablePage?.activeRevisionId===currentRevisionId;
  useEffect(() => {
    setReadings({});if (!usablePage || purpose !== 'realtime') return;
    const subscribe=context.localForward?subscribeLocalPage:subscribePage;
    return subscribe({projectId, activeRevisionId: usablePage.activeRevisionId, points: subscribedPoints,sha256:usablePage.indexFingerprint,webSocketFirst}, next => {
      setReadings(next);
      if (Object.keys(next).length && Object.values(next).every(item => item.confirmed)) {setFailure(false);setNote('本页点位实时同步；详情点位持续更新。');}
    }, reason => {
      setFailure(!reason.recovering);setNote(reason.message);if ([401, 403].includes(reason.status)) accessLost(reason);
      else if (reason.status === 409) {setPointPage(null);setRefresh(value => value + 1);}
    });
  }, [usablePage, subscribedPoints, purpose, projectId, context.localForward, webSocketFirst]);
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
    setRuntimeOverview(false);
    clearTimeout(searchTimer.current);openNonce.current = reference.nonce;pendingOpen.current = reference;
    chooseProject({projectId: reference.projectId, name: reference.projectName || ''});
    setChannelKey('');setQuery('');setPointKind('');setExactPointId(reference.pointId);setQueryInput('');setPointPage(null);setReadings({});
    setRefresh(value => value + 1);
  }, [context.openPoint, visible, purpose]);
  function chooseProject(project) {if (projectRef.current === project.projectId) setRefresh(value => value + 1);setProjectId(project.projectId);setProjectName(project.name);setHistory(null);setDetails(null);setReadings({});setPointPage(null);setFailure(false);setNote('');callbacks.current.onProjectChanged?.(project.projectId);}
  function selectChannel(key) {setRuntimeOverview(false);if(!sharedRealtime){clearTimeout(searchTimer.current);setQuery('');setQueryInput('');}setTargetFilter(null);setRefresh(value => value + 1);setChannelKey(key);setExactPointId('');setReadings({});setPointPage(null);}
  function showHistory(points, target) {historyReturn.current = target || globalThis.document.activeElement;setHistory(points);setMenu(null);}
  function closeHistory() {setHistory(null);if (centralHistory) requestAnimationFrame(()=>historyReturn.current?.focus());else historyReturn.current?.focus();}
  function toggle(point) {if (!point.canReadHistory || !point.historySources.includes('realtime')) return;setSelected(current => current.some(item => item.pointId === point.pointId) ? current.filter(item => item.pointId !== point.pointId) : current.length < 4 ? [...current, point] : current);}
  const pointRows = filteredDirectory;
  const showDirectory = !sharedRealtime && (directoryOpen ?? ((channels?.channels.length || 0) > 1 || !!channels?.nextAfterChannelKey || channelTrail.length > 0));
  const singleProject = projects?.projects.length === 1 && projects.projects[0].projectId === projectId && !projects.nextAfterProjectId && !projectAfter && !projectSearch;
  const filteredRows = windowPoints;
  const current = windowPoints.filter(point => readingStatus(point, reading(point)) === '当前有效').length;
  function reading(point) {if(point.sourceStatus==='calculated')return readings[referenceKey({pointId:point.pointId})];const source = uniqueSource(point);return source ? readings[referenceKey({nodeId: source.nodeId, pointId: point.pointId})] : null;}
  function contextMenu(event, point) {event.preventDefault();const box = event.currentTarget.getBoundingClientRect();setMenu({point, target: event.currentTarget, x: Math.min(event.clientX || box.left + 20, globalThis.innerWidth - 190), y: Math.min(event.clientY || box.top + 20, globalThis.innerHeight - 100)});}
  const detailsFrame = details && !history && <PointDetailsFrame pointId={details.pointId} onClose={() => setDetails(null)}><PointDetailsContent key={JSON.stringify([context.actorUserId, context.epoch, projectId, activeRevisionId, details.pointId])} point={details} projectId={projectId} revisionId={activeRevisionId} context={{...context, visible}} onClose={() => setDetails(null)} initialTab={context.openPoint?.diagnostics && context.openPoint.projectId === projectId && context.openPoint.pointId === details.pointId ? 'diagnostics' : 'data'}>{purpose === 'realtime' && <dl className="pc-data-detail-values"><dt>原始值</dt><dd><ValueDisplay value={reading(details)?.state?.point.value} raw/> {details.unit || ''}</dd><dt>采集状态</dt><dd>{readingStatus(details, reading(details))}</dd><dt>数据质量</dt><dd>{reading(details)?.state ? qualityLabel(reading(details).state.point.quality) : '待同步'}</dd><dt title="采集装置随数据提供的时间戳；未携带时标时不以接收时间替代。">源时间（北京时间）</dt><dd>{reading(details)?.state?.point.sourceTime ? formatBeijingPointTime(reading(details).state.point.sourceTime) : reading(details)?.state ? '未携带时标' : '待同步'}</dd><dt>接收时间（北京时间）</dt><dd>{formatBeijingPointTime(reading(details)?.state?.point.receivedTime)}</dd></dl>}{details.sourceStatus==='calculated' && details.canReadRealtime && <CalculatedValue projectId={projectId} activeRevisionId={activeRevisionId} pointId={details.pointId} visible={context.visible} onSessionExpired={context.onSessionExpired}/>}<p>{details.sourceStatus === 'archived' ? '此点已从当前点表移除，历史记录仍可按权限查询。' : '当前已发布目录中的逻辑点。实时有效性以采集状态和质量为准。'}</p>{sharedRealtime && !context.localForward && <PointForwarding projectId={projectId} revisionId={activeRevisionId} point={details} published={publishedForwarding} onSessionExpired={context.onSessionExpired}/>}<button type="button" disabled={!details.canReadHistory} onClick={event => showHistory([details], event.currentTarget)}><Icon name="history" size={16}/>{sharedRealtime ? '查询已有历史' : '查看历史'}</button><details><summary>高级信息与稳定 ID</summary><dl><dt>工程 ID</dt><dd>{projectId}</dd><dt>逻辑点 ID</dt><dd>{details.pointId}<button type="button" onClick={() => {void globalThis.navigator.clipboard?.writeText(details.pointId).catch(() => {});}}>复制</button></dd><dt>元数据修订</dt><dd>{details.metadataRevisionId || '缺失'}</dd><dt>来源</dt><dd>{details.sources.length ? details.sources.map(source => <div key={JSON.stringify([source.nodeId, source.bindingId])}>{source.nodeId} / {source.channelId} / {source.bindingId} · {source.enabled ? '启用' : '停用'}</div>) : '无当前来源'}</dd></dl></details></PointDetailsContent></PointDetailsFrame>;
  if (centralHistory) {
    const selectedHistoryPoint = history?.[0];
    const picker = <label className="pc-central-history-point">选择点位<select aria-label="选择历史点位" value={selectedHistoryPoint?.pointId||''} disabled={!projectId||busy} onChange={event=>{const point=pointRows.find(item=>item.pointId===event.target.value);setHistory(point?[point]:null);}}><option value="">请选择点位</option>{selectedHistoryPoint&&!pointRows.some(item=>item.pointId===selectedHistoryPoint.pointId)&&<option value={selectedHistoryPoint.pointId}>{selectedHistoryPoint.name}</option>}{pointRows.filter(point=>point.canReadHistory).map(point=><option key={point.pointId} value={point.pointId}>{point.name||point.pointId}</option>)}</select></label>;
    const selectedPoints=history?.length?history:[{pointId:'',name:'请选择点位',historyRecording:'unknown',historySources:[]}];
    return <section className="pc-data-app pc-central-history-page pc-module-page" aria-label="历史数据浏览">
      <header className="pc-module-header"><h2>历史数据</h2></header>
      <div className="pc-module-body pc-module-body--inset">
      {projectError&&<p className="pc-data-note pc-data-error" role="alert">{projectError.message} <button type="button" onClick={()=>setRefresh(value=>value+1)}>重新读取</button></p>}
      {failure&&!projectError&&<p className="pc-data-note pc-data-error" role="alert">{note||'历史点位目录读取失败。'}</p>}
      {context.openPoint?.equipmentId&&context.openPoint.projectId===projectId&&<p className="pc-data-context">来自设备：{context.openPoint.equipmentName||context.openPoint.equipmentId} <button type="button" onClick={()=>context.onReturn?.(context.openPoint)}>返回设备详情</button></p>}
      {projectId&&<details className="pc-central-history-lookup"><summary>查找更多点位</summary><form onSubmit={event=>{event.preventDefault();setRefresh(value=>value+1);setQuery(queryInput.trim());setExactPointId('');setChannelKey('');}}><label className="pc-data-search"><Icon name="search" size={17}/><input aria-label="跨通道搜索点名" placeholder="搜索点名" value={queryInput} maxLength="128" onChange={event=>setQueryInput(event.target.value)}/></label><button type="submit" disabled={busy}>搜索</button>{query&&<button type="button" onClick={()=>{setQuery('');setQueryInput('');}}>清除</button>}</form><div><span>第 {pageNumber} 页</span><button type="button" disabled={busy||!pagePosition.trail.length} onClick={()=>{const trail=pagePosition.trail.slice();const after=trail.pop();setPageCursor({...pagePosition,after,trail});}}>上一页</button><button type="button" disabled={busy||!pointPage?.nextAfterPointId} onClick={()=>setPageCursor({...pagePosition,after:pointPage.nextAfterPointId,trail:[...pagePosition.trail,pagePosition.after],revision:pointPage.activeRevisionId})}>下一页</button></div></details>}
      <HistoryPanel inline pointPicker={picker} csrfToken={context.csrfToken} actorUserId={context.actorUserId} key={`${projectId}:${selectedPoints.map(point=>point.pointId).join(',')}`} projectId={projectId} points={selectedPoints} onClose={closeHistory} onAccessLost={accessLost} onReturnDevice={context.openPoint?.equipmentId&&context.openPoint.projectId===projectId?()=>context.onReturn?.(context.openPoint):undefined}/>
      </div>
    </section>;
  }
  if (['forward','auxiliary'].includes(context.business) && sharedRealtime && (centralEmpty || projectError)) return <CurrentProjectState
    state={{error:projectError?.message,retry:()=>setRefresh(value=>value+1),project:knownUnpublished?{projectId}:null,
      emptyTitle:knownUnpublished?'工程尚未发布':'还没有可查看的点位',emptyMessage:knownUnpublished?'完成采集配置并生效后，即可查看实时点位。':'当前账号暂无可浏览实时数据的工程，请核验配置与访问权限。'}}
    context={{...context,configurationLabel:'前往采集配置'}}/>;
  if (sharedRealtime && !centralEmpty && !projectError) return <section className="pc-data-app pc-central-realtime oc-page oc-realtime-page" aria-label="实时数据浏览">
    {sharedRealtime && visible && globalThis.document.getElementById('forward-runtime-navigation') && createPortal(<ForwardChannelTree channels={activeRevisionId?channels?.channels||[]:[]} configuration={activeRevisionId&&publishedForwarding?.projectId===projectId&&publishedForwarding?.revisionId===activeRevisionId?publishedForwarding.configuration:null} runtime={activeRevisionId&&runtimeSnapshot?.result?.projectId===projectId&&runtimeSnapshot?.result?.revisionId===activeRevisionId?runtimeSnapshot:null} inputs={activeRevisionId&&inputConfiguration?.projectId===projectId&&inputConfiguration?.revisionId===activeRevisionId?inputConfiguration:null} localChannelStates={context.localForward?localChannelStates:undefined} selection={targetFilter} loading={channelBusy} onSelect={showRuntimePoints} onDetails={target=>setRuntimeDetailRequest({...target,projectId,revisionId:activeRevisionId})}/>,globalThis.document.getElementById('forward-runtime-navigation'))}
    {sharedRealtime && !context.localForward && <RuntimeStatus projectId={projectId} activeRevisionId={currentRevisionId} visible={visible} onSessionExpired={context.onSessionExpired} onPoints={showRuntimePoints} detailRequest={runtimeDetailRequest} onConfigure={context.onConfigureRuntime} openReference={context.runtimeReference} onPublishedConfiguration={setPublishedForwarding} onRuntimeSnapshot={setRuntimeSnapshot} onInputConfiguration={setInputConfiguration}/>}
    {runtimeOverview && <ForwardRuntimeOverview channels={activeRevisionId?channels?.channels:null} configuration={activeRevisionId&&publishedForwarding?.projectId===projectId&&publishedForwarding?.revisionId===activeRevisionId?publishedForwarding.configuration:null} runtime={activeRevisionId&&runtimeSnapshot?.result?.projectId===projectId&&runtimeSnapshot?.result?.revisionId===activeRevisionId?runtimeSnapshot:null} inputs={activeRevisionId&&inputConfiguration?.projectId===projectId&&inputConfiguration?.revisionId===activeRevisionId?inputConfiguration:null} localChannelStates={context.localForward?localChannelStates:undefined} loading={channelBusy} error={channelError} partial={!!channels?.nextAfterChannelKey} onSelect={showRuntimePoints} onDetails={target=>setRuntimeDetailRequest({...target,projectId,revisionId:activeRevisionId})}/>}
    <div className="pc-module-page" hidden={runtimeOverview}>
    {visible && !projects ? <p className="pc-data-note" role="status">正在读取授权工程目录…</p> : <>
      {context.openPoint?.equipmentId&&context.openPoint.projectId===projectId&&!history&&<p className="pc-data-context">来自设备：{context.openPoint.equipmentName||context.openPoint.equipmentId} · {context.openPoint.pointId} <button type="button" onClick={()=>context.onReturn?.(context.openPoint)}>返回设备详情</button></p>}
      <SimulationDataNotice simulation={context.patrolUdpSimulation} projectId={projectId} selectedProjectId={context.projectId} purpose={purpose} visible={visible}/>
      <section className="oc-realtime-overview pc-module-header" aria-label="点位筛选与统计">
        <div className="oc-list-head">
          <div className="oc-filters">
            <PointTypeTabs value={pointKind} id={typeTabsId} onChange={kind=>{setPointKind(kind);setExactPointId('');}}/>
          </div>
          <form className="oc-realtime-search" onSubmit={event=>{event.preventDefault();clearTimeout(searchTimer.current);setRefresh(value=>value+1);setQuery(queryInput.trim());setExactPointId('');}}>
            <label className="oc-search"><Icon name="search" size={17}/><input type="search" aria-label="搜索点名" placeholder="搜索点名" value={queryInput} onChange={event=>{const value=event.target.value;setQueryInput(value);clearTimeout(searchTimer.current);searchTimer.current=setTimeout(()=>{setQuery(value.trim());setExactPointId('');},300);}} maxLength="128"/></label>
          </form>
          <div className="oc-toolbar-actions">
            <button type="button" className="oc-button oc-overview-toggle" aria-expanded={overviewOpen} aria-controls="central-point-overview" onClick={()=>{if(!overviewOpen)requestIndex();setOverviewOpen(value=>!value);}}>统计 <span aria-hidden="true">{overviewOpen?'⌃':'⌄'}</span></button>
            {context.business!=='forward'&&<button type="button" className="oc-button" aria-pressed={compareMode} onClick={()=>{setCompareMode(value=>!value);setSelected([]);}}>{compareMode?'退出对比':'历史对比'}</button>}
            {compareMode&&<button type="button" className="oc-button" disabled={!selected.length} onClick={event=>showHistory(selected,event.currentTarget)}>查看对比 {selected.length?`(${selected.length}/4)`:''}</button>}
            <button type="button" className="oc-button" disabled={!visible||busy} onClick={()=>setRefresh(value=>value+1)}>刷新</button>
          </div>
        </div>
        <div id="central-point-overview" className="oc-summary" hidden={!overviewOpen}>
          <div><span>当前筛选点位</span><strong>{usableIndex?.complete ? usableIndex.count : '—'}</strong></div>
          <div><span>当前页点位</span><strong>{pointRows.length}</strong></div>
          <div><span>当前页遥测</span><strong>{pointRows.filter(point=>point.valueKind==='analog').length}</strong></div>
          <div><span>当前页遥信</span><strong>{pointRows.filter(point=>['single_point','double_point'].includes(point.valueKind)).length}</strong></div>
          <div><span>当前渲染点位有效</span><strong>{current}</strong></div>
          <div><span>当前渲染点位待同步或异常</span><strong>{windowPoints.length-current}</strong></div>
        </div>
      </section>
      <div className="pc-module-body pc-realtime-module-body">
      {(channels?.nextAfterChannelKey||channelTrail.length>0)&&<div className="pc-central-channel-pages"><span>通道目录分页</span><button type="button" disabled={!channelTrail.length||channelBusy} onClick={()=>{setChannelAfter(channelTrail.at(-1));setChannelTrail(values=>values.slice(0,-1));}}>上一页通道</button><button type="button" disabled={!channels?.nextAfterChannelKey||channelBusy} onClick={()=>{setChannelTrail(values=>[...values,channelAfter]);setChannelAfter(channels.nextAfterChannelKey);}}>下一页通道</button></div>}
      {(failure||!visible)&&<p className={`pc-data-note${failure?' pc-data-error':''}`} role={failure?'alert':'status'}>{!visible?'数据已暂停，返回页面后重新授权并同步。':note}</p>}
      <div role="tabpanel" id={`${typeTabsId}-panel`} aria-labelledby={`${typeTabsId}-${pointKind || 'all'}`} ref={tableViewport} tabIndex="0" aria-label="连续点位列表" className="oc-table-wrap pc-central-point-table"><table className="oc-table oc-realtime-table" aria-rowcount={pointRows.length+1}><thead><tr>{compareMode&&<th>对比</th>}<SortHeader label="序号" field="ordinal" sort={sort} onSort={changeSort}/><SortHeader label="点位名称" field="name" sort={sort} onSort={changeSort}/><th>类型</th><th>当前值</th><th>质量</th><SortHeader label="接收时间" field="receivedTime" sort={sort} onSort={changeSort}/><th>采集状态</th><th>操作</th></tr></thead><tbody>{windowRange.start>0&&<tr aria-hidden="true"><td colSpan={compareMode?9:8} style={{height:windowRange.start*rowHeight,padding:0}}/></tr>}{windowPoints.map((point,index)=>{const item=reading(point),state=item?.state,status=readingStatus(point,item);return <tr key={point.pointId} aria-rowindex={windowRange.start+index+2} tabIndex="0" aria-label={`${point.name}，${status}`} onContextMenu={event=>contextMenu(event,point)} onKeyDown={event=>{if(event.key==='ContextMenu'||event.shiftKey&&event.key==='F10')contextMenu(event,point);else if(event.key==='Enter'&&event.target===event.currentTarget){event.preventDefault();setDetails(point);}}}>{compareMode&&<td><input type="checkbox" aria-label={`对比 ${point.name}`} checked={selected.some(item=>item.pointId===point.pointId)} disabled={!point.canReadHistory||!point.historySources.includes('realtime')||selected.length>=4&&!selected.some(item=>item.pointId===point.pointId)} onChange={()=>toggle(point)}/></td>}<td>{point.displayOrdinal}</td><td><button type="button" className="oc-text-button pc-central-point-name" onClick={()=>setDetails(point)}>{point.name||point.pointId}</button>{point.metadataUnavailable&&<small>名称资料缺失</small>}</td><td>{kindLabel(point.valueKind)}</td><td>{state?<ValueDisplay value={state.point.value} compact stateSemantics={point.stateSemantics} current={status==='当前有效'&&!!point.metadataRevisionId&&!point.metadataUnavailable}/>: '—'}</td><td>{state?<span className="pc-data-quality" data-tone={qualityTone(state.point.quality)}>{qualityLabel(state.point.quality)}</span>:'—'}</td><td title={state?exactPointTime(state.point.receivedTime):''}>{state?<PointTime time={state.point.receivedTime}/>: '—'}</td><td>{status}</td><td><button type="button" className="oc-text-button" onClick={()=>setDetails(point)}>详情</button>{context.business!=='forward'&&<button type="button" className="oc-text-button" disabled={!point.canReadHistory} title={point.canReadHistory?'查看点位历史':'当前账号没有历史权限'} onClick={event=>showHistory([point],event.currentTarget)}>查看历史</button>}</td></tr>})}{windowRange.end<pointRows.length&&<tr aria-hidden="true"><td colSpan={compareMode?9:8} style={{height:(pointRows.length-windowRange.end)*rowHeight,padding:0}}/></tr>}</tbody></table>{!windowPoints.length&&<div className="oc-empty">{busy?'正在读取点位':projectId?'没有找到匹配的点位':'正在核验工程状态'}</div>}</div>
      {timeSortMessage&&<p className="pc-data-note" role="status">{timeSortMessage}</p>}
      {usableIndex?.navigationError&&<p className="pc-data-note" role="alert">{usableIndex.navigationError}</p>}
      <div className="pc-module-footer pc-realtime-module-footer"><TablePagination label="点位列表分页"
        pageNumber={pageNumber} pageSize={100} totalCount={usableIndex?.complete?usableIndex.count:null} totalPages={Math.max(1,usableIndex?.cursors.length||1)}
        unknownText={usablePage&&fingerprint&&!exactPointId&&(!usableIndex||usableIndex.error)
          ? <>{usableIndex?.error&&<span role="status">{usableIndex.error}</span>}<button type="button" disabled={busy} onClick={()=>requestIndex()}>{usableIndex?.error?'重新统计总页数':'统计总页数'}</button></> : indexStatus}
        canLocateUncounted={!!usablePage&&!!fingerprint&&!exactPointId&&!context.localForward}
        hasNext={!!usablePage?.nextAfterPointId} disabled={busy} onPage={navigatePage}/></div>
      </div>

      {detailsFrame}
      {menu&&<div className="pc-data-menu" ref={menuRef} role="menu" aria-label="点位操作" style={{left:menu.x,top:menu.y}}>{context.business!=='forward'&&<button type="button" role="menuitem" disabled={!menu.point.canReadHistory} onClick={()=>showHistory([menu.point],menu.target)}>查看历史</button>}<button type="button" role="menuitem" onClick={()=>{setDetails(menu.point);setMenu(null);menu.target?.focus();}}>点位详情</button></div>}
      {history&&visible&&<HistoryPanel csrfToken={context.csrfToken} actorUserId={context.actorUserId} key={`${projectId}:${history.map(point=>point.pointId).join(',')}`} projectId={projectId} points={history} onClose={closeHistory} onAccessLost={accessLost} onReturnDevice={context.openPoint?.equipmentId&&context.openPoint.projectId===projectId?()=>context.onReturn?.(context.openPoint):undefined}/>}
    </>}
    </div>
  </section>;
  return <section className={`pc-data-app${sharedRealtime ? " pc-data-app--forward" : ""}`} style={{"--point-row-height":`${rowHeight}px`}} aria-label={purpose === 'history' ? '历史数据浏览' : '实时数据浏览'}>
    {centralEmpty ? <div className="pc-central-realtime-empty"><h2>{knownUnpublished ? '工程尚未发布' : '还没有可查看的点位'}</h2><p>{knownUnpublished ? '完成采集配置并发布后，即可查看实时点位。' : '当前账号暂无可浏览实时数据的工程。请检查授权，或先完成采集配置并发布。'}</p>{context.onOpenConfiguration && <button type="button" onClick={context.onOpenConfiguration}>前往采集配置</button>}</div> : sharedRealtime && visible && projectError ? <div className="pc-central-realtime-empty pc-central-realtime-error" role="alert"><h2>无法读取工程目录</h2><p>{projectError.message}</p><div className="pc-central-realtime-error-actions"><button type="button" onClick={() => setRefresh(value => value + 1)}>重新读取</button>{projectError.status === 403 && context.onOpenConfiguration && <button type="button" onClick={context.onOpenConfiguration}>前往采集配置</button>}</div></div> : <>
    {sharedRealtime && visible && globalThis.document.getElementById('forward-runtime-navigation') && createPortal(<ForwardChannelTree channels={activeRevisionId?channels?.channels||[]:[]} configuration={activeRevisionId&&publishedForwarding?.projectId===projectId&&publishedForwarding?.revisionId===activeRevisionId?publishedForwarding.configuration:null} runtime={activeRevisionId&&runtimeSnapshot?.result?.projectId===projectId&&runtimeSnapshot?.result?.revisionId===activeRevisionId?runtimeSnapshot:null} inputs={activeRevisionId&&inputConfiguration?.projectId===projectId&&inputConfiguration?.revisionId===activeRevisionId?inputConfiguration:null} selection={targetFilter} loading={channelBusy} onSelect={showRuntimePoints} onDetails={target=>setRuntimeDetailRequest({...target,projectId,revisionId:activeRevisionId})}/>,globalThis.document.getElementById('forward-runtime-navigation'))}
    {context.openPoint?.equipmentId&&context.openPoint.projectId===projectId&&!history&&<p className="pc-data-context">来自设备：{context.openPoint.equipmentName||context.openPoint.equipmentId} · {context.openPoint.pointId} <button type="button" onClick={()=>context.onReturn?.(context.openPoint)}>返回设备详情</button></p>}
    {purpose === 'history' && context.business !== 'central' && <header className="pc-data-heading"><div><span className="pc-data-eyebrow">运行监控 / 历史查询</span><h2>历史查询</h2><p className="pc-data-subtitle">按点位检索历史记录与变化趋势</p></div><span className="pc-data-readonly"><Icon name="history" size={16}/>独立历史目录</span></header>}
    {context.business==='forward' && !context.localForward && purpose==='realtime' && <RuntimeStatus projectId={projectId} activeRevisionId={currentRevisionId} visible={visible} onSessionExpired={context.onSessionExpired} onPoints={showRuntimePoints} detailRequest={runtimeDetailRequest} onConfigure={context.onConfigureRuntime} openReference={context.runtimeReference} onPublishedConfiguration={setPublishedForwarding} onRuntimeSnapshot={setRuntimeSnapshot} onInputConfiguration={setInputConfiguration}/>}
    <SimulationDataNotice simulation={context.patrolUdpSimulation} projectId={projectId} selectedProjectId={context.projectId} purpose={purpose} visible={visible}/>
    {projects && !projects.projects.length && <p className="pc-data-note">{projectSearch ? '没有匹配的授权工程。' : `当前账号没有可浏览${purpose === 'history' ? '历史' : '实时'}点位的工程。`}</p>}
    {runtimeOverview && <ForwardRuntimeOverview channels={activeRevisionId?channels?.channels:null} configuration={activeRevisionId&&publishedForwarding?.projectId===projectId&&publishedForwarding?.revisionId===activeRevisionId?publishedForwarding.configuration:null} runtime={activeRevisionId&&runtimeSnapshot?.result?.projectId===projectId&&runtimeSnapshot?.result?.revisionId===activeRevisionId?runtimeSnapshot:null} inputs={activeRevisionId&&inputConfiguration?.projectId===projectId&&inputConfiguration?.revisionId===activeRevisionId?inputConfiguration:null} loading={channelBusy} error={channelError} partial={!!channels?.nextAfterChannelKey} onSelect={showRuntimePoints} onDetails={target=>setRuntimeDetailRequest({...target,projectId,revisionId:activeRevisionId})}/>}
    {centralHistory && history && visible && <HistoryPanel inline csrfToken={context.csrfToken} actorUserId={context.actorUserId} key={`${projectId}:${history.map(point => point.pointId).join(',')}`} projectId={projectId} points={history} onClose={closeHistory} onAccessLost={accessLost} onReturnDevice={context.openPoint?.equipmentId&&context.openPoint.projectId===projectId?()=>context.onReturn?.(context.openPoint):undefined}/>}
    {centralHistory && !history && <div className="pc-central-history-prompt"><h2>选择点位</h2><p>从已授权的点位中选择，再设置时间范围查询历史数据。</p></div>}
    {!runtimeOverview && <HistoryDirectory enabled={centralHistory} hidden={!!history}>
    {targetFilter && currentRevisionId && targetFilter.revisionId!==currentRevisionId && <p className="pc-data-note pc-data-error" role="alert">发布版本已变化，请重新选择通道。</p>}
    {sharedRealtime && <section className="pc-data-overview" aria-label="点位总览"><h2><button type="button" aria-expanded={overviewOpen} aria-controls="central-point-overview" onClick={() => setOverviewOpen(value => !value)}>总览 <span aria-hidden="true">{overviewOpen ? '⌄' : '›'}</span></button></h2><div id="central-point-overview" className="pc-data-overview-cards" hidden={!overviewOpen}><div><span>当前筛选点位</span><strong>{usableIndex?.complete ? usableIndex.count : '—'}</strong><small>{usableIndex?.complete ? '授权目录统计' : indexStatus}</small></div><div><span>当前页点位</span><strong>{pointRows.length}</strong><small>受当前筛选影响</small></div><div><span>当前页遥测</span><strong>{pointRows.filter(point => point.valueKind === 'analog').length}</strong><small>按点位类型统计</small></div><div><span>当前页遥信</span><strong>{pointRows.filter(point => ['single_point','double_point'].includes(point.valueKind)).length}</strong><small>按点位类型统计</small></div><div><span>当前渲染点位有效</span><strong>{current}</strong><small>含预加载行，仅统计当前渲染范围</small></div><div><span>当前渲染点位待同步或异常</span><strong>{windowPoints.length-current}</strong><small>不代表整页或全部点位状态</small></div></div></section>}
    <div className="pc-data-summary">{sharedRealtime && <h2>{targetFilter?.destinationId?'转发映射点表':targetFilter?'通道采集点表':'采集实时点表'}</h2>}{(sharedRealtime || centralHistory) && <h2>点位列表</h2>}{sharedRealtime&&targetFilter&&<ChannelSummary target={targetFilter} runtime={activeRevisionId&&runtimeSnapshot?.result?.projectId===projectId&&runtimeSnapshot?.result?.revisionId===activeRevisionId?runtimeSnapshot:null} inputs={activeRevisionId&&inputConfiguration?.projectId===projectId&&inputConfiguration?.revisionId===activeRevisionId?inputConfiguration:null} configuration={activeRevisionId&&publishedForwarding?.projectId===projectId&&publishedForwarding?.revisionId===activeRevisionId?publishedForwarding.configuration:null}/>} {!sharedRealtime&&<button type="button" aria-expanded={showDirectory} onClick={() => setDirectoryOpen(!showDirectory)}>通道目录</button>}<span>{targetFilter ? targetFilter.name : channelKey ? channelDisplayName(channels?.channels.find(item => item.channelKey === channelKey) || {}) : '全部点位'}</span>{purpose === 'realtime' && !sharedRealtime && !sharedRealtime && <><span>{pagedRealtime?'本页':'共'} <b>{pointRows.length}</b> 点{current < windowPoints.length && <> · <b>{windowPoints.length - current}</b> 点待同步或异常</>}</span><small>北京时间 UTC+8</small></>}<button className="pc-data-resync" type="button" disabled={!visible || busy} onClick={() => setRefresh(value => value + 1)}><Icon name="refresh" size={16}/>刷新</button></div>
    <div className={`pc-data-body${showDirectory ? "" : " pc-data-body--compact"}`}>{showDirectory && <ChannelDirectory channels={channels?.channels} channelKey={channelKey} selectChannel={selectChannel} projectId={projectId} channelBusy={channelBusy}><div className="pc-data-tree-pages"><button type="button" disabled={!channelTrail.length || channelBusy} onClick={() => {setChannelAfter(channelTrail.at(-1));setChannelTrail(values => values.slice(0, -1));}}>上一页通道</button><button type="button" disabled={!channels?.nextAfterChannelKey || channelBusy} onClick={() => {setChannelTrail(values => [...values, channelAfter]);setChannelAfter(channels.nextAfterChannelKey);}}>下一页通道</button></div></ChannelDirectory>}
      <main className="pc-data-main"><div className="pc-data-type-bar"><PointTypeTabs value={pointKind} id={typeTabsId} onChange={kind=>{setPointKind(kind);setExactPointId('');}}/><div className="pc-data-table-toolbar"><form onSubmit={event => {event.preventDefault();setRefresh(value => value + 1);setQuery(queryInput.trim());setExactPointId('');if(!targetFilter)setChannelKey('');}}><label className="pc-data-search"><Icon name="search" size={17}/><input aria-label={targetFilter ? '搜索当前通道点名' : '跨通道搜索点名'} placeholder={targetFilter ? '搜索当前通道点名' : '跨通道搜索点名'} value={queryInput} maxLength="128" onChange={event => setQueryInput(event.target.value)}/></label><button disabled={!projectId || busy} type="submit">搜索</button>{(query || exactPointId) && <button type="button" onClick={() => {setQuery('');setExactPointId('');setQueryInput('');}}>清除</button>}</form></div></div><div role="tabpanel" id={`${typeTabsId}-panel`} aria-labelledby={`${typeTabsId}-${pointKind || 'all'}`}>
        {timeSortMessage&&purpose==='realtime'&&<p className="pc-data-note" role="status">{timeSortMessage}</p>}
        {(failure || !visible) && <p className={`pc-data-note${failure ? ' pc-data-error' : ''}`} role={failure ? 'alert' : 'status'}>{!visible ? '数据已暂停，返回页面后重新授权并同步。' : note || '正在核验工程状态，请稍后重试。'}</p>}
        <div ref={tableViewport} tabIndex="0" aria-label="连续点位列表" onScroll={event => setScrollTop(event.currentTarget.scrollTop)} className={`pc-data-table pc-data-virtual${purpose === 'history' ? ' pc-data-history-directory' : ''}`}><table aria-rowcount={pointRows.length + 1}>{sharedRealtime && <colgroup>{compareMode&&<col style={{width:46}}/>}<col style={{width:48}}/><col/><col style={{width:164}}/><col style={{width:72}}/><col style={{width:112}}/><col style={{width:98}}/><col style={{width:68}}/></colgroup>}<thead><tr>{compareMode && <th className="pc-data-check">对比</th>}<SortHeader label="序号" field="ordinal" sort={sort} onSort={changeSort} className="pc-data-ordinal"/><SortHeader label="点位名称" field="name" sort={sort} onSort={changeSort} className="pc-data-name-heading"/><th>{purpose === 'history' ? '点位类型' : '实时值 / 类型'}</th>{!sharedRealtime && <th>单位</th>}{purpose === 'realtime' ? <><th>质量</th><SortHeader label="接收时间" field="receivedTime" sort={sort} onSort={changeSort}/></> : <th>已有历史来源</th>}<th>{purpose === 'history' ? '目录状态' : '采集状态'}</th><th>操作</th></tr></thead><tbody>{windowRange.start > 0 && <tr className="pc-data-spacer" aria-hidden="true"><td colSpan={(purpose === 'realtime' ? 8 : 7) - (sharedRealtime ? 1 : 0) + (compareMode ? 1 : 0)} style={{height: windowRange.start * rowHeight}}/></tr>}{filteredRows.map((point, rowIndex) => {const item = reading(point), state = purpose === 'realtime' ? item?.state : null, status = purpose === 'realtime' ? readingStatus(point, item) : ({active: '当前点位', archived: '历史点', disabled: '已停用', unbound: '未绑定', ambiguous: '来源冲突', calculated: '中心计算'})[point.sourceStatus];return <tr key={point.pointId} aria-rowindex={windowRange.start + rowIndex + 2} tabIndex="0" aria-label={`${point.name}，${status}`} onContextMenu={event => contextMenu(event, point)} onKeyDown={event => {if (event.key === 'ContextMenu' || event.shiftKey && event.key === 'F10') contextMenu(event, point);else if (event.key === 'Enter' && event.target === event.currentTarget) {event.preventDefault();setDetails(point);}}}>
          {compareMode && <td className="pc-data-check"><input type="checkbox" aria-label={`对比 ${point.name}`} title={point.historySources.includes('realtime') ? '加入实时增量历史对比' : '此点没有可对比的实时增量历史，请使用单点历史'} checked={selected.some(item => item.pointId === point.pointId)} disabled={!point.canReadHistory || !point.historySources.includes('realtime') || selected.length >= 4 && !selected.some(item => item.pointId === point.pointId)} onChange={() => toggle(point)}/></td>}<td className="pc-data-ordinal">{point.displayOrdinal}</td><td className="pc-data-name-cell"><button className="pc-data-point-name" title={point.name || point.pointId} type="button" onClick={() => setDetails(point)}>{point.name || point.pointId}</button>{point.metadataUnavailable && <small>名称资料缺失</small>}</td><td className="pc-data-value" data-current={status === '当前有效'}>{purpose === 'history' ? kindLabel(point.valueKind) : state ? <ValueDisplay value={state.point.value} compact stateSemantics={point.stateSemantics} current={status === '当前有效' && !!point.metadataRevisionId && !point.metadataUnavailable}/> : '—'}{purpose === 'realtime' && !pointKind && <small>{kindLabel(point.valueKind)}</small>}</td>{!sharedRealtime && <td>{point.unit || '—'}</td>}{purpose === 'realtime' ? <><td>{state ? <span className="pc-data-quality" data-tone={qualityTone(state.point.quality)}>{qualityLabel(state.point.quality)}</span> : '—'}</td><td title={state ? exactPointTime(state.point.receivedTime) : ''}>{state ? <PointTime time={state.point.receivedTime}/> : '—'}</td></> : <td>{point.historySources.length ? point.historySources.map(source => source === 'events' ? '持久事件' : '实时增量').join(' / ') : '当前无已存记录'}</td>}<td><span className="pc-data-state" data-current={status === '当前有效'}>{status}</span></td><td>{sharedRealtime ? <button type="button" aria-label={`查看 ${point.name || point.pointId} 详情`} onClick={() => setDetails(point)}>详情</button> : <button type="button" disabled={!point.canReadHistory} title={point.canReadHistory ? '查看点位历史' : '当前账号没有历史权限'} onClick={event => showHistory([point], event.currentTarget)}><Icon name="history" size={15}/>{centralHistory?'选择点位':'历史'}</button>}</td>
        </tr>;})}{windowRange.end < pointRows.length && <tr className="pc-data-spacer" aria-hidden="true"><td colSpan={(purpose === 'realtime' ? 8 : 7) - (sharedRealtime ? 1 : 0) + (compareMode ? 1 : 0)} style={{height: (pointRows.length - windowRange.end) * rowHeight}}/></tr>}</tbody></table>{!filteredRows.length && <div className="pc-data-empty"><Icon name={purpose === 'history' ? 'history' : 'point'} size={34}/><strong>{busy ? '正在读取点位' : projectId ? '暂无点位' : '正在核验工程状态'}</strong><span>{projectId ? '可切换通道，或按名称搜索全部授权点位。' : '无需输入工程、节点或逻辑点 ID。'}</span></div>}</div>
        <footer className="pc-data-table-foot"><div>{sharedRealtime ? <span>本业务不记录历史数据；已有历史可按权限在点位详情中查询。</span> : <><button type="button" aria-pressed={compareMode} onClick={() => {setCompareMode(value => !value);setSelected([]);}}>{compareMode ? "退出对比" : "历史对比"}</button>{compareMode && <button type="button" className="pc-data-primary" disabled={!selected.length} onClick={event => showHistory(selected, event.currentTarget)}><Icon name="history" size={16}/>查看对比 {selected.length ? `(${selected.length}/4)` : ''}</button>}{selected.length > 0 && <button type="button" onClick={() => setSelected([])}>清除选择</button>}</>}</div><div>{pagedRealtime && !exactPointId ? <><span aria-live="polite">第 {pageNumber} 页 / {usableIndex?.complete ? `共 ${Math.max(1,usableIndex.cursors.length)} 页 · ${usableIndex.count} 点` : indexStatus}</span>{usableIndex?.error && <button type="button" onClick={()=>requestIndex()}>重新统计</button>}</> : <span>{busy ? "正在加载点表…" : pagedCatalog ? `第 ${pageNumber} 页 · 本页 ${pointRows.length} 个点位` : `共 ${pointRows.length} 个点位 · 滚动连续查看`}</span>}{pagedCatalog&&<><button type="button" disabled={busy||!pagePosition.trail.length} onClick={()=>{const trail=pagePosition.trail.slice();const after=trail.pop();setPageCursor({...pagePosition,after,trail});}}>上一页</button><button type="button" disabled={busy||!pointPage?.nextAfterPointId} onClick={()=>setPageCursor({...pagePosition,after:pointPage.nextAfterPointId,trail:[...pagePosition.trail,pagePosition.after],revision:pointPage.activeRevisionId})}>下一页</button></>}</div></footer>
        {detailsFrame}
      </div></main></div>
    {menu && <div className="pc-data-menu" ref={menuRef} role="menu" aria-label="点位操作" style={{left: menu.x, top: menu.y}}>{!sharedRealtime && <button type="button" role="menuitem" disabled={!menu.point.canReadHistory} onClick={() => showHistory([menu.point], menu.target)}><Icon name="history" size={16}/>查看历史</button>}<button type="button" role="menuitem" onClick={() => {setDetails(menu.point);setMenu(null);menu.target?.focus();}}><Icon name="info" size={16}/>点位详情</button></div>}
    </HistoryDirectory>}
    {history && visible && !centralHistory && <HistoryPanel csrfToken={context.csrfToken} actorUserId={context.actorUserId} key={`${projectId}:${history.map(point => point.pointId).join(',')}`} projectId={projectId} points={history} onClose={closeHistory} onAccessLost={accessLost} onReturnDevice={context.openPoint?.equipmentId&&context.openPoint.projectId===projectId?()=>context.onReturn?.(context.openPoint):undefined}/>}
    </>}
  </section>;
}
