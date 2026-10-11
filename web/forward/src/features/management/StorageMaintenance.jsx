import {useState} from 'react';
import {STORAGE_POLICY_FIELDS, STORAGE_RECORD_KINDS, beginStorageDraft, storageDraftConflict, storageWriteRequest, storageBytes} from './storageMaintenance.mjs';

const display = value => value == null ? '—' : String(value);
const time = value => value ? new Date(value).toLocaleString() : '—';

function MaintenancePreview({preview, counts}) {
  if (!preview) return <p>尚未取得维护预览。</p>;
  return <>
    <p>预览时间：{time(preview.asOf)}。执行时服务器会重新计算符合已保存策略的记录，实际数量可能变化。</p>
    <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>记录类型</th><th>当前数量</th><th>预计清理</th></tr></thead><tbody>{Object.entries(STORAGE_RECORD_KINDS).map(([key, label]) => <tr key={key}><td>{label}</td><td>{display(counts?.[key])}</td><td>{display(preview.delete?.[key])}</td></tr>)}</tbody></table></div>
    <p>受保护修订 {display(preview.protectedRevisionCount)} 个；未完成操作 {display(preview.nonterminalOperations)} 条。</p>
    <div className="management-revisions">{[['draft', '草稿'], ['active', '运行版本'], ['previous', '回滚版本'], ['validated', '已校验版本']].map(([key, label]) => <div key={key}><span>保护 · {label}</span><strong>{display(preview.protectedRevisions?.[key])}</strong></div>)}</div>
    <p>未完成操作、仍保留的导入来源及补发队列来源配置也受保护。SOE 与普通转发补发队列不参与维护。</p>
  </>;
}

const maintenanceStates = {stopped:'已停止',disabled:'未启用',waiting:'等待到期',busy:'配置操作忙，已延后',running:'正在维护',failed:'上次检查或维护失败'};

export function StorageMaintenance({client, snapshot, draftRevision, disabled, state, setState, onFeedback, onError, onChanged}) {
  const [reading, setReading] = useState(false);
  const [error, setError] = useState('');
  const conflict = storageDraftConflict(state, snapshot, draftRevision);
  const busy = reading || Boolean(state?.pending);
  const usage = snapshot?.usage;
  const last = snapshot?.lastMaintenance;

  function begin(mode) {
    try {setState({...beginStorageDraft({snapshot, draftRevision, mode}), counts: snapshot.counts}); setError('');}
    catch (failure) {setError(failure.message);}
  }

  async function read() {
    setReading(true); setError('');
    try {onChanged(await client.storage()); onFeedback('已重新读取存储策略与维护预览；已有表单保留。');}
    catch (failure) {onError(failure);}
    finally {setReading(false);}
  }

  async function submit(event) {
    event.preventDefault();
    let body;
    try {body = storageWriteRequest({state, snapshot, draftRevision});}
    catch (failure) {setError(failure.message); return;}
    const submitted = state;
    setState({...submitted, pending: true}); setError('');
    try {
      const result = submitted.mode === 'policy' ? await client.saveStoragePolicy(body) : await client.maintainStorage(body);
      onChanged(result); setState(null);
      onFeedback(submitted.mode === 'policy' ? `存储策略 ${result.policyRevision} 已保存；${result.policy.autoMaintenanceEnabled ? '自动历史维护已启用，将按已保存间隔执行。' : '自动历史维护已关闭，可手动预览并确认维护。'}`
        : `维护已完成：${Object.entries(STORAGE_RECORD_KINDS).map(([key, label]) => `${label} ${result.lastMaintenance?.removed?.[key] ?? '—'} 条`).join('，')}。SOE 和补发队列未清理。`);
    } catch (failure) {setState({...submitted, pending: false}); onError(failure);}
  }

  return <section className="panel management-section">
    <div className="panel-heading"><h2>存储与历史维护</h2><span>策略版本 {display(snapshot?.policyRevision)} · 数据库 schema {display(snapshot?.schemaVersion)}</span></div>
    <p>手动维护或明确启用的定期维护按保留天数或数量清理历史，保护正在使用的配置和未完成操作。清理不可撤销，不保证缩小数据库文件；未确认事件和补发记录不参与清理。</p>
    <div className="management-row-actions"><button className="ghost-button" disabled={disabled || busy} onClick={read}>{reading ? '正在读取存储…' : '刷新存储预览'}</button><button className="ghost-button" disabled={disabled || busy || !snapshot || Boolean(state)} onClick={() => begin('policy')}>编辑存储策略</button><button className="primary-button" disabled={disabled || busy || !snapshot || Boolean(state)} onClick={() => begin('maintenance')}>预览并确认维护</button></div>
    {!snapshot && <p role="status">正在读取服务器存储状态…</p>}
    {snapshot && <>
      <p>策略更新时间：{time(snapshot.policyUpdatedAt)}。自动历史维护：{snapshot.policy.autoMaintenanceEnabled ? '已启用' : '未启用'}。</p>
      {snapshot.autoMaintenance && <p>调度状态：{maintenanceStates[snapshot.autoMaintenance.state] || display(snapshot.autoMaintenance.state)} · 下次检查：{time(snapshot.autoMaintenance.nextRunAt)} · 最近尝试：{time(snapshot.autoMaintenance.lastAttemptAt)}。每轮最多清理 {snapshot.policy.autoMaintenanceBatchRows} 行；配置操作忙时延后。</p>}
      <div className="management-revisions"><div><span>磁盘可用空间</span><strong>{storageBytes(usage?.availableDiskBytes)}</strong></div><div><span>低空间保护阈值</span><strong>{storageBytes(usage?.minimumFreeBytes)}</strong></div><div><span>配置库 / WAL 大小</span><strong>{storageBytes(usage?.database?.databaseBytes)} / {storageBytes(usage?.database?.walBytes)}</strong></div><div><span>配置库配额</span><strong>{storageBytes(usage?.database?.maximumDatabaseBytes)}</strong></div></div>
      {usage?.lowDiskSpace && <p role="alert">磁盘可用空间低于保护阈值，请检查存储；维护不会清理未确认的事件或补发队列。</p>}
      {usage?.warningDiskSpace && !usage?.lowDiskSpace && <p role="alert">磁盘空间低于预警阈值 {storageBytes(usage.warningFreeBytes)}；请检查留存、队列与备份占用。</p>}
      <details><summary>查看数据库与队列占用</summary><pre>{JSON.stringify(usage, null, 2)}</pre></details>
      <h3>{state?.mode === 'maintenance' ? '本次确认的维护预览' : '已保存策略的维护预览'}</h3>
      <MaintenancePreview preview={state?.mode === 'maintenance' ? state.preview : snapshot.preview} counts={state?.mode === 'maintenance' ? state.counts : snapshot.counts}/>
      {last && <><h3>最近一次实际维护</h3><p>{time(last.executedAt)} · 策略 {display(last.policyRevision)} · 工程草稿 {display(last.draftRevision)}</p><div className="management-revisions">{Object.entries(STORAGE_RECORD_KINDS).map(([key, label]) => <div key={key}><span>已清理 · {label}</span><strong>{display(last.removed?.[key])} 条</strong></div>)}</div><p>WAL 检查点 {display(last.checkpoint?.mode)} · 忙状态 {display(last.checkpoint?.busy)} · 日志帧 {display(last.checkpoint?.logFrames)} · 已完成帧 {display(last.checkpoint?.checkpointedFrames)}。</p></>}
      {!last && <p>尚无历史维护记录。</p>}
    </>}
    {state && <form className="management-channel-detail" onSubmit={submit}>
      <h3>{state.mode === 'policy' ? '编辑存储保留策略' : '确认手动维护'}</h3>
      {state.mode === 'policy' ? <><div className="management-filters">{Object.entries(STORAGE_POLICY_FIELDS).map(([key, {label, minimum, maximum, type}]) => type === 'boolean' ? <label key={key} className="setting-field"><span><input type="checkbox" checked={state.policy[key]} disabled={disabled || state.pending} onChange={event=>{setState({...state,policy:{...state.policy,[key]:event.target.checked}});setError('');}}/>{label}</span></label> : <label key={key} className="setting-field"><span>{label}</span><input type="number" min={minimum} max={maximum} step="1" value={state.policy[key]} disabled={disabled || state.pending} required onChange={event => {setState({...state, policy: {...state.policy, [key]: event.target.value === '' ? '' : Number(event.target.value)}}); setError('');}}/><small>{minimum}～{maximum}</small></label>)}</div><p>自动维护默认关闭。启用后按单调时间间隔调度，每轮行数有界；保护关系可能使实际保留数量高于上限。</p></>
        : <label className="setting-field"><span><input type="checkbox" checked={state.confirmed} disabled={disabled || state.pending || Boolean(conflict)} onChange={event => {setState({...state, confirmed: event.target.checked}); setError('');}}/> 我已核对维护范围，确认按已保存策略不可撤销地清理符合条件的记录</span></label>}
      {conflict && <p role="alert">{conflict}</p>}
      <div className="management-row-actions"><button className="primary-button" type="submit" disabled={disabled || busy || Boolean(conflict) || (state.mode === 'maintenance' && !state.confirmed)}>{state.pending ? '正在执行存储操作…' : state.mode === 'policy' ? '保存存储策略' : '确认执行手动维护'}</button><button className="ghost-button" type="button" disabled={state.pending} onClick={() => {setState(null); setError(''); onFeedback('已关闭本次存储表单；服务端已完成的操作不会撤销。');}}>取消存储表单</button></div>
    </form>}
    {error && <p role="alert">{error}</p>}
  </section>;
}
