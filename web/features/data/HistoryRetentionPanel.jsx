import React, {useEffect, useRef, useState} from 'react';
import {formatPointTime} from './model.mjs';
const blockers = {persistentPin: '备份、导出或恢复任务仍持有保护', unfinishedEventConsumer: '事件消费者尚未追平', unfinishedPackageOrRecovery: '工程包或恢复任务未完成', retentionDisabled: '清理尚未启用'};
export function HistoryRetentionPanel({client, projectId, pointId, kind, actorUserId, onAccessLost}) {
  const storageKey = `pc-history-retention:${actorUserId || 'current'}:${projectId}:${pointId}:${kind}`;
  const [head, setHead] = useState(null), [enabled, setEnabled] = useState(false), [days, setDays] = useState(1095);
  const [plan, setPlan] = useState(null), [pending, setPending] = useState(() => {try {return sessionStorage.getItem(storageKey) || '';} catch {return '';}});
  const [uncertain, setUncertain] = useState(false), [busy, setBusy] = useState(false), [note, setNote] = useState('默认不删除。先检查保留状态和任务保护，再预览清理范围。');
  const generation = useRef(0), controller = useRef(null), callbacks = useRef({onAccessLost});callbacks.current = {onAccessLost};
  useEffect(() => () => {generation.current++;controller.current?.abort();}, []);
  function remember(id) {setPending(id);try {if (id) sessionStorage.setItem(storageKey, id);else sessionStorage.removeItem(storageKey);} catch {}}
  async function run(operation) {
    controller.current?.abort();controller.current = new AbortController();const current = ++generation.current;setBusy(true);
    try {await operation(controller.current.signal, () => current === generation.current);}
    catch (reason) {if (current !== generation.current) return;setNote(reason.message);if ([0, 502, 503].includes(reason.status) && pending) setUncertain(true);if (reason.status === 401) callbacks.current.onAccessLost?.(reason);}
    finally {if (current === generation.current) setBusy(false);}
  }
  function inspect() {return run(async (signal, active) => {const result = await client.retention(pointId, kind, null, signal);if (!active()) return;setHead(result);setEnabled(result.enabled);setDays(result.retentionDays);setNote(result.cleanupEligible ? '当前没有保护阻塞；执行前仍会重新核验。' : result.blockers.map(code => blockers[code]).join('；'));});}
  function configure() {return run(async (signal, active) => {await client.retentionAction(pointId, kind, 'configure', {expectedRowVersion: head.rowVersion, enabled, retentionDays: days}, signal);if (!active()) return;setHead(null);setPlan(null);setNote('保留配置已保存，尚未执行删除；请重新检查。');});}
  function prepare() {
    const operationId = `hr-${crypto.randomUUID()}`;remember(operationId);setUncertain(true);
    return run(async (signal, active) => {const result = await client.retentionAction(pointId, kind, 'prepare', {expectedRowVersion: head.rowVersion, operationId}, signal);if (!active()) return;setPlan(result);setUncertain(false);setNote('已冻结候选范围。核对下列数量、截止和摘要后，才能执行本批。');});
  }
  function lookup() {return run(async (signal, active) => {const result = await client.retention(pointId, kind, pending, signal);if (!active()) return;setPlan(result);setUncertain(false);setNote(result.payload.state === 'completed' ? `原清理已完成：${result.payload.deletedCount} 条。未重发删除。` : '已查回原操作；请核对状态和有效期限。');if (result.payload.state === 'completed' || result.payload.state === 'archived') {remember('');setHead(null);}});}
  function execute() {setUncertain(true);return run(async (signal, active) => {const result = await client.retentionAction(pointId, kind, 'execute', {operationId: pending}, signal);if (!active()) return;setPlan(result);setUncertain(false);remember('');setHead(null);setNote(`本批已清理 ${result.payload.deletedCount} 条，保留边界及原样本基线已持久保存。不会自动继续清理。`);});}
  return <details className="pc-data-retention"><summary>历史保留与受保护清理</summary>
    <p>仅管理本点的{kind === 'soe' ? '持久事件历史' : '实时增量历史'}，原始事件和告警恢复输入继续保留。清理必须具有独立执行权限。</p>
    <p role="status">{note}</p><button type="button" disabled={busy} onClick={() => void inspect()}>检查保留与水位</button>
    {head && <><p>当前保留 {head.retainedRows || '0'} 条 · 原载荷 {head.retainedPayloadBytes || '0'} 字节（不含索引和基线）</p>{head.consumerWatermarks?.length > 0 && <details><summary>同工程事件消费者水位</summary><ul>{head.consumerWatermarks.map(item => <li key={`${item.nodeId}:${item.streamId}`}>{item.nodeId} / {item.streamId} · 输入 {item.sourceNext} · 历史 {item.historyNext} · 告警 {item.alarmNext}</li>)}</ul></details>}<p>配置版本 {head.rowVersion} · 已保留起点 {head.retainedFrom ? formatPointTime(head.retainedFrom) : '未执行过清理'}</p><label><input type="checkbox" checked={enabled} disabled={busy || !!pending} onChange={event => setEnabled(event.target.checked)}/>显式启用清理策略</label><label>保留天数<input aria-label="历史保留天数" type="number" min="1" max="36500" value={days} disabled={busy || !!pending} onChange={event => setDays(Number(event.target.value))}/></label><button type="button" disabled={busy || !!pending || !Number.isInteger(days) || days < 1 || days > 36500} onClick={() => void configure()}>保存保留配置</button><button type="button" disabled={busy || !!pending || !head.cleanupEligible} onClick={() => void prepare()}>预览本批清理</button></>}
    {pending && <p>原操作：{pending} <button type="button" disabled={busy} onClick={() => void lookup()}>查询原清理操作</button></p>}
    {plan && <dl><dt>状态</dt><dd>{plan.payload.state}</dd><dt>接收时间截止（不含）</dt><dd>{formatPointTime(plan.payload.cutoff)}</dd><dt>候选记录</dt><dd>{plan.payload.candidateCount} 条</dd><dt>冻结摘要</dt><dd className="pc-data-retention-digest">{plan.payload.candidateSha256}</dd><dt>计划有效至</dt><dd>{plan.payload.expiresAt}</dd></dl>}
    {pending && plan?.payload.state === 'planned' && !uncertain && <><button type="button" disabled={busy} onClick={() => void execute()}>执行已预览的本批清理</button><button type="button" disabled={busy} onClick={() => {remember('');setPlan(null);setNote('本轮未执行；重新检查后可准备新的候选范围。');}}>结束本轮预览</button></>}
    {uncertain && <p>结果待核查；只查询上述原操作，不创建替代操作或重新发送删除。</p>}
  </details>;
}
