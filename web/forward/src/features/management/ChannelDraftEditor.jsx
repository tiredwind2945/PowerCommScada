import {useMemo, useState} from 'react';
import {ChannelList, ChannelDetail, Iec104Fields} from '@powercomm/channel-ui/v1';
import {Iec61850Fields} from './Iec61850Fields.jsx';
import {isEditableIec61850Channel} from './iec61850Draft.mjs';
import {
  parseChannelProject, beginChannelDraft, beginChannelDeletion, writeChannelDraft,
  channelDraftConflict, channelReferenceImpact, pageChannelRecords, channelInScope, isEditableIec104Channel,
} from './channelDraft.mjs';

const display = value => value == null || value === '' ? '—' : String(value);
const rowOf = (channel, revision) => ({id: channel.id, name: display(channel.name), enabled: channel.enabled !== false,
  protocol: display(channel.config?.type || channel.protocol), settings: channel.config, rowVersion: revision,
  roleLabel: [1, 2].includes(channel.role) ? '转发' : [0, 3].includes(channel.role) ? '采集' : '其他',
  statusLabel: '编辑区 · 尚未应用'});

function ImpactList({title, rows, render = value => value}) {
  const [offset, setOffset] = useState(0);
  if (!rows.length) return <p>{title}：0 条</p>;
  const start = offset < rows.length ? offset : 0;
  return <section className="management-impact-list" aria-label={title}>
    <h4>{title}（{rows.length} 条）</h4>
    <ul>{rows.slice(start, start + 25).map((record, index) => <li key={start + index}>{render(record)}</li>)}</ul>
    <div className="management-pager"><span>{start + 1}～{Math.min(start + 25, rows.length)} · 每页 25 条</span>
      <button className="ghost-button" type="button" disabled={start === 0} onClick={() => setOffset(Math.max(0, start - 25))}>上一页</button>
      <button className="ghost-button" type="button" disabled={start + 25 >= rows.length} onClick={() => setOffset(start + 25)}>下一页</button>
    </div>
  </section>;
}

function ReferenceImpact({impact, channelId, deleting = false}) {
  return <div className="management-channel-impact">
    <ImpactList key={`${channelId}-bindings`} title={deleting ? '同时删除的全部绑定' : '关联的全部绑定'} rows={impact.bindings}
      render={binding => <>{display(binding.id)} · 点 {display(binding.pointId)} · {binding.mode === 0 ? '输入' : binding.mode === 1 ? '输出' : '方向未明'} · {binding.enabled === false ? '禁用' : '启用'}</>}/>
    <ImpactList key={`${channelId}-routes`} title={deleting ? '同时删除的全部路由' : '关联的全部路由'} rows={impact.routes}
      render={route => <>{display(route.id)} · {display(route.sourceChannelId)} → {display(route.targetChannelId)} · 组 {display(route.mappingGroupId)} · {route.enabled === false ? '禁用' : '启用'}</>}/>
    <ImpactList key={`${channelId}-points`} title="保留但可能受影响的点位" rows={impact.pointIds}/>
    {deleting && <><ImpactList key={`${channelId}-groups`} title="保留的关联映射组" rows={impact.mappingGroupIds}/>
      <ImpactList key={`${channelId}-mappings`} title="保留的关联点值转换" rows={impact.mappingIds}/></>}
  </div>;
}

export function ChannelDraftEditor({text, revision, disabled, onChange, onFeedback, selected, onSelect, editor, setEditor, catalogs, scopeLocked = false, renderDevicePoints, channelScope = 'all'}) {
  const [query, setQuery] = useState('');
  const [offset, setOffset] = useState(0);
  const [error, setError] = useState('');
  const parsed = useMemo(() => {try {return {project: parseChannelProject(text), error: ''};}
    catch (failure) {return {project: null, error: failure.message};}}, [text]);
  const project = parsed.project;
  const page = pageChannelRecords(project, query, offset, 25, channelScope);
  const rows = page.rows.map(channel => rowOf(channel, revision));
  const selectedMatches = (project?.channels ?? []).filter(channel => channel && typeof channel.id === 'string' && channel.id === selected && channelInScope(channel, channelScope));
  const channel = selectedMatches.length === 1 ? rowOf(selectedMatches[0], revision) : null;
  const conflict = channelDraftConflict(editor, text, revision);
  const record = editor?.record;
  const writable = !disabled && !!project;
  const iec104 = isEditableIec104Channel(record);
  const iec61850 = isEditableIec61850Channel(record);
  const server = iec104 && record.config.type === 'iec104-server';
  const disablingImpact = useMemo(() => {
    if (editor?.mode !== 'edit' || record?.enabled !== false || !project) return null;
    try {return channelReferenceImpact(project, editor.originalId);} catch {return null;}
  }, [editor?.mode, editor?.originalId, record?.enabled, project]);

  function start(mode, id, type) {
    try {
      setEditor(mode === 'delete' ? beginChannelDeletion({text, revision, id}) : beginChannelDraft({text, revision, mode, id, type}));
      setError('');
    } catch (failure) {setError(failure.message);}
  }

  function patch(values) {
    setError('');
    setEditor({...editor, record: {...record, ...values}});
  }

  function write(event) {
    event.preventDefault();
    if (!writable || conflict) return;
    try {
      const next = writeChannelDraft({text, revision, draft: editor});
      onChange(next);
      onSelect(editor.mode === 'delete' ? '' : record.id);
      setEditor(null);
      setError('');
      onFeedback(`通道 ${record.id} 已${editor.mode === 'delete' ? '删除并' : ''}写入工程编辑区，尚未保存或应用；请保存并执行服务器校验。`);
    } catch (failure) {setError(failure.message);}
  }

  return <section className="panel management-section">
    <h2>{channelScope === 'forwarding' ? '转发目标连接' : channelScope === 'acquisition' ? '采集通道草稿' : '通道草稿管理'}</h2>
    <p>新增、复制、编辑或删除工程通道。专用通信表单支持 IEC104 与 IEC61850 MMS Client/Server；其他既有协议可修改名称和启用状态、复制或删除，通信参数继续使用高级 JSON。写入后仍须保存、校验并应用。</p>
    {parsed.error && <p role="alert">无法使用通道编辑器：{parsed.error} 请先修正下方工程 JSON。</p>}
    <div className="management-filters">
      <label className="setting-field"><span>搜索草稿通道</span><input value={query} onChange={event => {setQuery(event.target.value); setOffset(0);}} placeholder="ID、名称或协议"/></label>
      <div className="management-filter-actions">
        {channelScope !== 'forwarding' && <button className="primary-button" disabled={!writable || !!editor} onClick={() => start('create', undefined, 'iec104-client')}>新增 IEC104 采集 Client</button>}
        {channelScope !== 'acquisition' && <button className="ghost-button" disabled={!writable || !!editor} onClick={() => start('create', undefined, 'iec104-server')}>新增 IEC104 转发 Server</button>}
        {channelScope !== 'forwarding' && <button className="ghost-button" disabled={!writable || !!editor} onClick={() => start('create', undefined, 'iec61850-client')}>新增 MMS 采集 Client</button>}
        {channelScope !== 'acquisition' && <button className="ghost-button" disabled={!writable || !!editor} onClick={() => start('create', undefined, 'iec61850-server')}>新增 MMS 转发 Server</button>}
        <button className="ghost-button" disabled={!query} onClick={() => {setQuery(''); setOffset(0);}}>清除搜索</button>
      </div>
    </div>
    <ChannelList channels={rows} selectedId={selected} onSelect={id => {if (!editor && !scopeLocked) onSelect(id);}}
      emptyText={project ? '没有符合条件的通道，可以新增通道或清除搜索。' : '等待可编辑的 schema 6 工程。'}/>
    <div className="management-pager"><span>匹配 {page.total} 条 · 当前 {page.total ? page.offset + 1 : 0}～{Math.min(page.offset + page.limit, page.total)} · 每页 {page.limit} 条</span>
      <button className="ghost-button" disabled={page.offset === 0} onClick={() => setOffset(Math.max(0, page.offset - page.limit))}>上一页</button>
      <button className="ghost-button" disabled={page.offset + page.limit >= page.total} onClick={() => setOffset(page.offset + page.limit)}>下一页</button>
    </div>
    {selectedMatches.length > 1 && <p role="alert">所选通道 ID 重复，请先修正工程 JSON。</p>}
    {channel && <ChannelDetail channel={channel}>
      <div className="management-row-actions">
        <button className="pc-channel-button" disabled={!writable || !!editor} onClick={() => start('edit', selected)}>编辑通道草稿</button>
        <button className="pc-channel-button" disabled={!writable || !!editor} onClick={() => start('copy', selected)}>复制通道</button>
        <button className="pc-channel-button" disabled={!writable || !!editor} onClick={() => start('delete', selected)}>删除通道</button>
      </div>
      <details><summary>查看通道原始配置</summary><pre>{JSON.stringify(selectedMatches[0], null, 2)}</pre></details>
    </ChannelDetail>}
    {editor && record && channelInScope(record, channelScope) && <form className="pc-channel-editor" onSubmit={write}>
      <div className="pc-channel-heading"><h3>{editor.mode === 'delete' ? '确认删除通道' : editor.mode === 'edit' ? '编辑通道' : editor.mode === 'copy' ? '复制通道' : '新增通道'} · {record.id || '尚未填写 ID'}</h3><span className="pc-channel-badge">尚未写入工程</span></div>
      {editor.mode === 'delete' ? <>
        <p>将删除通道 {record.id} 及全部关联绑定和路由，包括已禁用记录。点位、映射组、点值转换及其他通道保留；剩余关联必须重新执行服务器校验。</p>
        <ReferenceImpact impact={editor.impact} channelId={editor.originalId} deleting/>
        <label className="pc-channel-check"><input type="checkbox" checked={editor.confirmed} disabled={!writable || !!conflict}
          onChange={event => {setEditor({...editor, confirmed: event.target.checked}); setError('');}}/><span>我已逐项核对上述影响，确认级联删除通道及关联绑定、路由</span></label>
      </> : <>
        {editor.mode === 'copy' && <p role="status">副本默认禁用，仅复制该通道的参数；点位、绑定和路由均不复制。请填写新的稳定 ID，启用前检查通信地址和监听端口，避免与现有通道冲突。禁用副本仍须通过通信字段校验。</p>}
        <div className="pc-channel-fields">
          <label><span>稳定 ID{editor.mode === 'edit' ? ' · 不可修改' : ' · 本工程通道集合唯一'}</span><input id="channel-draft-id" value={record.id ?? ''} required readOnly={editor.mode === 'edit'} disabled={!writable || !!conflict} onChange={event => patch({id: event.target.value})}/></label>
          <label><span>通道名称</span><input id="channel-draft-name" value={record.name ?? ''} required disabled={!writable || !!conflict} onChange={event => patch({name: event.target.value})}/></label>
          <label className="pc-channel-check"><input id="channel-draft-enabled" type="checkbox" checked={record.enabled !== false} disabled={!writable || !!conflict} onChange={event => patch({enabled: event.target.checked})}/><span>配置启用</span></label>
        </div>
        <p>协议：{display(record.config?.type)} · 角色：{['Client', 'Server', 'Sender', 'Receiver'][record.role] ?? display(record.role)}。既有通道的协议、角色和稳定 ID 在此表单中保持不变。</p>
        {iec104 ? <>
          <Iec104Fields value={record.config} onChange={config => patch({config})} disabled={!writable || !!conflict} maximumCommonAddress={65535} server={server} basicOnly={!server} prefix="channel-draft-config"/>
          {!server && <div className="pc-channel-fields">
            {[['localAddress', '本地绑定地址（可空）'], ['stationTimeZone', '站点时区（可空）']].map(([key, label]) => <label key={key}><span>{label}</span><input id={`channel-draft-config-${key}`} value={record.config[key]} maxLength={128} disabled={!writable || !!conflict} placeholder={key === 'stationTimeZone' ? 'Asia/Shanghai' : ''} onChange={event => patch({config: {...record.config, [key]: event.target.value}})}/></label>)}
            <label><span>重连间隔（毫秒）</span><input id="channel-draft-config-reconnectIntervalMs" type="number" min="1" max="2147483647" step="1" required value={record.config.reconnectIntervalMs} disabled={!writable || !!conflict} onChange={event => patch({config: {...record.config, reconnectIntervalMs: event.target.value === '' ? '' : Number(event.target.value)}})}/></label>
            {[['autoReconnect', '自动重连'], ['automaticGeneralInterrogation', '连接后总召']].map(([key, label]) => <label className="pc-channel-check" key={key}><input type="checkbox" checked={record.config[key]} disabled={!writable || !!conflict} onChange={event => patch({config: {...record.config, [key]: event.target.checked}})}/><span>{label}</span></label>)}
          </div>}
          {server && <div className="pc-channel-fields">
            <label><span>转发站点时区</span><input id="channel-draft-server-timezone" value={record.config.stationTimeZone} maxLength={128} required disabled={!writable || !!conflict} placeholder="UTC 或 Asia/Shanghai" onChange={event=>patch({config:{...record.config,stationTimeZone:event.target.value}})}/><small>TI30/36按此时区编码源时标；缺少源时标时拒绝输出。</small></label>
            <label><span>最大连接数（1～10）</span><input id="channel-draft-maximum-connections" type="number" min="1" max="10" step="1" required value={record.config.maximumConnections} disabled={!writable || !!conflict} onChange={event => patch({config: {...record.config, maximumConnections: event.target.value === '' ? '' : Number(event.target.value)}})}/></label>
            {[['independentSessions', '独立会话'], ['interrogationEnabled', '允许总召'], ['clockSynchronizationEnabled', '允许时钟同步']].map(([key, label]) => <label className="pc-channel-check" key={key}><input type="checkbox" checked={record.config[key]} disabled={!writable || !!conflict} onChange={event => patch({config: {...record.config, [key]: event.target.checked}})}/><span>{label}</span></label>)}
          </div>}
        </> : iec61850 ? <Iec61850Fields key={`${editor.mode}-${editor.originalId ?? record.config.type}`} value={record.config} onChange={config => patch({config})} disabled={!writable || !!conflict}
          resources={Array.isArray(project?.iec61850Resources) ? project.iec61850Resources : []} catalog={catalogs?.[record.config.scdResourceId]}
          originalConfig={(project?.channels ?? []).find(item => item?.id === editor.originalId)?.config}/>
          : <><p>该协议通信参数使用高级 JSON 编辑；此表单完整保留其配置和扩展字段。</p><details><summary>查看保留的通信配置</summary><pre>{JSON.stringify(record.config, null, 2)}</pre></details></>}
        {disablingImpact && (disablingImpact.bindings.length > 0 || disablingImpact.routes.length > 0) && <>
          <p role="alert">禁用此通道会影响下列引用。绑定即使已经禁用，也不能引用禁用通道；启用路由须引用启用通道。工程编辑区会保留这些记录，服务器校验将拒绝不合法引用，请先调整绑定和路由。</p>
          <ReferenceImpact impact={disablingImpact} channelId={editor.originalId}/>
        </>}
      </>}
      {conflict && <p role="alert">{conflict}</p>}
      <p className="pc-channel-hint">仅修改本地工程编辑区。地址合法性、资源、监听冲突和完整引用关系以服务器校验及应用结果为准；应用当前会停止并启动整个工程。</p>
      <div className="pc-channel-actions">
        <button className="pc-channel-button pc-primary" type="submit" disabled={!writable || !!conflict || (editor.mode === 'delete' && !editor.confirmed)}>{editor.mode === 'delete' ? '确认级联删除并写入编辑区' : '写入工程编辑区'}</button>
        <button className="pc-channel-button" type="button" onClick={() => {setEditor(null); setError(''); onFeedback('已取消通道表单，工程编辑区未因此变化。');}}>取消本次表单</button>
      </div>
    </form>}
    {error && <p role="alert">{error}</p>}
    {renderDevicePoints?.(channel ? selected : '', selectedMatches.length === 1 ? selectedMatches[0] : null)}
  </section>;
}
