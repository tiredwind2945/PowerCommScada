import React, {useEffect, useRef, useState} from 'react';
import {auditContextKeys, auditQuery, auditCsv, defaultAuditFilters, fromUtc, toUtc, canAction} from './model.mjs';
import {auditActions, auditActionLabel, outcomeNames, permissionLabel} from './labels.mjs';
import {EmptyRows, Message, utcTime} from './components.jsx';

const objectNames = {human_user: '用户账号', system: '系统主体', role: '角色', binding: '角色范围绑定', project: '工程', session: '登录会话', membership: '工程成员', equipment: '设备', alarm: '告警', publication_task: '发布任务', point: '逻辑点', node: '节点', channel: '通道', audit: '审计'};
const contextNames = {requestId: '请求', sessionId: '会话', sourceId: '来源', reasonCode: '原因码', taskId: '任务', commandId: '命令', configRevision: '配置版本', authzVersion: '授权版本'};
const detailNames = {name: '名称', displayName: '显示名称', currentDisplayName: '变更后显示名称', currentRoleName: '变更后角色名称', taskState: '任务阶段', fromState: '变更前阶段', roleId: '关联角色', targetUserId: '目标账号', changedFields: '变更字段', username: '用户名', enabled: '启用状态', previousEnabled: '变更前启用', previousDisplayName: '变更前显示名称', previousRoleName: '变更前角色名称', previousPermissions: '变更前执行动作', previousDelegablePermissions: '变更前可授予动作', previousScopeType: '变更前范围类型', previousScopeId: '变更前范围标识', previousValidFrom: '变更前生效时间', previousValidUntil: '变更前到期时间', previousRowVersion: '变更前行版本', previousAuthzVersion: '变更前授权版本', passwordChangeRequired: '首次改密', permissions: '执行动作', delegablePermissions: '可授予动作', scopeType: '范围类型', scopeId: '范围标识', validFrom: '生效时间', validUntil: '到期时间', expectedRowVersion: '提交行版本', rowVersion: '保存行版本', state: '状态', trustMode: '登记方式'};
function detailValue(value, key) {
  if (typeof value === 'boolean') return value ? '是' : '否';
  if (Array.isArray(value) && ['permissions', 'delegablePermissions', 'previousPermissions', 'previousDelegablePermissions'].includes(key)) return value.map(permissionLabel).join('、') || '无';
  return typeof value === 'string' || typeof value === 'number' ? String(value) : JSON.stringify(value);
}
export function AuditPanel({context, client, actions, onActions, onUnauthorized, initialQuery, onRelated, nameOf}) {
  const [filters, setFilters] = useState(() => ({...defaultAuditFilters(), ...initialQuery}));
  const [page, setPage] = useState(null), [applied, setApplied] = useState(null), [busy, setBusy] = useState(false), [message, setMessage] = useState(''), [error, setError] = useState(false);
  const controller = useRef(null), serial = useRef(0), callbacks = useRef({onActions, onUnauthorized}); callbacks.current = {onActions, onUnauthorized};
  useEffect(() => () => {serial.current++; controller.current?.abort();}, []);
  useEffect(() => {if (context.visible && canAction(actions, 'listAudit')) void load(false); else {serial.current++; controller.current?.abort(); setBusy(false); setPage(null);}}, [context.visible, client]);
  function begin() {controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setError(false); return ++serial.current;}
  function failure(value) {setPage(null); setApplied(null); setError(true); setMessage(value.message || '审计读取失败。'); if ([401, 403].includes(value.status)) callbacks.current.onUnauthorized?.(value);}
  async function load(append = false, override) {
    if (busy || !canAction(actions, 'listAudit')) return;
    let query;
    try {query = override || (append ? applied : auditQuery(filters));} catch (value) {setError(true); setMessage(value.message); return;}
    const n = begin(), previous = page;
    if (!append) setPage(null);
    setMessage('正在查询持久审计…');
    try {
      const body = await client.list('audit', {...query, ...(append ? {after: previous.nextAfter, throughAuditId: previous.throughAuditId} : {})}, controller.current.signal);
      if (n !== serial.current) return;
      const seen = new Set(append ? previous.audit.map(row => row.auditId) : []);
      if (body.audit.some(row => seen.has(row.auditId))) throw new Error('审计分页重复，请重新查询。');
      setPage({...body, audit: append ? [...previous.audit, ...body.audit] : body.audit}); setApplied(query); callbacks.current.onActions?.(body.availableActions);
      setMessage(body.audit.length ? '查询高水位已固定，翻页不会纳入查询期间新增记录。' : '当前条件下没有匹配的持久审计记录。');
    } catch (value) {if (n === serial.current) failure(value);}
    finally {if (n === serial.current) setBusy(false);}
  }
  async function exportRows() {
    if (busy || !page || !applied || !canAction(actions, 'exportAudit')) return;
    const n = begin(); setMessage('正在逐页核验导出权限…');
    try {
      const rows = [], seen = new Set(); let after = '', next = '';
      for (let count = 0; count < 20; count++) {
        const body = await client.list('audit', {...applied, export: 'true', after, throughAuditId: page.throughAuditId}, controller.current.signal);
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
  const range = applied?.fromUtc && applied?.untilUtc ? `${utcTime(applied.fromUtc)} 至 ${utcTime(applied.untilUtc)}（不含）` : applied?.fromUtc ? `自 ${utcTime(applied.fromUtc)} 起` : applied?.untilUtc ? `截至 ${utcTime(applied.untilUtc)}（不含）` : '全部留存';
  return <section className="pc-iam-audit-panel" aria-label="审计查询"><Message error={error}>{message || '按时间与关联上下文核对审计。'}</Message><p className="pc-iam-muted">筛选时间按所选时区转换；记录时间与查询范围均以 UTC 显示。</p><form className="pc-iam-filter" onSubmit={event => {event.preventDefault(); void load();}}><label><span>筛选时间时区</span><select value={filters.offset} disabled={busy} onChange={event => {const offset = event.target.value; setFilters(old => ({...old, offset, from: fromUtc(toUtc(old.from, old.offset), offset), until: fromUtc(toUtc(old.until, old.offset), offset)}));}}><option value="+08:00">中国标准时间 UTC+08:00</option><option value="Z">协调世界时 UTC</option></select></label>{[['from', '开始时间（含，可留空）'], ['until', '结束时间（不含，可留空）']].map(([key, label]) => <label key={key}><span>{label}</span><input type="datetime-local" step="1" value={filters[key]} disabled={busy} onChange={event => setFilters(old => ({...old, [key]: event.target.value}))}/></label>)}<label><span>动作</span><input value={filters.action} list="pc-iam-audit-actions" maxLength="128" disabled={busy} placeholder="全部" onChange={event => setFilters(old => ({...old, action: event.target.value}))}/><datalist id="pc-iam-audit-actions">{Object.entries(auditActions).map(([key, name]) => <option key={key} value={key}>{name}</option>)}</datalist></label><label><span>结果</span><select value={filters.outcome} disabled={busy} onChange={event => setFilters(old => ({...old, outcome: event.target.value}))}><option value="">全部结果</option>{Object.entries(outcomeNames).map(([key, name]) => <option value={key} key={key}>{name}</option>)}</select></label><details className="pc-iam-filter-advanced"><summary>操作人、对象与请求上下文筛选</summary><div className="pc-iam-fields">{field('actorId', '操作人标识', 64)}{field('subjectId', '直接对象标识', 64)}{field('relatedUserId', '关联账号标识', 64)}{field('moduleId', '业务模块', 64)}{field('requestId', '请求 ID')}{field('taskId', '任务 ID')}{field('commandId', '命令 ID')}{field('reasonCode', '原因码')}</div></details><div className="pc-iam-actions"><button className="pc-iam-primary" type="submit" disabled={busy}>查询审计</button><button type="button" disabled={busy} onClick={() => {const value = {...filters, from: '', until: ''}; try {setFilters(value); void load(false, auditQuery(value));} catch (err) {setError(true); setMessage(err.message);}}}>全部留存</button>{canAction(actions, 'exportAudit') && <button type="button" disabled={busy || !page || !applied} onClick={() => void exportRows()}>导出 CSV（最多 1000 条）</button>}</div></form>
    {applied?.relatedUserId && <p className="pc-iam-note">关联账号 {nameOf?.('users', applied.relatedUserId) || applied.relatedUserId}：包括其作为操作人、直接用户对象或持久详情中主体 / 目标的记录。不会按当前角色绑定反推历史影响。</p>}
    {page && <p className="pc-iam-muted">已读取 {page.audit.length} 条{page.nextAfter ? '，尚有下一页' : ''} · {range} · 查询截至审计序号 {page.throughAuditId}</p>}
    <div className="pc-iam-table-wrap"><table><caption className="pc-iam-sr-only">持久审计记录</caption><thead><tr>{['UTC 时间', '操作人', '动作 / 模块', '对象', '结果 / 原因', '变更与关联'].map(name => <th key={name} scope="col">{name}</th>)}</tr></thead><tbody>{page?.audit.map(row => <tr key={row.auditId}><td>{utcTime(row.occurredAt)}</td><td>{nameOf?.('users', row.actorId) || (row.actorId ? '已登记主体' : '未认证主体')}<details><summary>操作人标识</summary>{row.actorId || '—'}</details></td><td>{auditActionLabel(row.action)}<small>{row.moduleId || '模块未记录'}</small></td><td>{objectNames[row.subjectType] || row.subjectType || '—'}<small>{nameOf?.({human_user: 'users', system: 'systems', role: 'roles'}[row.subjectType], row.subjectId) || '对象名称未记录'}</small>{onRelated && ['human_user', 'role', 'system'].includes(row.subjectType) && <button type="button" onClick={() => onRelated(row.subjectType, row.subjectId)}>核对当前对象</button>}</td><td>{outcomeNames[row.outcome] || row.outcome}<small>{row.context?.reasonCode || '—'}</small></td><td><details><summary>变更摘要与关联上下文</summary><dl>{Object.entries(row.details).filter(([key]) => Object.hasOwn(detailNames, key)).map(([key, value]) => <div key={key}><dt>{detailNames[key]}</dt><dd>{detailValue(value, key)}</dd></div>)}{auditContextKeys.filter(key => row.context?.[key]).map(key => <div key={key}><dt>{contextNames[key]}</dt><dd>{row.context[key]}{['requestId', 'taskId', 'commandId', 'reasonCode'].includes(key) && <button type="button" disabled={busy} onClick={() => {const value = {...filters, [key]: row.context[key]}; setFilters(value); void load(false, auditQuery(value));}}>查找关联记录</button>}</dd></div>)}</dl><details><summary>审计标识、载荷摘要与原始详情</summary><p>序号 {row.auditId} · 稳定标识 {row.stableId || '旧记录未提供'}</p><p>对象 {row.subjectId || '—'} · 工程 {row.projectId || '公共认证记录'}</p><p>SHA-256 {row.payloadSha256 || '旧记录无摘要，未验证'}。载荷摘要用于记录核对，不证明防止数据库管理员篡改。</p><pre>{JSON.stringify(row.details, null, 2)}</pre></details></details></td></tr>)}{!page?.audit.length && <EmptyRows columns={6} busy={busy} loaded={!!page}/>}</tbody></table></div>{page?.nextAfter && <button className="pc-iam-more" type="button" disabled={busy} onClick={() => void load(true)}>加载下一页（50 条）</button>}
  </section>;
}
