import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { ArrowsLeftRight, CheckCircle, DesktopTower, FileText, GearSix, House, Pulse, SquaresFour, WarningCircle } from "@phosphor-icons/react";
import {ChannelList, ChannelDetail} from "@powercomm/channel-ui/v1";
import {ChannelDraftEditor} from "./ChannelDraftEditor.jsx";
import { Iec104Setup } from "./Iec104Setup.jsx";
import { EventQueueBrowser } from "./EventQueueBrowser.jsx";
import {runtimeChannelReference, resolveDraftChannel} from './configurationContext.mjs';
import { MappingDraftEditor } from "./MappingDraftEditor.jsx";
import { PointDraftEditor } from "./PointDraftEditor.jsx";
import { PointTableImport } from "./PointTableImport.jsx";
import { Iec61850ResourceImport } from "./Iec61850ResourceImport.jsx";
import { StorageMaintenance } from "./StorageMaintenance.jsx";
import { ForwardQueueStatus } from "./ForwardQueueStatus.jsx";
import { ForwardQueueManagement } from "./ForwardQueueManagement.jsx";
import { RuntimeMetrics, metricRate } from "./RuntimeMetrics.jsx";
import { createManagementClient, createConfigurationReader, classifyManagementReadErrors } from "../../api/management.js";
import {ForwardingWorkflow} from '../../../../features/common/ForwardingWorkflow.jsx';
import {ConfigurationNavigation} from '../../../../features/common/ConfigurationNavigation.jsx';
import {canSwitchConfigurationSection} from '../../../../features/common/configuration-navigation.mjs';
import {AcquisitionPage} from '../../../../features/common/AcquisitionPage.jsx';
import {forwardConfigurationResult, saveForwardConfiguration} from '../../../../hosts/forward/configuration.mjs';

const icons = { home: House, acquisition: DesktopTower, forwarding: ArrowsLeftRight, points: SquaresFour, status: Pulse, logs: FileText, settings: GearSix };
const titles = { home: "运行总览", acquisition: "采集通道", forwarding: "转发通道", points: "点位查询", status: "实时状态", logs: "运行日志与审计", settings: "配置管理" };
const states = { empty: "未装载", ready: "已就绪", starting: "启动中", connecting: "连接中", initializing: "初始化中", disconnected: "连接已断开", running: "运行中", degraded: "部分异常", stopping: "停止中", stopped: "已停止", error: "异常", idle: "空闲", applying: "应用中", recovering: "恢复中", succeeded: "成功", failed: "失败" };
const stateLabel = (value) => states[value] || value || "未知";
const format = (value) => value == null ? "—" : typeof value === "object" ? JSON.stringify(value) : String(value);
const initialPointFilters = { q: "", channelId: "", quality: "", sort: "id", order: "asc" };
const initialLogFilters = { q: "", level: "", resource: "", from: "", to: "", sort: "time", order: "desc" };
const qualityNames = { good: "良好", bad: "无效", suspect: "可疑", unobserved: "未观测" };
const qualityFlags = { oldData: "陈旧", failure: "失败", blocked: "闭锁", substituted: "替代", overflow: "溢出", test: "测试" };
const dateLabel = (value) => value ? new Date(value).toLocaleString() : "—";

function downloadJson(name, value) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(value, null, 2)], { type: "application/json" }));
  const link = document.createElement("a"); link.href = url; link.download = name; link.click();
  window.setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function Notice({ error, children }) {
  if (!error && !children) return null;
  return <div className={`feedback-banner${error ? " management-error" : ""}`} role={error ? "alert" : "status"}>
    {error ? <WarningCircle size={18} /> : <CheckCircle size={18} />}
    <span>{error ? error.message : children}{error?.code && <small> · {error.code}</small>}{error?.traceId && <small> · 追踪 ID：{error.traceId}</small>}</span>
  </div>;
}

function Pager({ page, offset, onChange, limit = 50, disabled = false }) {
  return <div className="management-pager">
    <span>共 {page?.total ?? 0} 条 · 当前 {page?.items?.length ? offset + 1 : 0}–{offset + (page?.items?.length || 0)}</span>
    <button className="ghost-button" disabled={disabled || offset === 0} onClick={() => onChange(Math.max(0, offset - limit))}>上一页</button>
    <button className="ghost-button" disabled={disabled || !page || offset + limit >= page.total} onClick={() => onChange(offset + limit)}>下一页</button>
  </div>;
}

function DataTable({ columns, rows, empty = "暂无记录" }) {
  return <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr>{columns.map(([key, label]) => <th key={key}>{label}</th>)}</tr></thead><tbody>
    {rows.map((row, index) => <tr key={row.id ?? row.revision ?? index}>{columns.map(([key, , render]) => <td key={key}>{render ? render(row) : format(row[key])}</td>)}</tr>)}
  </tbody></table>{rows.length === 0 && <div className="table-empty">{empty}</div>}</div>;
}

function QualityValue({ current }) {
  const quality = current?.quality;
  const validity = current ? quality?.validity || "suspect" : "unobserved";
  const flags = Object.entries(qualityFlags).filter(([key]) => quality?.[key]).map(([, label]) => label);
  return <><span className={`management-quality quality-${validity}`}>{qualityNames[validity] || validity}</span>{flags.length > 0 && <small>{flags.join(" · ")}</small>}</>;
}

function PointFilters({ value, onChange, onSearch, onReset, disabled }) {
  const change = (key) => (event) => onChange({ ...value, [key]: event.target.value });
  return <form className="management-filters" onSubmit={(event) => { event.preventDefault(); onSearch(); }}>
    <label className="setting-field"><span>PointId 或名称</span><input value={value.q} onChange={change("q")} maxLength={128} placeholder="输入搜索关键词" /></label>
    <label className="setting-field"><span>关联通道 ID</span><input value={value.channelId} onChange={change("channelId")} maxLength={128} placeholder="采集或转发通道 ID" /></label>
    <label className="setting-field"><span>品质</span><select value={value.quality} onChange={change("quality")}><option value="">全部品质</option>{Object.entries(qualityNames).map(([key, label]) => <option key={key} value={key}>{label}</option>)}</select></label>
    <label className="setting-field"><span>排序字段</span><select value={value.sort} onChange={change("sort")}><option value="id">PointId</option><option value="name">名称</option></select></label>
    <label className="setting-field"><span>排序方向</span><select value={value.order} onChange={change("order")}><option value="asc">升序</option><option value="desc">降序</option></select></label>
    <div className="management-filter-actions"><button className="primary-button" disabled={disabled} type="submit">查询点位</button><button className="ghost-button" disabled={disabled} type="button" onClick={onReset}>重置</button></div>
  </form>;
}

function LogFilters({ value, onChange, onSearch, onReset, disabled }) {
  const change = (key) => (event) => onChange({ ...value, [key]: event.target.value });
  return <form className="management-filters management-log-filters" onSubmit={(event) => { event.preventDefault(); onSearch(); }}>
    <label className="setting-field"><span>关键词</span><input value={value.q} onChange={change("q")} maxLength={128} placeholder="资源或日志内容" /></label>
    <label className="setting-field"><span>级别</span><select value={value.level} onChange={change("level")}><option value="">全部级别</option><option value="info">信息</option><option value="warning">告警</option><option value="error">错误</option></select></label>
    <label className="setting-field"><span>资源 ID</span><input value={value.resource} onChange={change("resource")} maxLength={128} placeholder="精确匹配通道或资源 ID" /></label>
    <label className="setting-field"><span>开始时间（含）</span><input type="datetime-local" step="1" value={value.from} onChange={change("from")} /></label>
    <label className="setting-field"><span>结束时间（不含）</span><input type="datetime-local" step="1" value={value.to} onChange={change("to")} /></label>
    <label className="setting-field"><span>排序字段</span><select value={value.sort} onChange={change("sort")}><option value="time">时间</option><option value="id">日志 ID</option></select></label>
    <label className="setting-field"><span>排序方向</span><select value={value.order} onChange={change("order")}><option value="desc">降序</option><option value="asc">升序</option></select></label>
    <div className="management-filter-actions"><button className="primary-button" disabled={disabled} type="submit">查询日志</button><button className="ghost-button" disabled={disabled} type="button" onClick={onReset}>重置</button></div>
  </form>;
}

export function ManagementWorkspace({ active, token, canConfigure = true, onNavigate, onSystem, onDisconnect, onSessionExpired, onAuthorizationChanged, registerNavigationGuard, initialQuickSetup = false }) {
  const expired = useRef(onSessionExpired); expired.current = onSessionExpired;
  const forbidden = useRef(onAuthorizationChanged); forbidden.current = onAuthorizationChanged;
  const client = useMemo(() => createManagementClient(token, globalThis.fetch, {onUnauthorized: () => expired.current?.(), onForbidden: () => forbidden.current?.()}), [token]);
  useEffect(() => {client.beginScope(); return () => client.dispose();}, [client]);
  const configurationReader = useMemo(() => createConfigurationReader(client), [client]);
  const [logs, setLogs] = useState(null);
  const [system, setSystem] = useState(null);
  const [config, setConfig] = useState(null);
  const [configurationSection, setConfigurationSection] = useState('acquisition');
  const [quickSetupOpen, setQuickSetupOpen] = useState(false);
  useEffect(() => {if (initialQuickSetup) setQuickSetupOpen(true);}, [initialQuickSetup]);
  const [quickSetupPending, setQuickSetupPending] = useState(false);
  const [forwardingStep, setForwardingStep] = useState(0);
  const [selectedForwardChannel, setSelectedForwardChannel] = useState('');
  const [selectedRuntimeChannel, setSelectedRuntimeChannel] = useState(null);
  const [configurationOrigin, setConfigurationOrigin] = useState(null);
  const [channels, setChannels] = useState(null);
  const [history, setHistory] = useState(null);
  const [importHistory, setImportHistory] = useState(null);
  const [audit, setAudit] = useState(null);
  const [points, setPoints] = useState(null);
  const [eventQueue, setEventQueue] = useState(null);
  const [forwardQueue, setForwardQueue] = useState(null);
  const [queueManagement, setQueueManagement] = useState({});
  const [storage, setStorage] = useState(null);
  const [metrics, setMetrics] = useState(null);
  const [pointFilters, setPointFilters] = useState(initialPointFilters);
  const [pointQuery, setPointQuery] = useState(initialPointFilters);
  const [logFilters, setLogFilters] = useState(initialLogFilters);
  const [logQuery, setLogQuery] = useState(initialLogFilters);
  const [logsPaused, setLogsPaused] = useState(false);
  const [offsets, setOffsets] = useState({ channels: 0, history: 0, audit: 0, points: 0, importHistory: 0 });
  const [selectedChannel, setSelectedChannel] = useState(null);
  const [editor, setEditor] = useState("");
  const [channelDraft, setChannelDraft] = useState(null);
  const [mappingDraft, setMappingDraft] = useState(null);
  const [pointDraft, setPointDraft] = useState(null);
  const [pointImportState, setPointImportState] = useState(null);
  const [storageDraft, setStorageDraft] = useState(null);
  const [resourceDraft, setResourceDraft] = useState(null);
  const [iec61850Catalogs, setIec61850Catalogs] = useState({});
  const [readBindingIds, setReadBindingIds] = useState({});
  const [editorRevision, setEditorRevision] = useState(null);
  const [dirty, setDirty] = useState(false);
  const [connectionError, setConnectionError] = useState(null);
  const [actionError, setActionError] = useState(null);
  const [feedback, setFeedback] = useState("");
  const [busy, setBusy] = useState(false);
  const [pendingOperation, setPendingOperation] = useState(null);
  const [pendingCommands, setPendingCommands] = useState({});
  const [confirmation, setConfirmation] = useState(null);
  const [eventState, setEventState] = useState("连接中");
  const [lastUpdated, setLastUpdated] = useState(null);
  const requestSequence = useRef(0);
  const configRef = useRef(null);
  const refreshInFlight = useRef(false);
  const refreshQueued = useRef(false);
  const logsRequested = useRef(false);
  const mounted = useRef(true);
  useEffect(() => {
    mounted.current = true;
    return () => { mounted.current = false; };
  }, []);
  const editorRef = useRef({ modified: false, revision: null });
  editorRef.current = { modified: dirty || quickSetupPending || Boolean(channelDraft) || Boolean(mappingDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft), revision: editorRevision };
  const quickPreviewRef = useRef(null);
  quickPreviewRef.current = {dirty, editorRevision, draftRevision: config?.draftRevision, state: config?.state, canConfigure, busy, connectionError, pendingOperation, otherForm: Boolean(channelDraft || mappingDraft || pointDraft || pointImportState || storageDraft || resourceDraft)};
  useEffect(() => registerNavigationGuard?.(to => {
    if (!editorRef.current.modified || to === '/configuration') return true;
    if (to === '/login') return window.confirm('断开连接将丢弃尚未保存的编辑，是否继续？');
    setFeedback('请先保存或取消当前编辑，再离开工程配置。'); return false;
  }), [registerNavigationGuard]);
  useEffect(() => {
    const warn = event => {if (editorRef.current.modified) {event.preventDefault(); event.returnValue = '';}};
    window.addEventListener('beforeunload', warn); return () => window.removeEventListener('beforeunload', warn);
  }, []);

  const locatedChannel = useMemo(() => {
    if (configurationOrigin?.id && (editorRevision === null || editorRevision !== config?.draftRevision))
      return {status: 'loading', message: '正在核对最新草稿版本，暂不能定位通道。'};
    return resolveDraftChannel(editor, configurationOrigin);
  }, [editor, configurationOrigin, editorRevision, config?.draftRevision]);
  useEffect(() => {
    if (active !== 'settings') {setConfigurationOrigin(null); return;}
  }, [active]);
  useEffect(() => {
    if (active !== 'settings' || !configurationOrigin?.id || editorRef.current.modified) return;
    const id = locatedChannel.status === 'ready' ? configurationOrigin.id : '';
    if (configurationOrigin.section === 'forwarding') setSelectedForwardChannel(id);
    else setSelectedChannel(id);
  }, [active, configurationOrigin, locatedChannel, editorRevision]);

  const acceptConfig = useCallback((snapshot, force = false) => {
    const { project, ...status } = snapshot;
    setConfig(status);
    configRef.current = status;
    if (force) {
      client.beginScope();
      requestSequence.current += 1;
      if (refreshInFlight.current) refreshQueued.current = true;
    }
    if (snapshot.operation?.state === "running") setPendingOperation(snapshot.operation.id);
    configurationReader.remember(snapshot);
    if (Object.hasOwn(snapshot, "project") && (force || (!editorRef.current.modified && editorRef.current.revision !== snapshot.draftRevision))) {
      setEditor(JSON.stringify(project, null, 2));
      setEditorRevision(snapshot.draftRevision);
      setDirty(false);
      if (force) { setChannelDraft(null); setMappingDraft(null); setPointDraft(null); setPointImportState(null); setStorageDraft(null); setResourceDraft(null); }
      editorRef.current = { modified: false, revision: snapshot.draftRevision };
    }
  }, [configurationReader, client]);

  const refresh = useCallback(async ({ forceLogs = false } = {}) => {
    if (!mounted.current) return;
    if (forceLogs) logsRequested.current = true;
    if (refreshInFlight.current) { refreshQueued.current = true; return; }
    refreshInFlight.current = true;
    try {
    const sequence = ++requestSequence.current;
    const readLogs = active === "logs" && (!logsPaused || forceLogs || logsRequested.current);
    if (readLogs) logsRequested.current = false;
    const requests = [["system", client.system()], ["config", client.configStatus()]];
    const resource = ["acquisition", "forwarding", "status"].includes(active) ? "channels" : readLogs ? "audit" : active === "points" ? "points" : active === "settings" ? "history" : null;
    if (resource) requests.push([resource, resource === "points" ? client.points(offsets.points, 50, pointQuery) : client[resource](offsets[resource], resource === "channels" ? 100 : 50)]);
    if (active === "settings") requests.push(["importHistory", client.importHistory(offsets.importHistory, 25)], ["storage", client.storage()]);
    if (active === "status") requests.push(["eventQueue", client.eventQueueStatus()], ["forwardQueue", client.forwardQueueStatus()]);
    if (["home", "status"].includes(active)) requests.push(["metrics", client.metrics()]);
    if (readLogs) requests.push(["logs", client.logs(offsets.logs || 0, 50, logQuery)]);
    const results = await Promise.allSettled(requests.map(([, promise]) => promise));
    if (sequence !== requestSequence.current) return;
    const failures = results.flatMap((item, index) => item.status === "rejected" ? [{ resource: requests[index][0], error: item.reason }] : []);
    for (let index = 0; index < requests.length; index += 1) {
      if (results[index].status !== "fulfilled") continue;
      const value = results[index].value;
      ({ system: setSystem, config: acceptConfig, channels: setChannels, history: setHistory, importHistory: setImportHistory, audit: setAudit, points: setPoints, eventQueue: setEventQueue, forwardQueue: setForwardQueue, storage: setStorage, metrics: setMetrics, logs: setLogs })[requests[index][0]](value);
    }
    if (active === "settings" && results[1].status === "fulfilled") {
      try {
        const snapshot = await configurationReader.readDraft({ active, status: results[1].value,
          editorRevision: editorRef.current.revision, modified: editorRef.current.modified });
        if (sequence !== requestSequence.current) return;
        if (snapshot && !editorRef.current.modified) {
          if (snapshot.draftRevision === results[1].value.draftRevision) acceptConfig({ ...results[1].value, project: snapshot.project });
          else refreshQueued.current = true;
        }
      } catch (error) { failures.push({ resource: "config", error }); }
    }
    if (sequence !== requestSequence.current) return;
    const { connectionError: disconnected, queryError } = classifyManagementReadErrors(failures);
    setConnectionError(disconnected);
    if (queryError) setActionError(queryError);
    onSystem(disconnected || results[0].status !== "fulfilled" ? null : results[0].value);
    if (!failures.length) setLastUpdated(new Date());
    } finally {
      refreshInFlight.current = false;
      if (refreshQueued.current) {
        refreshQueued.current = false;
        if (mounted.current) refreshRef.current();
      }
    }
  }, [client, active, offsets, onSystem, acceptConfig, configurationReader, pointQuery, logQuery, logsPaused]);
  const refreshRef = useRef(refresh);
  refreshRef.current = refresh;

  useEffect(() => {
    refresh();
    const timer = window.setInterval(refresh, 3000);
    return () => { window.clearInterval(timer); requestSequence.current += 1; };
  }, [refresh]);

  useEffect(() => {
    let closed = false, socket, reconnect, eventRefresh;
    async function connect() {
      try {
        const { ticket } = await client.eventsTicket();
        if (closed) return;
        const url = new URL("/api/v1/events", window.location.href);
        url.protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
        url.searchParams.set("ticket", ticket);
        socket = new WebSocket(url);
        socket.onopen = () => { if (!closed) { setEventState("已连接"); refreshRef.current(); } };
        socket.onmessage = () => {
          if (closed || eventRefresh) return;
          eventRefresh = window.setTimeout(() => {
            eventRefresh = null;
            if (!closed) refreshRef.current();
          }, 500);
        };
        socket.onclose = () => { if (!closed) { setEventState("重连中 · 继续轮询"); reconnect = window.setTimeout(connect, 5000); } };
        socket.onerror = () => socket.close();
      } catch {
        if (!closed) { setEventState("不可用 · 继续轮询"); reconnect = window.setTimeout(connect, 5000); }
      }
    }
    connect();
    return () => { closed = true; window.clearTimeout(reconnect); window.clearTimeout(eventRefresh); socket?.close(); };
  }, [client]);

  useEffect(() => {
    if (!pendingOperation) return;
    let cancelled = false;
    async function poll() {
      try {
        const operation = await client.operation(pendingOperation);
        if (cancelled || operation.state === "running") return;
        setPendingOperation(null);
        if (operation.state === "succeeded") setFeedback("配置操作已完成，已重新读取服务运行版本。");
        else setActionError(operation.error || { message: "配置操作失败，请检查服务返回的原因。" });
        refreshRef.current();
      } catch (error) { if (!cancelled) setActionError(error); }
    }
    poll();
    const timer = window.setInterval(poll, 1000);
    return () => { cancelled = true; window.clearInterval(timer); };
  }, [client, pendingOperation]);

  useEffect(() => {
    if (!channels) return;
    const incomplete = channels.items.find((channel) => {
      const pending = pendingCommands[channel.id];
      return pending && (channel.state === "error" || (Date.now() - pending.startedAt > 15000 && channel.state !== (pending.command === "stop" ? "stopped" : "running")));
    });
    if (incomplete) setActionError({ message: `${incomplete.name} 尚未达到请求的状态，当前为${stateLabel(incomplete.state)}。请检查连接与通道配置。`, code: "command_not_confirmed" });
    setPendingCommands((current) => {
      const next = { ...current };
      for (const channel of channels.items) {
        const pending = next[channel.id];
        if (pending && ((pending.command === "stop" && channel.state === "stopped") || (pending.command !== "stop" && channel.state === "running") || channel.state === "error" || Date.now() - pending.startedAt > 15000)) delete next[channel.id];
      }
      return next;
    });
  }, [channels]);

  async function act(operation) {
    setActionError(null); setFeedback(""); setBusy(true);
    try { await operation(); } catch (error) { setActionError(error); } finally { setBusy(false); }
  }
  function queryPoints(reset = false) {
    const query = reset ? { ...initialPointFilters } : { ...pointFilters, q: pointFilters.q.trim(), channelId: pointFilters.channelId.trim() };
    setPointFilters(query); setPointQuery(query); setPoints(null);
    setOffsets((current) => ({ ...current, points: 0 }));
    setActionError(null); setFeedback(reset ? "点位筛选已重置。" : "已应用点位筛选，从第一页查询。" );
  }
  function queryLogs(reset = false) {
    try {
      const fields = reset ? { ...initialLogFilters } : logFilters;
      const query = { ...fields, q: fields.q.trim(), resource: fields.resource.trim(),
        from: fields.from ? new Date(fields.from).toISOString() : "", to: fields.to ? new Date(fields.to).toISOString() : "" };
      if (query.from && query.to && query.from >= query.to) throw new Error("开始时间必须早于结束时间。");
      if (reset) setLogFilters(fields);
      setLogQuery(query); setLogs(null); logsRequested.current = true;
      setOffsets((current) => ({ ...current, logs: 0 }));
      setActionError(null); setFeedback(reset ? "日志筛选已重置。" : `已应用日志筛选，从第一页查询。${logsPaused ? "自动更新仍暂停。" : ""}`);
    } catch (error) { setActionError({ message: error.message || "请填写有效的时间范围。" }); }
  }
  async function openLogChannel(resourceId) {
    await act(async () => {
      let offset = 0;
      while (true) {
        const page = await client.channels(offset, 100);
        const match = page.items.find((item) => item.id === resourceId);
        if (match) {
          setChannels(page); setSelectedRuntimeChannel(match.id);
          setOffsets((current) => ({ ...current, channels: offset }));
          onNavigate("status"); setFeedback(`已定位关联通道 ${match.name || match.id}。`);
          return;
        }
        offset += 100;
        if (offset >= page.total) { setFeedback(`当前运行工程中没有通道 ${resourceId}；该记录可能属于其他资源或已移除的通道。`); return; }
      }
    });
  }
  async function reloadDraft() {
    if (pointImportState?.jobId && pointImportState.detail?.state !== "committed") {
      try { await client.cancelPointImport(pointImportState.jobId); }
      catch (error) { if (error.status !== 404) throw error; }
    }
    const previousStatus = configRef.current;
    const snapshot = await configurationReader.readDraft({ active: "settings", status: config, force: true });
    const currentStatus = configRef.current;
    if (currentStatus.draftRevision !== previousStatus.draftRevision && currentStatus.draftRevision !== snapshot.draftRevision) {
      throw new Error("草稿在读取期间再次更新。未保存内容已保留，请重新读取。");
    }
    acceptConfig(currentStatus !== previousStatus && currentStatus.draftRevision === snapshot.draftRevision ? { ...snapshot, ...currentStatus, project: snapshot.project } : snapshot, true);
    setFeedback(`已重新读取草稿 ${snapshot.draftRevision}。`);
  }
  function storageChanged(snapshot) {
    requestSequence.current += 1;
    setStorage(snapshot);
    refreshRef.current();
  }
  const blocked = busy || Boolean(queueManagement.pending) || Boolean(resourceDraft?.busy) || Boolean(storageDraft?.pending) || Boolean(connectionError) || Boolean(pendingOperation) || ["applying", "recovering"].includes(config?.state);
  const pendingConfigurationForm = quickSetupPending || !!channelDraft || !!mappingDraft || !!pointDraft || !!pointImportState || !!storageDraft || !!resourceDraft;
  function selectConfigurationSection(next) {
    if (!['acquisition', 'forwarding', 'publication', 'maintenance'].includes(next) ||
        !canSwitchConfigurationSection({current: configurationSection, next, pending: pendingConfigurationForm, busy: blocked})) return;
    setConfigurationSection(next);
  }
  function openRuntimeConfiguration(record) {
    if (!canConfigure || blocked || editorRef.current.modified) {
      setFeedback('请先完成当前编辑或操作，再从运行页定位配置。'); return;
    }
    const origin = record ? runtimeChannelReference(record, active)
      : {from: active, section: active === 'forwarding' ? 'forwarding' : 'acquisition'};
    if (!origin) {setFeedback('该运行通道角色尚不支持自动定位，请从配置目录核对。'); return;}
    if (onNavigate('settings') === false) return;
    setConfigurationOrigin(origin);
    setConfigurationSection(origin.section);
    setSelectedChannel(''); setSelectedForwardChannel(''); setForwardingStep(0);
  }
  function openQuickSetup() {
    if (!canConfigure || blocked || editorRef.current.modified) return;
    if (onNavigate('settings') === false) return;
    setConfigurationOrigin(null); setConfigurationSection('acquisition'); setQuickSetupOpen(true);
  }
  function returnToRuntime() {
    if (!configurationOrigin || blocked || editorRef.current.modified) {
      setFeedback('请先保存、取消或核验当前编辑，再返回运行页面。'); return;
    }
    if (onNavigate(configurationOrigin.from) !== false) setConfigurationOrigin(null);
  }
  const draftBlocked = blocked || editorRevision === null || Boolean(channelDraft) || Boolean(mappingDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft);
  const channelPage = channels?.items || [];
  // Protocol roles come from the service; a channel is never classified from a demo fixture.
  const roleText = (role) => ({ client: "采集", receiver: "采集", server: "转发", sender: "转发" })[role] || role;
  const visibleChannels = active === "status" ? channelPage : channelPage.filter((channel) => roleText(channel.role) === (active === "forwarding" ? "转发" : "采集") || !["采集", "转发"].includes(roleText(channel.role)));
  const channel = visibleChannels.find((item) => item.id === selectedRuntimeChannel);
  const Icon = icons[active];
  const changeOffset = (key, offset) => {
    if (key === "logs" || key === "audit") logsRequested.current = true;
    setOffsets((current) => ({ ...current, [key]: offset }));
  };
  const channelView = row => ({...row,settings:row.config,roleLabel:roleText(row.role),statusLabel:stateLabel(row.state)});
  const channelActions = row => <div className="management-row-actions">{["start", "stop", "restart"].map(command => <button key={command} className="text-button" disabled={blocked || Boolean(pendingCommands[row.id])} onClick={()=>act(async()=>{await client.command(row.id,command);setPendingCommands(current=>({...current,[row.id]:{command,startedAt:Date.now()}}));setFeedback(`已提交${{start:"启动",stop:"停止",restart:"重启"}[command]}请求，等待服务实际状态。`);await refreshRef.current();})}>{{start:"启动",stop:"停止",restart:"重启"}[command]}</button>)}{pendingCommands[row.id] && <small>等待实际状态（最长 15 秒）</small>}</div>;
  const channelMetrics = [{label:"接收事件 / 提交请求",render:row=>`${row.statistics?.receivedPoints || "0"} / ${row.statistics?.submittedPoints || "0"}`},{label:"接收 / 提交速率（次/秒）",render:row=><>{metricRate(row.statistics?.rates?.receivedPointsPerSecond)} / {metricRate(row.statistics?.rates?.submittedPointsPerSecond)}<small>窗口 {((row.statistics?.rateWindowMs || 0) / 1000).toFixed(2)} 秒</small></>},{label:"请求队列 待提交 / 处理中 / 容量",render:row=>`${row.statistics?.queued ?? "—"} / ${row.statistics?.inFlight ?? "—"} / ${row.statistics?.queueCapacity ?? "—"}`},{label:"失败 / 超时",render:row=>`${row.statistics?.failedRequests || "0"} / ${row.statistics?.timedOutRequests || "0"}`}];

  return <div className="utility-page management-workspace">
    <div className="page-header"><div className="page-heading"><div className="page-heading-icon"><Icon size={28} /></div><div><h1>{titles[active]}</h1><p>Forwarder 实际数据 · {lastUpdated ? `更新于 ${lastUpdated.toLocaleTimeString()}` : "正在读取服务"}</p></div></div><button className="ghost-button" onClick={() => { refresh({ forceLogs: true }); if (active === "logs" && logsPaused) setFeedback("已请求手动刷新；日志自动更新仍暂停。"); }}>刷新</button></div>
    <Notice error={connectionError} />
    {connectionError && <div className="management-connection-actions"><span>{system ? "当前显示的是最近一次快照，操作已暂停。" : "尚未取得服务快照，操作不可用。"}</span><button className="ghost-button" onClick={onDisconnect}>重新输入令牌</button></div>}
    <Notice error={actionError}>{feedback}</Notice>
    {!system && !connectionError && <div className="panel empty-state">正在连接 Forwarder…</div>}
    {(active === "home" || active === "status") && system && <>
      <section className="home-service-banner"><div><span className="eyebrow">FORWARDER SERVICE</span><h2>{stateLabel(system.runtimeState)}</h2><p>独立本地管理 · {system.version} · API v{system.apiVersion}</p></div><div className="service-banner-meta"><div><span>运行时间</span><strong>{Math.floor(system.uptimeSeconds / 60)} 分钟</strong></div><div><span>运行配置</span><strong>{system.activeRevision || "尚未应用"}</strong></div><div><span>事件连接</span><strong>{eventState}</strong></div></div></section>
      <div className="stat-grid four">{[["通道总数", system.channelCount], ["点位总数", system.pointCount], ["配置状态", stateLabel(system.configurationState)], ["草稿版本", config?.draftRevision || "—"]].map(([label, value]) => <div key={label} className="stat-tile"><div><span>{label}</span><strong>{value}</strong></div></div>)}</div>
      <RuntimeMetrics metrics={metrics} system={system} stale={Boolean(connectionError)} />
      {active === "home" && <section className="panel management-section"><h2>管理入口</h2><p>查看实际通道，或编辑、校验和应用本地工程配置。</p><div className="management-row-actions"><button className="primary-button" disabled={!canConfigure || blocked} onClick={openQuickSetup}>采集转发快捷配置</button><button className="ghost-button" onClick={() => onNavigate("acquisition")}>查看通道</button><button className="ghost-button" onClick={() => onNavigate("settings")}>管理配置</button><button className="ghost-button" onClick={() => onNavigate("logs")}>查看审计</button></div></section>}
    </>}
    {["acquisition", "forwarding", "status"].includes(active) && <section className="panel management-section management-channel-statistics"><h2>服务通道</h2><p>启停是运行命令。通道配置保存在工程草稿中，经校验和应用后生效。</p><button className="ghost-button" disabled={!canConfigure || blocked} onClick={() => openRuntimeConfiguration()}>管理通道定义</button><ChannelList channels={visibleChannels.map(channelView)} selectedId={selectedRuntimeChannel} onSelect={setSelectedRuntimeChannel} actions={channelActions} columns={channelMetrics} loading={!channels} emptyText="当前页没有对应方向的通道"/><Pager page={channels} offset={offsets.channels} limit={100} onChange={(value) => changeOffset("channels", value)} />{channel && <ChannelDetail channel={channelView(channel)}><pre>{JSON.stringify({config:channel.config,statistics:channel.statistics},null,2)}</pre><button className="ghost-button" disabled={!canConfigure || blocked || !runtimeChannelReference(channel, active)} onClick={()=>openRuntimeConfiguration(channel)}>在工程草稿中编辑</button>{channel.protocol === "iec61850" && channel.role === "client" && <form onSubmit={event => {event.preventDefault();act(async () => {await client.readBinding(channel.id, readBindingIds[channel.id] || "");setFeedback("MMS 单值读取已受理；请查看实际点值与运行日志确认完成。单值 Read 不融合品质/时标，结果为 Suspect 且无源时标；报告采集按配置融合 q/t。");await refreshRef.current();});}}><h4>MMS 单值读取</h4><label className="setting-field"><span>已应用工程的输入绑定 ID</span><input value={readBindingIds[channel.id] || ""} required disabled={blocked} onChange={event => setReadBindingIds(current => ({...current, [channel.id]: event.target.value}))}/></label><p>仅对启用的 Observe 输入绑定读取当前值，不用于控制。HTTP 202 代表受理，完成/失败以点快照和运行日志为准。</p><button type="submit" className="ghost-button" disabled={blocked || channel.state !== "running" || !readBindingIds[channel.id]}>读取 MMS 当前值</button></form>}</ChannelDetail>}</section>}
    {active === "status" && <section className="panel management-section">
      <div className="panel-heading"><h2>本地持久事件队列</h2><span>{eventQueue ? eventQueue.ready ? "队列已就绪" : "队列未就绪" : "正在读取"}</span></div>
      <p>SOE 保存在本机，尚未接通事件上送。本地持久化不代表 SCADA 已确认接收。</p>
      {eventQueue && <>
        <div className="management-revisions">
          <div><span>已保存事件 / 容量</span><strong>{eventQueue.count} / {eventQueue.maximumEvents} 条</strong></div>
          <div><span>事件正文 / 容量</span><strong>{(eventQueue.bytes / 1048576).toFixed(2)} / {(eventQueue.maximumBytes / 1048576).toFixed(0)} MiB</strong></div>
          <div><span>待写入 / 待读取请求</span><strong>{eventQueue.pendingWrites} / {eventQueue.pendingRequests}</strong></div>
          <div><span>失败操作</span><strong>{eventQueue.failedOperations}</strong></div>
        </div>
        {eventQueue.lastError && <Notice error={{ code: eventQueue.lastError, message: eventQueue.lastErrorMessage || "本地事件持久化存在错误，请检查服务状态。" }} />}
        <div className="management-revisions">
          <div><span>SOE 采集器</span><strong>{eventQueue.collector.attached ? "已订阅运行工程" : "未订阅"}</strong></div>
          <div><span>支持 / 不支持的输入绑定</span><strong>{eventQueue.collector.supportedBindings} / {eventQueue.collector.unsupportedBindings}</strong></div>
          <div><span>已提交持久写入 / 拒绝事件</span><strong>{eventQueue.collector.queuedEvents} / {eventQueue.collector.rejectedEvents}</strong></div>
          <div><span>采集配置版本</span><strong>{eventQueue.collector.effectiveConfigRevision || "无"}</strong></div>
        </div>
        <p>采集器支持 IEC104 Client 与 IEC61850 MMS 报告中的输入 SOE；完整源时标及来源校验通过后才入队。已提交写入数量不等于已落盘数量；以队列记录和错误信息为准。</p>
      </>}
    </section>}
    {active === "status" && <EventQueueBrowser client={client} disabled={blocked} />}
    {active === "status" && <ForwardQueueStatus snapshot={forwardQueue} stale={Boolean(connectionError)} />}
    {active === "status" && <ForwardQueueManagement client={client} snapshot={forwardQueue} disabled={blocked} restoreDisabled={dirty || Boolean(channelDraft) || Boolean(mappingDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} draftRevision={config?.draftRevision} state={queueManagement} setState={setQueueManagement} onFeedback={setFeedback} onError={setActionError} onRestored={snapshot=>{acceptConfig(snapshot,true);refreshRef.current();}} onNavigate={onNavigate}/>}
    {active === "settings" && config && <>
      {configurationOrigin && <section className="panel management-section" aria-label="运行来源与草稿定位">
        <div className="panel-heading"><h2>来自{titles[configurationOrigin.from] || '运行页面'}</h2><button type="button" className="ghost-button" disabled={blocked || editorRef.current.modified} onClick={returnToRuntime}>返回{titles[configurationOrigin.from] || '运行页面'}</button></div>
        {configurationOrigin.id && <><p>通道 ID：<strong>{configurationOrigin.id}</strong>{locatedChannel.channel?.name && <> · 草稿名称：{locatedChannel.channel.name}</>}</p><p role="status">{editorRevision === null ? '正在读取完整草稿，请稍候。' : locatedChannel.message}</p></>}
      </section>}
      {editorRevision === null && <div className="panel empty-state" role="status">正在按需读取工程草稿…</div>}
      <details className="panel management-section management-version-details"><summary>版本与运行状态 · 草稿 {config.draftRevision || "无"} · {stateLabel(config.state)}</summary><div className="management-revisions">{[["当前运行", config.activeRevision], ["草稿", config.draftRevision], ["已校验", config.validatedRevision], ["可回滚版本", config.previousRevision]].map(([label, value]) => <div key={label}><span>{label}</span><strong>{value || "无"}</strong></div>)}</div></details>
      {config.lastError && <Notice error={{ message: config.lastError }} />}{pendingOperation && <p role="status">操作 {pendingOperation} 正在执行，等待服务完成。</p>}
      <ConfigurationNavigation items={['acquisition', 'forwarding', 'publication', 'maintenance'].map(id => ({id}))}
        current={configurationSection} pending={pendingConfigurationForm} busy={blocked} onSelect={selectConfigurationSection}/>
      {pendingConfigurationForm && <p role="status">请先写入、关闭或取消当前表单，再切换配置模块。</p>}
      {dirty && <p role="status">工程编辑区有未保存修改。可继续配置其他模块，完成后到“保存与应用”保存完整草稿。</p>}
      {(dirty || pendingConfigurationForm) && editorRevision !== config.draftRevision && <Notice error={{message: "服务草稿已更新。当前编辑已保留，请核对并重新读取草稿，避免覆盖其他修改。", code: "revision_conflict"}}/>}
      <div id="local-configuration-acquisition" className="pc-configuration-section" hidden={configurationSection !== 'acquisition'}>
      <details className="panel management-section management-quick-panel" open={quickSetupOpen} onToggle={event => setQuickSetupOpen(event.currentTarget.open)}><summary>采集转发快捷配置</summary>
      <Iec104Setup client={client} disabled={!canConfigure || draftBlocked || dirty} onPendingChange={setQuickSetupPending} onError={setActionError} onPreview={(result) => {const latest=quickPreviewRef.current;if (!latest.canConfigure || latest.busy || latest.connectionError || latest.pendingOperation || ["applying", "recovering"].includes(latest.state) || latest.otherForm || latest.dirty || latest.editorRevision !== editorRevision || latest.draftRevision !== config?.draftRevision) {setActionError({message: "工程或权限状态已变化，未替换编辑区；请核对后重新生成。"});return false;}setEditor(JSON.stringify(result.project, null, 2));setDirty(true);setActionError(null);setFeedback(`已生成 ${result.pointCount} 点采集转发配置，尚未保存或应用。请检查下方工程内容。`);return true;}} />
      </details>
      {editorRevision !== null && <details className="management-advanced-acquisition" open={!quickSetupOpen || !!configurationOrigin}><summary>详细采集配置</summary><AcquisitionPage className="panel management-section" ready
        pending={quickSetupPending || !!channelDraft || !!pointDraft || !!mappingDraft || !!pointImportState || !!storageDraft || !!resourceDraft}
        contextSummary={`配置归属：本地 Forward · 草稿 ${editorRevision}`}
        editResult={forwardConfigurationResult({modified: editorRef.current.modified, revision: editorRevision})}
        tools={<>
        <Iec61850ResourceImport client={client} text={editor} revision={editorRevision} disabled={blocked || quickSetupPending || Boolean(channelDraft) || Boolean(pointDraft) || Boolean(mappingDraft) || Boolean(pointImportState) || Boolean(storageDraft)} state={resourceDraft} setState={setResourceDraft} catalogs={iec61850Catalogs} onCatalog={(id, catalog) => setIec61850Catalogs(current => ({...current, [id]: catalog}))} onChange={text => {if (text !== editor) {setEditor(text);setDirty(true);}}} onFeedback={setFeedback} onError={setActionError}/>
        <PointTableImport client={client} text={editor} revision={editorRevision} serverRevision={config.draftRevision} disabled={blocked || quickSetupPending || dirty || Boolean(channelDraft) || Boolean(pointDraft) || Boolean(mappingDraft) || Boolean(storageDraft) || Boolean(resourceDraft)} state={pointImportState} setState={setPointImportState} onCommitted={snapshot => {acceptConfig(snapshot, true);setFeedback(`导入已提交为草稿 ${snapshot.draftRevision}，尚未应用；请校验并应用。`);refreshRef.current();}} onFeedback={setFeedback} onError={setActionError}/>
        </>}
        renderChannels={({onSelectChannel, renderDevicePoints}) => <ChannelDraftEditor channelScope="acquisition" renderDevicePoints={renderDevicePoints} scopeLocked={quickSetupPending || !!pointDraft || !!mappingDraft || !!pointImportState || !!storageDraft || !!resourceDraft} selected={selectedChannel} onSelect={id => {setSelectedChannel(id); onSelectChannel(id);}} editor={channelDraft} setEditor={setChannelDraft} catalogs={iec61850Catalogs} text={editor} revision={editorRevision} disabled={blocked || quickSetupPending || Boolean(mappingDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} onChange={text=>{setEditor(text);setDirty(true);}} onFeedback={setFeedback}/>}
        renderPoints={({channelId}) => <PointDraftEditor key={channelId || 'total'} fixedChannelId={channelId} catalogs={iec61850Catalogs} text={editor} revision={editorRevision} disabled={blocked || quickSetupPending || Boolean(channelDraft) || Boolean(mappingDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} draft={pointDraft} setDraft={setPointDraft} onChange={text=>{setEditor(text);setDirty(true);}} onFeedback={setFeedback}/>}
      /></details>}
      {editorRevision !== null && <details className="panel management-section pc-acquisition-bindings"><summary>采集输入绑定</summary>
        <MappingDraftEditor kinds={['bindings']} bindingMode={0} title="采集输入绑定" text={editor} revision={editorRevision} disabled={blocked || quickSetupPending || Boolean(channelDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} draft={mappingDraft} setDraft={setMappingDraft} catalogs={iec61850Catalogs} onChange={text=>{setEditor(text);setDirty(true);}} onFeedback={setFeedback}/>
      </details>}
      </div>
      <div id="local-configuration-forwarding" className="pc-configuration-section" hidden={configurationSection !== 'forwarding'}>
      {editorRevision !== null && <section className="panel management-section" aria-label="本地转发配置">
        <h2>转发配置</h2><p>配置目标连接、输出点表与路由策略，再保存和校验完整工程草稿。</p>
        <ForwardingWorkflow step={forwardingStep} onStepChange={setForwardingStep}
          locked={blocked || !!channelDraft || !!mappingDraft || !!pointDraft || !!pointImportState || !!storageDraft || !!resourceDraft}>
          {forwardingStep === 0 && <ChannelDraftEditor channelScope="forwarding" selected={selectedForwardChannel} onSelect={setSelectedForwardChannel} editor={channelDraft} setEditor={setChannelDraft} catalogs={iec61850Catalogs} text={editor} revision={editorRevision} disabled={blocked || Boolean(mappingDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} onChange={text=>{setEditor(text);setDirty(true);}} onFeedback={setFeedback}/>}
          {(forwardingStep === 1 || forwardingStep === 2) && <MappingDraftEditor key={forwardingStep} kinds={forwardingStep === 1 ? ['bindings', 'mappingGroups', 'mappings'] : ['forwardRules']} bindingMode={1} title={forwardingStep === 1 ? '输出绑定与点值转换' : '转发路由与发送策略'} text={editor} revision={editorRevision} disabled={blocked || Boolean(channelDraft) || Boolean(pointDraft) || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft)} draft={mappingDraft} setDraft={setMappingDraft} catalogs={iec61850Catalogs} onChange={text=>{setEditor(text);setDirty(true);}} onFeedback={setFeedback}/>}
          {forwardingStep === 3 && <><h3>检查与保存</h3><p>当前运行版本：{config.activeRevision || '无'} · 草稿版本：{config.draftRevision || '无'} · 已校验版本：{config.validatedRevision || '无'}</p><p>{dirty ? '编辑区有未保存修改，请先保存完整草稿，再执行服务器校验。' : '服务器校验通过后可申请应用；以服务返回的实际运行版本为准。'}</p><p>输出地址、路由可达性和图环由服务器完整校验。步骤切换不会保存或应用配置。</p><button type="button" onClick={() => selectConfigurationSection('publication')}>前往保存、校验与应用</button></>}
        </ForwardingWorkflow>
      </section>}
      </div>
      <div id="local-configuration-publication" className="pc-configuration-section" hidden={configurationSection !== 'publication'}>
      <section id="local-configuration-save" tabIndex={-1} className="panel management-section"><h2>保存、检查与应用</h2>
        <details><summary>高级 JSON 编辑与导入</summary><button className="ghost-button" disabled={busy || editorRevision === null} onClick={() => act(async () => {downloadJson(`forwarder-draft-${editorRevision}.json`, JSON.parse(editor));setFeedback("当前编辑区工程已导出；未保存修改不会因此生效。");})}>导出工程 JSON</button><p>编辑 Framework schemaVersion 6 工程。保存只创建草稿；校验通过后才能应用。协议配置、通道和映射均以此工程为准。</p>
        <label className="management-import">从本地 JSON 文件载入编辑区<input type="file" accept=".json,application/json" disabled={draftBlocked} onChange={async (event) => { const file = event.target.files?.[0]; if (!file) return; if (file.size > 8 * 1024 * 1024) { setActionError({ message: "工程文件不能超过 8 MiB。" }); return; } try { const text = await file.text(); JSON.parse(text); setEditor(text); setDirty(true); setFeedback("文件已载入编辑区，尚未保存或应用。"); setActionError(null); } catch { setActionError({ message: "文件不是有效 JSON，未修改编辑区。" }); } event.target.value = ""; }} /></label>
        <textarea className="management-editor" aria-label="工程 JSON 草稿" spellCheck="false" disabled={busy || Boolean(storageDraft?.pending) || Boolean(resourceDraft) || editorRevision === null} value={editor} onChange={(event) => { setEditor(event.target.value); setDirty(true); }} />
        </details>
        <div className="management-row-actions"><button className="primary-button" disabled={draftBlocked || !dirty} onClick={() => act(async () => { const {snapshot, result} = await saveForwardConfiguration(client, {text: editor, expectedRevision: editorRevision}); acceptConfig(snapshot, true); setFeedback(result.message); await refreshRef.current(); })}>保存草稿</button><button className="ghost-button" disabled={draftBlocked || dirty} onClick={() => act(async () => { await client.validate(config.draftRevision); setFeedback(`草稿 ${config.draftRevision} 校验通过。`); await refreshRef.current(); })}>校验草稿</button><button className="ghost-button" disabled={draftBlocked || dirty || config.validatedRevision !== config.draftRevision} onClick={() => setConfirmation("apply")}>应用草稿</button><button className="ghost-button" disabled={blocked || Boolean(pointImportState) || Boolean(storageDraft) || Boolean(resourceDraft) || !config.previousRevision} onClick={() => setConfirmation("rollback")}>回滚运行版本</button><button className="text-button" disabled={blocked} onClick={() => dirty || channelDraft || mappingDraft || pointDraft || pointImportState || storageDraft || resourceDraft ? setConfirmation("reload") : act(reloadDraft)}>重新读取草稿</button></div>
        {resourceDraft && <p role="status">SCL 表单尚未关闭；请写入原件或关闭表单，再编辑其他配置、保存、校验或应用。</p>}
        {channelDraft && <p role="status">通道定义尚未写入工程编辑区；请先完成或取消通道编辑，再保存、校验或应用。</p>}
        {pointImportState && <p role="status">点表导入尚未关闭；请完成提交，或取消任务并关闭导入后，再编辑、保存、校验或应用。</p>}
        {pointDraft && <p role="status">点定义尚未写入工程编辑区；请先完成或取消点编辑，再保存、校验或应用。</p>}
        {storageDraft && <p role="status">存储表单尚未关闭；请完成或取消存储操作，再修改工程或执行配置生命周期。</p>}
        {mappingDraft && <p role="status">映射表单尚未写入工程编辑区；请先完成或取消映射编辑，再保存、校验或应用。</p>}
        <p>{dirty ? "有未保存修改；切换页面会保留，刷新或断开连接后会丢失。" : `编辑区基于草稿 ${editorRevision}。`}</p>
      </section>
      </div>
      <div id="local-configuration-maintenance" className="pc-configuration-section" hidden={configurationSection !== 'maintenance'}>
      <StorageMaintenance client={client} snapshot={storage} draftRevision={config.draftRevision} disabled={blocked || dirty || Boolean(channelDraft) || Boolean(pointDraft) || Boolean(mappingDraft) || Boolean(pointImportState) || Boolean(resourceDraft)} state={storageDraft} setState={setStorageDraft} onFeedback={setFeedback} onError={setActionError} onChanged={storageChanged}/>
      <section className="panel management-section"><h2>点表导入记录</h2><p>已提交导入的来源与摘要随草稿持久保存。操作者表示单一管理令牌，预检通过后仍须校验并应用草稿。</p><DataTable columns={[["revision", "草稿版本"], ["source", "来源", row => <>{row.source.fileName}<small>{row.source.format.toUpperCase()} · {row.source.bytes} 字节</small>{row.source.sheetName && <small>{row.source.sheetName} · 表头第 {row.source.headerRow} 行</small>}</>], ["sha256", "文件 SHA256", row => <span className="mono">{row.source.sha256}</span>], ["rowCount", "追加点数"], ["operator", "操作者"], ["createdAt", "提交时间", row => dateLabel(row.createdAt)]]} rows={importHistory?.items || []} empty="尚无已提交导入"/><Pager page={importHistory} offset={offsets.importHistory} limit={25} onChange={value => changeOffset("importHistory", value)}/></section>
      <section className="panel management-section"><h2>配置历史</h2><DataTable columns={[["revision", "版本"], ["status", "状态"], ["createdAt", "创建时间"], ["sha256", "摘要"]]} rows={history?.items || []} /><Pager page={history} offset={offsets.history} onChange={(value) => changeOffset("history", value)} /></section>
      </div>
    </>}
    {active === "logs" && <section className="panel management-section">
      <div className="panel-heading"><h2>运行日志</h2><span>{logsPaused ? "自动更新已暂停" : "每 3 秒自动更新"}</span></div>
      <div className="management-row-actions"><button className="ghost-button" disabled={blocked} onClick={() => act(async () => {downloadJson("forwarder-diagnostics.json", await client.diagnostics());setFeedback("诊断文件已生成，包含通道状态和最近日志、审计，不包含管理令牌。");})}>导出诊断文件</button><button className={logsPaused ? "primary-button" : "ghost-button"} aria-pressed={logsPaused} onClick={() => {setLogsPaused(!logsPaused);setFeedback(logsPaused ? "已恢复日志与审计自动更新。" : "已暂停日志与审计自动更新；查询、翻页和手动刷新仍可用。");}}> {logsPaused ? "恢复自动更新" : "暂停自动更新"}</button></div>
      <p>通道状态、运行错误与转发失败；持久保存最近 2000 条。每秒最多保存 20 条，本次运行限流省略 {logs?.suppressed || "0"} 条。时间筛选使用浏览器本地时间；查询结果由服务分页返回。</p>
      <LogFilters value={logFilters} onChange={setLogFilters} onSearch={() => queryLogs()} onReset={() => queryLogs(true)} disabled={blocked} />
      <DataTable columns={[["id", "日志 ID"], ["time", "时间", (row) => dateLabel(row.time)], ["level", "级别", (row) => <span className={`management-log-level level-${row.level}`}>{{info:"信息",warning:"告警",error:"错误"}[row.level] || row.level}</span>], ["resource", "资源", (row) => row.resource && row.resource !== "runtime" ? <button className="text-button management-resource-link" disabled={blocked} title="在当前工程中查找关联通道" onClick={() => openLogChannel(row.resource)}>{row.resource}</button> : format(row.resource)], ["message", "内容"]]} rows={logs?.items || []} empty={logs ? "没有符合筛选条件的日志" : "正在读取日志…"} />
      <Pager page={logs} offset={offsets.logs || 0} disabled={blocked} onChange={(value) => changeOffset("logs", value)} />
    </section>}
    {active === "logs" && <section className="panel management-section"><h2>操作审计</h2><p>来自服务的管理操作记录，独立于运行日志。</p><DataTable columns={[["time", "时间"], ["action", "操作"], ["resource", "资源"], ["result", "结果"], ["traceId", "追踪 ID"]]} rows={audit?.items || []} /><Pager page={audit} offset={offsets.audit} disabled={blocked} onChange={(value) => changeOffset("audit", value)} /></section>}
    {active === "points" && <section className="panel management-section"><h2>实际点位</h2><p>查看已应用工程的点定义、当前值、品质和时标。通道筛选包含采集与转发绑定；未观测表示尚未收到当前值。点定义、IEC104 首版配置和 CSV/TSV/XLSX 追加导入入口位于配置管理。</p>
      <button className="ghost-button" onClick={() => onNavigate("settings")}>管理点定义</button>
      <PointFilters value={pointFilters} onChange={setPointFilters} onSearch={() => queryPoints()} onReset={() => queryPoints(true)} disabled={blocked} />
      <DataTable columns={[["id", "PointId"], ["name", "名称"], ["kind", "类型", (point) => ({0:"遥信",1:"遥测",status:"遥信",measurement:"遥测"})[point.kind] || format(point.kind)], ["value", "当前值", (point) => <span className="mono">{format(point.current?.value)}</span>], ["quality", "品质", (point) => <QualityValue current={point.current} />], ["sourceTime", "源时间", (point) => dateLabel(point.current?.sourceTime)], ["receiveTime", "接收时间", (point) => dateLabel(point.current?.receiveTime)]]} rows={points?.items || []} empty={points ? "没有符合筛选条件的点位" : "正在读取点位…"} />
      <Pager page={points} offset={offsets.points} disabled={blocked} onChange={(value) => changeOffset("points", value)} />
    </section>}
    {confirmation && <div className="modal-backdrop"><section className="modal-card" role="dialog" aria-modal="true" aria-labelledby="management-confirm-title"><h2 id="management-confirm-title">{confirmation === "apply" ? "确认应用配置" : confirmation === "rollback" ? "确认回滚配置" : "放弃未保存修改"}</h2><div className="modal-body"><p>{confirmation === "apply" ? `将草稿 ${config.draftRevision} 应用到运行服务。相关通道可能重新启动；服务完成前不会显示为已生效。` : confirmation === "rollback" ? `恢复运行版本 ${config.previousRevision}。等待服务确认恢复结果。` : "重新读取会覆盖工程编辑区、通道定义、点定义、导入、SCL 原件、映射和存储表单的未保存内容；未提交导入任务也将请求取消。"}</p></div><div className="modal-actions"><button className="ghost-button" onClick={() => setConfirmation(null)}>取消</button><button className="primary-button" disabled={blocked} onClick={() => { const action = confirmation; setConfirmation(null); if (action === "reload") { act(reloadDraft); return; } act(async () => { const result = action === "apply" ? await client.apply(config.draftRevision, config.activeRevision) : await client.rollback(config.activeRevision); setPendingOperation(result.operationId); setFeedback("操作已提交，正在等待服务执行结果。"); await refreshRef.current(); }); }}>确认</button></div></section></div>}
  </div>;
}
