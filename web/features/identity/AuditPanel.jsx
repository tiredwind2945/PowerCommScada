import {LogHeader,LogTimeFilters} from './LogTimeFilters.jsx';
import {logTimeFields} from './log-time.mjs';
import {firstLogPage,logPageRequest} from './log-pagination.mjs';
import {LogPagination,LogWorkspace} from './LogWorkspace.jsx';
import {SoeContinuitySummary,soeEventTime,soeValueText} from './SoeContinuitySummary.jsx';
import {auditCategoryNames,auditLevelNames} from './audit-categories.mjs';
import {protocolIncidentQuery} from './protocol-incidents.mjs';
import {ProtocolIncidentSummary} from './ProtocolIncidentSummary.jsx';
import {AuditPerformanceSummary} from './AuditPerformanceSummary.jsx';
import React, {useEffect, useRef, useState} from 'react';
import {SoeTabs} from './SoeTabs.jsx';
import {ManagedSoePanel} from './ManagedSoePanel.jsx';
import {auditContextKeys, auditQuery, auditCsv, defaultAuditFilters, fromUtc, canAction} from './model.mjs';
import {auditActions, auditActionLabel, outcomeNames, permissionLabel} from './labels.mjs';
import {auditDisplayTime, auditReasonLabel, auditModuleLabel, auditOutcome, auditDetailText} from './audit-presentation.mjs';
import {AuditRefresh, EmptyRows, Message} from './components.jsx';
import {createDataClient} from '../data/client.mjs';
import {createLocalForwardClient} from '../project/local-forward-client.mjs';

const objectNames = {human_user: '用户账号', system: '系统主体', role: '角色', binding: '角色范围绑定', project: '工程', session: '登录会话', membership: '工程成员', equipment: '设备', alarm: '告警', publication_task: '发布任务', point: '逻辑点', node: '节点', channel: '通道', audit: '审计'};
const contextNames = {requestId: '请求', sessionId: '会话', sourceId: '来源', reasonCode: '原因码', taskId: '任务', commandId: '命令', configRevision: '配置版本', authzVersion: '授权版本'};
const detailNames = {sourceBootId:'源端启动标识',sourceEventSequence:'源事件序号',protocolEventKind:'协议阶段类型',effectCertainty:'作用确定性',completionEvidence:'完成依据',forwardInstanceId:'Forward实例标识',channelGeneration:'通道代次',sessionEpoch:'会话代次',sampleSequence:'样本序号',sampledSeconds:'源采样秒（UTC）',sampledNanos:'源采样纳秒',protocol:'协议',channelRole:'通道角色',lastErrorCode:'最近错误码（采样）',counterBasis:'计数口径',observationCoverage:'观测覆盖',telemetryCoverage:'统计覆盖',receivedBytes:'接收字节',sentBytes:'发送字节',receivedPoints:'接收点数量',submittedRequests:'提交请求数',completedRequests:'完成请求数',failedRequests:'失败请求数',timedOutRequests:'超时请求数',droppedRequests:'丢弃请求数',cancelledRequests:'取消请求数',reconnectCount:'重连次数',protocolErrorCount:'协议错误数',udpSentDatagrams:'UDP本机发送数',udpRejectedRequests:'UDP本机拒绝数',lostRecords:'未受理记录数',retiredSequence:'原日志序号',retiredPayloadSha256:'原载荷摘要',archiveSha256:'归档摘要',retentionPolicySha256:'保留策略摘要',logCategory:'查询分类',logLevel:'查询等级',windowStartedAt:'窗口开始（UTC）',windowEndedAt:'窗口结束（UTC）',windowDurationMs:'窗口时长（ms）',requestCount:'请求数量',errorCount:'服务错误（5xx）',deniedCount:'认证或授权拒绝数',slowCount:'慢请求数量',suppressedCount:'未逐条留存慢请求',durationCappedCount:'耗时按上限截取数量',excludedCount:'未纳入统计数量',meanDurationMs:'平均耗时（ms）',maxDurationMs:'最长耗时（ms）',p50UpperMs:'P50 桶上界（ms）',p95UpperMs:'P95 桶上界（ms）',p99UpperMs:'P99 桶上界（ms）',httpStatus:'HTTP 状态',shelvingScope: '搁置范围', shelvingReason: '搁置原因', scopeMatchPolicy: '范围匹配策略', previousScopeMatchPolicy: '变更前范围匹配策略', poolId: '任务池', capacity: '容量', inFlight: '正在处理', queueDepth: '队列长度', elapsedMs: '耗时毫秒', requestMethod: '请求方法', requestRoute: '请求入口', rejectionReason: '拒绝原因', auditScope: '日志范围', name: '名称', displayName: '显示名称', currentDisplayName: '变更后显示名称', currentRoleName: '变更后角色名称', taskState: '任务阶段', fromState: '变更前阶段', roleId: '关联角色', targetUserId: '目标账号', changedFields: '变更字段', username: '用户名', enabled: '启用状态', previousEnabled: '变更前启用', previousDisplayName: '变更前显示名称', previousRoleName: '变更前角色名称', previousPermissions: '变更前执行动作', previousDelegablePermissions: '变更前可授予动作', previousScopeType: '变更前范围类型', previousScopeId: '变更前范围标识', previousValidFrom: '变更前生效时间', previousValidUntil: '变更前到期时间', previousRowVersion: '变更前行版本', previousAuthzVersion: '变更前授权版本', passwordChangeRequired: '首次改密', permissions: '执行动作', delegablePermissions: '可授予动作', scopeType: '范围类型', scopeId: '范围标识', validFrom: '生效时间', validUntil: '到期时间', expectedRowVersion: '提交行版本', rowVersion: '保存行版本', state: '状态', trustMode: '登记方式'};
function detailValue(value, key) {
  if (typeof value === 'boolean') return value ? '是' : '否';
  const label=auditDetailText(value,key);if(label!==undefined)return label;
  if (Array.isArray(value) && ['permissions', 'delegablePermissions', 'previousPermissions', 'previousDelegablePermissions'].includes(key)) return value.map(permissionLabel).join('、') || '无';
  return typeof value === 'string' || typeof value === 'number' ? String(value) : JSON.stringify(value);
}
export function AuditPanel(props) {
  const {context,actions}=props;
  if(context.localForward)return <LocalAuditPanel context={context}/>;
  return context.auditOnly&&['auxiliary','central'].includes(context.business)&&canAction(actions,'listAudit')
    ? <ManagedLogs {...props}/> : <ProjectAuditPanel {...props}/>;
}
function ManagedLogs(props) {
  const [tab,setTab]=useState('logs'),[sharedTime,setSharedTime]=useState(null);
  const tabs=<SoeTabs tab={tab} onTab={setTab}/>;
  return tab==='events'
    ? <ManagedSoePanel key={props.context.activeRevisionId} context={props.context} audit={props.client} tabs={tabs} sharedTime={sharedTime} onTime={setSharedTime} onUnauthorized={props.onUnauthorized}/>
    : <ProjectAuditPanel {...props} tabs={tabs} sharedTime={sharedTime} onTime={setSharedTime}/>;
}

function AbnormalLogSwitch({active,busy,onChange}) {
  return <div className="pc-iam-actions pc-log-quick-filter" role="group" aria-label="日志查看模式">
    <button type="button" className={active===false?'pc-iam-primary':undefined} aria-pressed={active===false}
      disabled={busy} onClick={()=>onChange(false)}>全部</button>
    <button type="button" className={active===true?'pc-iam-primary':undefined} aria-pressed={active===true}
      disabled={busy} onClick={()=>onChange(true)}>只看异常</button>
  </div>;
}

function LocalAuditPanel({context}) {
  const [tab,setTab]=useState('logs'),[logs,setLogs]=useState(null),[events,setEvents]=useState(null),[message,setMessage]=useState(''),[busy,setBusy]=useState(false),[health,setHealth]=useState(null),[logNumber,setLogNumber]=useState(1);
  const [abnormal,setAbnormal]=useState(false);
  const client=useRef(null),alive=useRef(true),sequence=useRef(0);if(!client.current)client.current=createLocalForwardClient({csrfToken:context.csrfToken,isCurrent:()=>alive.current});
  useEffect(()=>{alive.current=true;return()=>{alive.current=false;sequence.current++;};},[]);
  async function load(paging=firstLogPage, tail=false){if(busy||!context.visible)return;const n=++sequence.current;setBusy(true);setMessage('');try{
    const cursor=paging.cursor;
    let result;
    if(tab==='logs')result=await client.current.diagnostics();
    else {
      const status=await client.current.status(),buffer=status.buffers;
      if(alive.current&&n===sequence.current)setHealth({diagnostics:status.soeContinuity,buffers:buffer,runtimeDetail:status.detail});
      if(!buffer?.soeEpoch||!/^[1-9][0-9]*$/.test(buffer.soeFirst||''))throw Error('事件历史暂不可用。');
      const epoch=cursor?.epoch||buffer.soeEpoch, after=cursor?.after??String(BigInt(buffer.soeFirst)-1n);
      const page=await client.current.events(epoch,after);
      if(page.streamEpoch!==epoch||!/^(0|[1-9][0-9]*)$/.test(page.resumeAfter||'')||BigInt(page.resumeAfter)<BigInt(after))
        throw Error('事件游标无法核验，未前进。');
      if(page.droppedEvents!==buffer.soeDropped){
        const latest=await client.current.status();
        if(alive.current&&n===sequence.current)setHealth({diagnostics:latest.soeContinuity,buffers:latest.buffers,runtimeDetail:latest.detail});
      }
      if(tail&&!page.points.length){if(alive.current&&n===sequence.current)setMessage('暂无后续事件。');return;}
      result={...page,paging};
    }
    if(alive.current&&n===sequence.current){if(tab==='logs'){setLogs(result);setLogNumber(1);}else setEvents(result);}
  }catch(error){if(alive.current&&n===sequence.current){
    setMessage(error.message||'读取失败。');
    if(tab==='events'){
      setEvents(null);setHealth(null);
      if(['RESYNC_REQUIRED','SOE_STORAGE_UNAVAILABLE'].includes(error.code)){
        try{
          const updated=await client.current.status();
          if(alive.current&&n===sequence.current)setHealth({diagnostics:updated.soeContinuity,buffers:updated.buffers,runtimeDetail:updated.detail});
        }catch(refreshError){if(refreshError.status===401&&alive.current&&n===sequence.current)context.onSessionExpired?.();}
      }
    }
    if(error.status===401)context.onSessionExpired?.();
  }}finally{if(alive.current&&n===sequence.current)setBusy(false);}}
  useEffect(()=>{if(context.visible)void load();else {sequence.current++;setBusy(false);setLogs(null);setEvents(null);setHealth(null);}},[context.visible,tab]);
  const toolbar=<LogHeader tabs={<SoeTabs tab={tab} onTab={setTab} busy={busy}/>} busy={busy} onRefresh={()=>void load()}/>;
  const logEntries=(logs?.entries||[]).filter(entry=>!abnormal||['warning','warn','error','critical','fatal'].includes(entry.level));
  const records=tab==='logs'?logEntries.slice((logNumber-1)*50,logNumber*50).map((entry,index)=>({
    id:`log:${entry.time}:${index}`,time:auditDisplayTime(entry.time,'+08:00'),levelCode:entry.level,level:auditLevelNames[entry.level]||entry.level,source:entry.category||'—',content:entry.message,
    details:<dl><dt>记录时间</dt><dd>{entry.time}</dd><dt>来源</dt><dd>{entry.category||'—'}</dd></dl>,
  })):(events?.points||[]).map((entry,index)=>{
    const event=entry.current||{}, reported=soeEventTime(event.sourceTime), received=soeEventTime(event.receivedTime);
    return {id:`event:${entry.sequence}:${index}`,time:received,level:null,source:event.channelName||'本机事件历史',
      content:soeValueText(event.value),
      details:<dl><dt>本机接收时间</dt><dd>{received||'—'}</dd><dt>设备时标</dt><dd>{reported||'—'}</dd>
        <dt>事件序号</dt><dd>{entry.sequence}</dd><dt>原始数据</dt><dd><details><summary>展开</summary><pre>{JSON.stringify(entry,null,2)}</pre></details></dd></dl>};
  });
  const notice=tab==='logs'? `仅显示本次进程运行期间的有界内存日志，重启后清空。${logs?` 已丢弃 ${logs.dropped} 条。`:''}`
    : undefined;
  const eventNext=events&&{epoch:events.streamEpoch,after:events.resumeAfter};
  function changeEventPage(number, tail=false) {
    const step=logPageRequest(events?.paging,number,events&&(events.hasMore||tail)?eventNext:null);
    if(step)void load(step,tail);
  }
  const pagination=tab==='events'
    ? events&&(records.length>0||events.hasMore||events.paging.number>1)&&<LogPagination cursorOnly label="事件分页" number={events?.paging.number||1}
      count={records.length} busy={busy} hasNext={!!events?.hasMore} onPage={changeEventPage}/>
    : logs&&<LogPagination label="运行日志分页" known number={logNumber} count={logEntries.length} busy={busy}
      onPage={number=>setLogNumber(number==='last'?Math.max(1,Math.ceil(logEntries.length/50)):number)}/>;
  const footer=tab==='events'&&(events||health?.buffers?.soeEpoch)?<div className="pc-iam-actions">
    {events&&!events.hasMore&&<button type="button" disabled={busy} onClick={()=>changeEventPage(events.paging.number+1,true)}>读取后续事件</button>}
    <button type="button" disabled={busy} onClick={()=>void load()}>从保留起点读取</button>
  </div>:null;
  const summary=tab==='events'&&health&&<SoeContinuitySummary {...health}/>;
  return <LogWorkspace toolbar={toolbar} filters={tab==='logs'&&<AbnormalLogSwitch active={abnormal} busy={busy}
    onChange={value=>{setAbnormal(value);setLogNumber(1);}}/>} notice={notice}
    message={message||(!busy&&tab==='logs'&&logs&&abnormal&&!logEntries.length?'当前范围没有异常日志。':'')} error beforeTable={summary} records={records} busy={busy}
    eventView={tab==='events'?'local':undefined} emptyText={events?'暂无事件记录。':'还没有读到事件，可以刷新再试。'}
    loaded={tab==='logs'?!!logs:!!events} pagination={pagination} footer={footer}/>;
}

function ProjectAuditPanel({context, client, actions, onActions, onUnauthorized, initialQuery, onRelated, nameOf, onRefresh, tabs, sharedTime, onTime}) {
  const [time,setTime]=useState(()=>sharedTime||(initialQuery?{preset:'custom',from:initialQuery.from||'',until:initialQuery.until||''}:{preset:'24'}));
  const [filters, setFilters] = useState(() => ({...defaultAuditFilters(), auditScope: canAction(actions, 'listAudit') ? 'project' : 'instance',
    ...initialQuery, ...(tabs?logTimeFields(time):{}), offset: '+08:00'}));
  const [archived,setArchived]=useState(null),[channelNames,setChannelNames]=useState(null);
  const {visible,projectId,activeRevisionId}=context;
  useEffect(()=>{
    if(!visible||!tabs||!projectId||!activeRevisionId)return;
    const c=new AbortController();
    createDataClient({projectId,purpose:'history'}).channels({projectId,expectedActiveRevisionId:activeRevisionId,limit:100},c.signal)
      .then(body=>{if(!c.signal.aborted)setChannelNames({projectId,revision:body.activeRevisionId,items:body.channels});},()=>{});
    return ()=>c.abort();
  },[visible,!!tabs,projectId,activeRevisionId]);
  const [page, setPage] = useState(null), [applied, setApplied] = useState(null), [busy, setBusy] = useState(false), [message, setMessage] = useState(''), [error, setError] = useState(false);
  const canRead = canAction(actions, filters.auditScope === 'instance' ? 'listInstanceAudit' : 'listAudit');
  const canExport = canAction(actions, filters.auditScope === 'instance' ? 'exportInstanceAudit' : 'exportAudit');
  const controller = useRef(null), serial = useRef(0), appliedTime=useRef(time), callbacks = useRef({onActions, onUnauthorized}); callbacks.current = {onActions, onUnauthorized};
  useEffect(() => () => {serial.current++; controller.current?.abort();}, []);
  useEffect(() => {serial.current++;controller.current?.abort();setBusy(false);setPage(null);setApplied(null);setArchived(null);if(context.visible&&canRead)void load(false,undefined,true);}, [context.visible, client, canRead, filters.auditScope]);
  function begin() {setArchived(null);controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setError(false); return ++serial.current;}
  function failure(value) {setPage(null); setApplied(null); setError(true); setMessage(value.message || '审计读取失败。'); if ([401, 403].includes(value.status)) callbacks.current.onUnauthorized?.(value);}
  async function load(step, override, reset = false, markTime = null) {
    if (busy && !reset || !canRead || step?.number>20) return;
    let query;
    try {query = override || (step ? applied : auditQuery(filters));} catch (value) {setError(true); setMessage(value.message); return;}
    const n = begin(), previous = page;
    if (!step) setPage(null);
    setMessage('正在查询持久审计…');
    try {
      const body = await client.list('audit', {...query, order:'desc',
        ...(step?{after:step.cursor||'',throughAuditId:previous.throughAuditId}:{})}, controller.current.signal);
      if (n !== serial.current) return;
      if(step&&body.throughAuditId!==previous.throughAuditId)throw new Error('日志查询范围已变化，请重新查询。');
      if(!step&&tabs)appliedTime.current=markTime||(!override?time:null);
      setPage({...body,paging:step||firstLogPage}); setApplied(query); callbacks.current.onActions?.(body.availableActions);
      setMessage(body.audit.length ? '' : query.level==='abnormal'?'当前范围没有异常日志。':'当前条件下没有匹配的运行日志。');
    } catch (value) {if (n === serial.current) failure(value);}
    finally {if (n === serial.current) setBusy(false);}
  }
  async function readOriginal(row){
    if(busy||!canRead||!page?.auditArchiveReadEnabled)return;
    const n=begin();setMessage('正在核验归档原文…');
    try{const body=await client.archivedAudit(row,applied?.auditScope||'project',controller.current.signal);
      if(n!==serial.current)return;setArchived(body);setMessage('');
    }catch(value){if(n===serial.current){setArchived(null);setError(true);setMessage(value.message||'归档原文读取失败。');if([401,403].includes(value.status))callbacks.current.onUnauthorized?.(value);}}
    finally{if(n===serial.current)setBusy(false);}
  }
  async function exportRows() {
    if (busy || !page || !applied || !canExport) return;
    const n = begin(); setMessage('正在逐页核验导出权限…');
    try {
      const rows = [], seen = new Set(); let after = '', next = '';
      for (let count = 0; count < 20; count++) {
        const body = await client.list('audit', {...applied, order: 'desc', export: 'true', after, throughAuditId: page.throughAuditId}, controller.current.signal);
        if (n !== serial.current) return;
        for (const row of body.audit) {if (seen.has(row.auditId)) throw new Error('导出分页重复，请重新查询。'); seen.add(row.auditId); rows.push(row);}
        callbacks.current.onActions?.(body.availableActions); next = body.nextAfter; if (!next) break; after = next;
      }
      const url = URL.createObjectURL(new Blob([auditCsv(rows)], {type: 'text/csv;charset=utf-8'})), link = document.createElement('a');
      link.href = url; link.download = `audit-${context.projectId}-${new Date().toISOString().slice(0, 10)}.csv`; document.body.append(link); link.click(); link.remove(); setTimeout(() => URL.revokeObjectURL(url), 1000);
      setMessage(`已导出 ${rows.length} 条。${next ? '达到 1000 条上限，尚有记录未导出，请缩小范围继续。' : '当前范围已读完。'}`);
    } catch (value) {if (n === serial.current) failure(value);}
    finally {if (n === serial.current) setBusy(false);}
  }
  const field = (key, label, max = 128) => <label key={key}><span>{label}</span><input value={filters[key] || ''} maxLength={max} placeholder="全部" disabled={busy} onChange={event => setFilters(old => ({...old, [key]: event.target.value}))}/></label>;
  const range = applied?.fromUtc && applied?.untilUtc ? `${auditDisplayTime(applied.fromUtc, filters.offset)} 至 ${auditDisplayTime(applied.untilUtc, filters.offset)}（不含）` : applied?.fromUtc ? `自 ${auditDisplayTime(applied.fromUtc, filters.offset)} 起` : applied?.untilUtc ? `截至 ${auditDisplayTime(applied.untilUtc, filters.offset)}（不含）` : '不限时间';
  const compact = ['forward', 'auxiliary', 'central'].includes(context.business);
  const records = (page?.audit || []).map(row => {
    const action = auditActionLabel(row.action);
    const module = auditModuleLabel(row.moduleId);
    const categories = (row.categories || []).map(key => auditCategoryNames[key]).filter(Boolean).join(' / ');
    const actorName = row.actorId === 'anonymous' ? '未认证请求'
      : ['scada-runtime', 'forward-runtime'].includes(row.actorId) ? '系统服务'
        : nameOf?.('users', row.actorId) || (row.actorId ? '已登记主体' : '未认证主体');
    const subjectList = {human_user: 'users', system: 'systems', role: 'roles'}[row.subjectType];
    const trustedChannel=channelNames?.projectId===row.projectId&&channelNames.revision===row.context?.configRevision
      && row.subjectType==='channel' && row.details?.nodeId
      && channelNames.items.find(channel=>channel.nodeId===row.details.nodeId&&channel.channelId===row.subjectId&&!channel.archived);
    const subjectName = (subjectList && nameOf?.(subjectList, row.subjectId)) || (row.subjectId &&
      (row.subjectType==='channel' ? trustedChannel?.name||`通道 ${row.subjectId}`
        : row.subjectType==='node' ? `采集节点 ${row.subjectId}` : ''));
    const subjectType = row.moduleId === 'performance' ? 'HTTP 服务' : objectNames[row.subjectType] || row.subjectType || '—';
    const related = onRelated && subjectList && <button type="button" onClick={() => onRelated(row.subjectType, row.subjectId)}>核对当前对象</button>;
    const outcome = auditOutcome(row);
    const reasonCode = row.context?.reasonCode;
    const reason = reasonCode && reasonCode !== 'none' && auditReasonLabel(reasonCode);
    const additionalReason = reason && reason !== outcome.label ? reason : '';
    const result = <span className="pc-audit-outcome" data-outcome={outcome.tone}>{outcome.label}</span>;
    const incident = protocolIncidentQuery(row, applied?.auditScope);
    const canReadOriginal = row.action === 'audit.retention.record' && row.moduleId === 'audit.retention' && canRead && page.auditArchiveReadEnabled === true;
    const technicalFields = Object.entries(row.details || {}).filter(([key]) => Object.hasOwn(detailNames, key));
    const contextFields = auditContextKeys.filter(key => row.context?.[key]);
    const details = <>
      {compact && <dl className="pc-log-detail-meta">
        <div><dt>来源模块</dt><dd>{module}</dd></div>
        {categories && <div><dt>分类</dt><dd>{categories}</dd></div>}
        <div><dt>操作人</dt><dd>{actorName}{row.actorId && <small>{row.actorId}</small>}</dd></div>
        <div><dt>对象</dt><dd>{subjectType}{subjectName && <small>{subjectName}</small>}{related}</dd></div>
        {additionalReason && <div><dt>原因</dt><dd>{additionalReason}</dd></div>}
      </dl>}
      {(incident || canReadOriginal) && <div className="pc-log-detail-actions">
        {incident && <button type="button" disabled={busy} onClick={() => {
          setTime({preset:'all'});
          setFilters({...defaultAuditFilters(), from: '', until: '', offset: filters.offset, ...incident});
          void load(false, incident);
        }}>查看同次运行关联</button>}
        {canReadOriginal && <button type="button" disabled={busy} onClick={() => void readOriginal(row)}>查看归档原文</button>}
      </div>}
      {archived?.receiptAuditId === row.auditId && <section aria-label="归档原文">
        <p>原记录 · {auditDisplayTime(archived.original.event.occurredAt, filters.offset)} · {auditActionLabel(archived.original.event.action)} · {outcomeNames[archived.original.event.outcome] || archived.original.event.outcome}</p>
        <p>操作人 {archived.original.event.actorId} · 对象 {archived.original.event.subjectId}</p>
        <details><summary>原始详情与核验依据</summary>
          <p>原序号 {archived.original.sequence} · 稳定标识 {archived.original.event.stableId}</p>
          <p>SHA-256 {archived.original.payloadSha256}</p>
          <p>归档清单摘要 {archived.archiveSetSha256}</p>
          <p>来源摘要 {archived.archiveSha256s.join('、')}</p>
          <pre>{JSON.stringify(archived.original.event, null, 2)}</pre>
        </details>
      </section>}
      {(technicalFields.length > 0 || contextFields.length > 0) && <dl>
        {technicalFields.map(([key, value]) => <div key={key}><dt>{detailNames[key]}</dt><dd>{detailValue(value, key)}</dd></div>)}
        {contextFields.map(key => <div key={key}><dt>{contextNames[key]}</dt><dd>{row.context[key]}
          {['requestId', 'taskId', 'commandId', 'reasonCode'].includes(key) && <button type="button" disabled={busy} onClick={() => {
            const value = {...filters, [key]: row.context[key]};
            setFilters(value);
            void load(false, auditQuery(value));
          }}>查找关联记录</button>}
        </dd></div>)}
      </dl>}
      <details><summary>审计标识、载荷摘要与原始详情</summary>
        <p>动作 {row.action} · 模块 {row.moduleId || '—'} · 结果 {row.outcome}</p>
        <p>序号 {row.auditId} · 稳定标识 {row.stableId || '旧记录未提供'}</p>
        <p>对象 {row.subjectId || '—'} · {row.projectId ? `工程 ID ${row.projectId}` : '实例范围'}</p>
        <p>SHA-256 {row.payloadSha256 || '旧记录无摘要，未验证'}。载荷摘要用于记录核对，不证明防止数据库管理员篡改。</p>
        <pre>{JSON.stringify(row.details, null, 2)}</pre>
      </details>
    </>;
    const levelCode=row.action==='forward.connection.observed'&&row.details?.phase==='disconnected'&&row.level==='info'?'warning':row.level;
    const common = {id: row.auditId, time: auditDisplayTime(row.occurredAt, filters.offset), level: auditLevelNames[levelCode] || levelCode};
    const connectionState=['network.channel.observed','network.channel.problem'].includes(row.action)
      && auditDetailText(row.details?.toState,'toState');
    if (compact) return {...common, levelCode, source: action, details, content: <div className="pc-log-summary">
      {result}{subjectName && <span>{subjectName}</span>}
      {connectionState && !outcome.label.startsWith(connectionState) && <span>{connectionState}（采样）</span>}
    </div>};
    return {
      ...common,
      actor: <>{actorName}<details><summary>操作人标识</summary>{row.actorId || '—'}</details></>,
      action: <>{action}<small>{module}</small><small>{categories}{row.level && ` · ${auditLevelNames[row.level]}`}</small></>,
      subject: <>{subjectType}{row.moduleId !== 'performance' && <small>{subjectName || '对象名称未记录'}</small>}{related}</>,
      outcome: <>{result}{additionalReason && <small>{additionalReason}</small>}</>,
      details: <details><summary>查看详情</summary>{details}</details>,
    };
  });

  function applyTimeRange(hours) {
    const now = Date.now();
    const value = {...filters,
      from: hours ? fromUtc(new Date(now - hours * 3600000).toISOString(), filters.offset) : '',
      until: hours ? fromUtc(new Date(now).toISOString(), filters.offset) : ''};
    setFilters(value);
    try {void load(false, auditQuery(value));}
    catch (err) {setError(true); setMessage(err.message);}
  }

  function applySharedTime(next,base=filters,sync=true) {
    const value={...base,...logTimeFields(next)};
    try {
      const query=auditQuery(value);setTime(next);setFilters(value);if(sync)onTime?.(next);
      void load(false,query,false,next);
    } catch(err) {setError(true);setMessage(err.message);}
  }
  function draftTime(key,value) {
    setTime(current=>({preset:'custom',...(current.preset==='custom'?current:logTimeFields(current)),...(key?{[key]:value}:{})}));
  }
  function refreshList() {
    if(!applied){void load();return;}
    const last=appliedTime.current;
    if(last&&last.preset!=='custom'&&last.preset!=='all'){
      const fields=logTimeFields(last), bounds=auditQuery({...fields,offset:'+08:00'});
      const query={...applied,fromUtc:bounds.fromUtc,untilUtc:bounds.untilUtc};
      void load(false,query,false,last);
    } else void load(false,applied,false,last);
  }
  const toolbar = <form className="pc-iam-audit-filter" aria-label="日志筛选" onSubmit={event => {
    event.preventDefault();if(tabs)applySharedTime(time);else void load();
  }}>
    {tabs&&<AbnormalLogSwitch active={filters.level==='abnormal'?true:filters.level?null:false} busy={busy||!canRead} onChange={value=>{
      applySharedTime(time,{...filters,level:value?'abnormal':''},false);
    }}/>}
    <div className="pc-audit-criteria" role="group" aria-label="日志条件">
      {canAction(actions, 'listInstanceAudit') && <label>
        <span>日志范围</span>
        <select value={filters.auditScope} disabled={busy} onChange={event => {
          setPage(null);
          setApplied(null);
          setFilters(old => ({...old, auditScope: event.target.value}));
        }}>
          {canAction(actions, 'listAudit') && <option value="project">业务操作</option>}
          <option value="instance">系统与安全</option>
        </select>
      </label>}
      {[['category', '分类', auditCategoryNames], ['level', '等级', auditLevelNames], ['action', '动作', auditActions], ['outcome', '结果', outcomeNames]].map(([key, label, names]) => <label key={key}>
        <span>{label}</span>
        <select aria-label={key === 'category' || key === 'level' ? `日志${label}` : undefined} value={filters[key] || ''} disabled={busy}
          onChange={event => setFilters(old => ({...old, [key]: event.target.value}))}>
          <option value="">全部{label}</option>
          {key==='level'&&filters.level==='abnormal'&&<option value="abnormal">异常（快捷筛选）</option>}
          {key === 'action' && filters.action && !Object.hasOwn(names, filters.action) && <option value={filters.action}>{filters.action}</option>}
          {Object.entries(names).map(([value, name]) => <option key={value} value={value}>{name}</option>)}
        </select>
      </label>)}
    </div>
    {tabs?<LogTimeFilters value={time} busy={busy||!canRead} onPreset={preset=>applySharedTime({preset})}
      onDraft={draftTime} onClear={()=>applySharedTime({preset:'all'},{...defaultAuditFilters(),auditScope:filters.auditScope})}
      actions={<button className="pc-iam-primary" type="submit" disabled={busy||!canRead}>查询</button>}/>
    :<div className="pc-audit-query">
      <div className="pc-audit-dates" role="group" aria-label="查询时间">
        {[['from', '开始时间'], ['until', '结束时间（不含）']].map(([key, label]) => <label key={key}>
          <span>{label}</span>
          <input type="datetime-local" step="1" value={filters[key]} disabled={busy}
            onChange={event => setFilters(old => ({...old, [key]: event.target.value}))}/>
        </label>)}
      </div>
      <div className="pc-iam-actions" role="group" aria-label="快捷时间">
        {[1, 24].map(hours => <button key={hours} type="button" disabled={busy} onClick={() => applyTimeRange(hours)}>近 {hours} 小时</button>)}
        <button type="button" disabled={busy} onClick={() => applyTimeRange(0)}>不限时间</button>
      </div>
      <button className="pc-iam-primary" type="submit" disabled={busy}>查询</button>
    </div>}
    <details className="pc-iam-filter-advanced">
      <summary>更多筛选</summary>
      <div className="pc-iam-fields">
        {field('action', '动作代码')}{field('actorId', '操作人标识', 64)}{field('subjectId', '直接对象标识', 64)}
        {field('relatedUserId', '关联账号标识', 64)}{field('moduleId', '业务模块', 64)}{field('requestId', '请求 ID')}
        {field('taskId', '任务 ID')}{field('commandId', '命令 ID')}{field('reasonCode', '原因码')}
        {field('sourceId', '运行关联标识')}{field('configRevision', '配置版本', 64)}
      </div>
    </details>
  </form>;
  const beforeTable=<>
    {applied?.relatedUserId && <p className="pc-iam-note">关联账号 {nameOf?.('users', applied.relatedUserId) || applied.relatedUserId}：包括其作为操作人、直接用户对象或持久详情中主体 / 目标的记录。不会按当前角色绑定反推历史影响。</p>}
    {(page || canExport || (!tabs&&onRefresh)) && <div className="pc-audit-results-toolbar">
      {page && <p className="pc-iam-muted">{range} · 最新记录在前 · {filters.offset === 'Z' ? 'UTC' : '北京时间'}</p>}
      {(canExport || (!tabs&&onRefresh)) && <div className="pc-iam-actions" role="group" aria-label="日志结果操作">
        {canExport && <button type="button" disabled={busy || !page || !applied} onClick={() => void exportRows()}>导出 CSV</button>}
        {!tabs&&onRefresh && <AuditRefresh disabled={busy} onRefresh={onRefresh}/>}
      </div>}
    </div>}
    {page && applied?.category==='performance' && <AuditPerformanceSummary rows={page.audit} offset={filters.offset}/>}
    {page&&applied?.moduleId==='integration.forward.protocol'&&applied.sourceId&&<ProtocolIncidentSummary rows={page.audit} sourceId={applied.sourceId} hasMore={!!page.nextAfter} offset={filters.offset}/>}
    </>;
  const paging=page?.paging;
  const pagination=<LogPagination label="运行日志分页" number={paging?.number||1} count={page?.audit.length||0}
    hasNext={!!page?.nextAfter&&(paging?.number||1)<20} busy={busy||!page} onPage={number=>{
      const step=logPageRequest(paging,number,page?.nextAfter);if(step)void load(step);
    }}/>;
  const footer=page?.nextAfter&&paging?.number>=20&&<Message>已达到本次查询 1000 条范围，请缩小筛选条件。</Message>;
  if (compact) return <LogWorkspace toolbar={tabs?<LogHeader tabs={tabs} busy={busy||!canRead} onRefresh={refreshList}/>:null} filters={toolbar} message={message} error={error} beforeTable={beforeTable}
    busy={busy} loaded={!!page} pagination={pagination} footer={footer}
    records={records}/>;
  return <section className="pc-iam-audit-panel pc-module-page" aria-label="审计查询"><header className="pc-module-header"><h2>日志与事件</h2>{toolbar}</header><div className="pc-module-body pc-module-body--inset">{message&&<Message error={error}>{message}</Message>}{beforeTable}<div className="pc-iam-table-wrap"><table><caption className="pc-iam-sr-only">持久审计记录</caption><thead><tr>{[filters.offset === 'Z' ? '时间（UTC）' : '时间（北京）', '操作人', '动作 / 模块', '对象', '执行结果 / 事件', '详情'].map(name => <th key={name} scope="col">{name}</th>)}</tr></thead><tbody>{records.map(record=><tr key={record.id}>{['time','actor','action','subject','outcome','details'].map(key=><td key={key}>{record[key]}</td>)}</tr>)}{!page?.audit.length && <EmptyRows columns={6} busy={busy} loaded={!!page}/>}</tbody></table></div>{pagination}{footer}</div></section>;
}
