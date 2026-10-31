import React, {useLayoutEffect, useMemo, useRef, useState} from 'react';
import {createDiagnosticsClient} from './client.mjs';
import {createDiagnosticQuery} from './query.mjs';
import {availabilityLabels, sourceStatusLabels, availabilityTone, diagnosticErrorMessage, issueLabel, formatPointTime, exactPointTime, qualityLabel} from './model.mjs';
import './diagnostics.css';
import {PointPicker} from './PointPicker.jsx';

const present = value => value === null ? '未提供' : value;
function Facts({rows}) {return <dl>{rows.map(([name, value]) => <div key={name}><dt>{name}</dt><dd>{value}</dd></div>)}</dl>;}

export function DiagnosticReport({report, queriedAt}) {
  const {published, runtime} = report, snapshot = runtime?.snapshot, point = snapshot?.point;
  return <div className="pc-diag-result" aria-label="单点诊断查询结果">
    <div className="pc-diag-summary"><strong>{published.name || report.pointId}</strong><span className="pc-diag-badge" data-tone={availabilityTone(report.availability)}>{availabilityLabels[report.availability]}</span><span className="pc-diag-badge">{sourceStatusLabels[published.sourceStatus]}</span></div>
    <p className="pc-diag-muted">{queriedAt && `查询完成：${queriedAt}。`}这是本次查询的读视图，状态不会自动刷新。同步状态不保证设备在线、数据持续更新或可控制。</p>
    <div className="pc-diag-grid">
      <section className="pc-diag-card" aria-label="中心已发布配置"><h3>中心已发布配置</h3><Facts rows={[
        ['工程 ID', report.projectId], ['逻辑点 ID', report.pointId], ['已发布版本', present(published.revisionId)], ['点位类型', published.valueKind || '未提供'], ['单位', published.unit || '未提供'], ['来源状态', sourceStatusLabels[published.sourceStatus]]
      ]}/></section>
      <section className="pc-diag-card" aria-label="认证连接声明"><h3>认证连接与版本声明</h3>{runtime ? <><Facts rows={[
        ['观测节点', runtime.nodeId], ['节点认证连接', runtime.nodeOnline ? '在线' : '离线'], ['本次连接工程登记', runtime.projectRegistered ? '已登记' : '未登记'], ['连接期望版本', present(runtime.expectedRevision)], ['本次连接声明版本', present(runtime.reportedRevision)], ['认证会话代次', runtime.authenticatedSessionEpoch]
      ]}/><p>连接声明版本来自节点建立本次连接时的报告，不证明查询此刻节点已实际生效。</p></> : <p>没有唯一启用来源，或没有可供核对的节点观测。</p>}</section>
      <section className="pc-diag-card" aria-label="最近可信点快照"><h3>最近可信点快照</h3>{snapshot ? <Facts rows={[
        ['点快照版本', snapshot.configRevision], ['快照同步标记', snapshot.availability === 'current' ? '分区标记已同步' : '陈旧快照'], ['快照会话代次', snapshot.sessionEpoch], ['期望来源代次', present(snapshot.expectedSourceGeneration)], ['点来源代次', point?.sourceGeneration ?? '尚无此点观测'], ['下一条序号', snapshot.nextSequence], ['观测绑定', point?.bindingId ?? '未提供'], ['观测通道', point?.channelId ?? '未提供']
      ]}/> : <p>尚无可信点快照。连接在线也可能仍在等待完整快照同步。</p>}</section>
      <section className="pc-diag-card" aria-label="观测质量与时间"><h3>观测质量与时间</h3>{point ? <><Facts rows={[
        ['统一质量', qualityLabel(point.quality)], ['原始协议质量', point.quality.raw ? `${point.quality.raw.protocol} · 位值 ${point.quality.raw.bits}` : '未提供'], ['源时间', <span title={exactPointTime(point.sourceTime)}>{formatPointTime(point.sourceTime)}</span>], ['接收时间', <span title={exactPointTime(point.receivedTime)}>{formatPointTime(point.receivedTime)}</span>]
      ]}/><p>源时间缺失保持缺失；不以接收时间替代。诊断查询不读取点值。</p></> : <p>此逻辑点尚无可核对的质量和时间观测。</p>}</section>
    </div>
    {report.issues.length > 0 && <section className="pc-diag-issues" aria-label="诊断核对项"><h3>需要核对</h3><ul>{report.issues.map(issue => <li key={issue}>{issueLabel(issue)}</li>)}</ul></section>}
    <div className="pc-diag-sources"><table><caption>已发布来源（{published.sources.length} 条）</caption><thead><tr>{['节点', '通道', '来源绑定', '配置状态'].map(name => <th key={name} scope="col">{name}</th>)}</tr></thead><tbody>{published.sources.map(source => <tr key={JSON.stringify([source.nodeId, source.channelId, source.bindingId])}><td>{source.nodeId}</td><td>{source.channelName || source.channelId}<small>{source.channelName ? source.channelId : ''}</small></td><td>{source.bindingId}</td><td>{source.enabled ? '启用' : '停用'}</td></tr>)}{!published.sources.length && <tr><td colSpan={4}>没有已发布来源。</td></tr>}</tbody></table></div>
    <details className="pc-diag-details"><summary>核对原始诊断字段</summary><pre>{JSON.stringify(report, null, 2)}</pre></details>
  </div>;
}

export function PointDiagnostics({context}) {
  const [projectId, setProjectId] = useState(context.projectId || ''), [pointId, setPointId] = useState('');
  const [state, setState] = useState({busy: false, result: null, error: null}), [queriedAt, setQueriedAt] = useState('');
  const callbacks = useRef(context);callbacks.current = context;
  const client = useMemo(() => createDiagnosticsClient(), []);
  const query = useMemo(() => createDiagnosticQuery({read: (scope, signal) => client.point(scope, signal), onState: value => {
    setState(value);if (value.result) setQueriedAt(new Date().toISOString());else setQueriedAt('');
  }, onSessionExpired: () => callbacks.current.onSessionExpired?.()}), [client, context.epoch]);
  useLayoutEffect(() => {query.clear();return () => query.cancel();}, [query, context.visible]);
  useLayoutEffect(() => () => query.dispose(), [query]);
  useLayoutEffect(()=>{const reference=context.openPoint;if(!context.visible||!reference)return;query.clear();setProjectId(reference.projectId);setPointId(reference.pointId);if(!context.preview)void query.run({projectId:reference.projectId,pointId:reference.pointId});},[query,context.visible,context.openPoint?.nonce]);
  function change(setValue, value) {query.clear();setValue(value);}
  if (!context.visible) return null;
  return <section className="pc-diag-panel" aria-label="单点来源与版本诊断">
    <h2>点位诊断</h2>{context.openPoint&&<p className="pc-diag-context">来自设备：{context.openPoint.equipmentName||context.openPoint.equipmentId} · {context.openPoint.pointId} <button type="button" onClick={()=>context.onReturn?.()}>返回设备详情</button></p>}
    <p className="pc-diag-muted">选择点位，核对来源、版本、连接和数据质量。查询结果不会自动刷新。</p>
    <PointPicker projectId={projectId} pointId={pointId} onPoint={value=>change(setPointId,value)} onSessionExpired={context.onSessionExpired}/>
    <form className="pc-diag-form" onSubmit={event => {event.preventDefault();if (context.visible && !context.preview) void query.run({projectId: projectId.trim(), pointId: pointId.trim()});}}>
      <details className="pc-diag-manual"><summary>高级：按 ID 查询</summary><div className="pc-diag-picker">
      <label><span>逻辑点 ID</span><input aria-label="诊断逻辑点 ID" autoComplete="off" maxLength={64} value={pointId} placeholder="稳定逻辑点 ID" onChange={event => change(setPointId, event.target.value)}/></label>
      </div></details><button type="submit" disabled={state.busy || !!context.preview || !projectId.trim() || !pointId.trim()}>查询 / 重新核对</button>
    </form>
    <p className="pc-diag-message" role="status" aria-live="polite" data-error={!!state.error}>{context.preview ? '页面预览：查询已禁用。' : state.error ? diagnosticErrorMessage(state.error) : state.busy ? '正在核对此点的已发布来源和观测…' : state.result ? '本次查询完成；版本声明与观测质量分别呈现。' : '选择点位后点击查询。'}</p>
    {state.result && <DiagnosticReport report={state.result} queriedAt={queriedAt}/>}
  </section>;
}
