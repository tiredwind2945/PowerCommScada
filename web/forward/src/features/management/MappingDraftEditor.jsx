import {useId, useMemo, useState} from 'react';
import {BindingList, Iec104BindingFields} from '@powercomm/binding-ui/v1';
import {Iec61850BindingFields} from './Iec61850Fields.jsx';
import {changeBindingProtocol} from './mappingDraft.mjs';
import {
  MAPPING_KINDS, MAPPING_OPERATIONS, IEC104_INPUT_TYPES, IEC104_OUTPUT_TYPES,
  parseMappingProject, beginMappingDraft, beginMappingDeletion, writeMappingDraft,
  mappingDraftConflict, pageMappingRecords, mappingReferenceSuggestions, isEditableBinding,
  channelAcceptsBinding,
  ROUTE_SEND_MODES, ROUTE_QUALITIES, routeStrategyValues, patchRouteStrategy, routeStrategySummary,
} from './mappingDraft.mjs';

const display = value => value == null || value === '' ? '—' : String(value);
const numberValue = value => value === '' ? '' : Number(value);
const collection = (project, kind) => project?.[kind] ?? [];
const pointKind = point => point ? `${point.kind === 0 ? '状态' : point.kind === 1 ? '测量' : '未知种类'} / ${['Boolean', 'Integer', 'Real'][point.valueType] ?? '未知类型'}` : '';

function ReferenceField({label, project, kind, value, onChange, disabled, predicate}) {
  const listId = useId();
  const {rows, total} = mappingReferenceSuggestions(project, kind, value ?? '', predicate);
  const selected = collection(project, kind).find(item => item?.id === value);
  return <label className="setting-field"><span>{label} · 稳定 ID</span>
    <input list={listId} value={value ?? ''} disabled={disabled} autoComplete="off" onChange={event => onChange(event.target.value)} placeholder="输入 ID 或名称，选择对应 ID"/>
    <datalist id={listId}>{rows.map(item => <option key={item.id} value={item.id}>{display(item.name || item.id)}</option>)}</datalist>
    <small>{selected ? `${selected.name || selected.id}${kind === 'points' ? ` · ${pointKind(selected)}` : ''}${selected.enabled === false ? ' · 已禁用' : ''}` : '尚未选择现有记录'} · 提示最多 20 项{total > 20 ? `（匹配 ${total} 项，请继续输入）` : ''}</small>
  </label>;
}

function RecordSummary({kind, record}) {
  if (kind === 'bindings') return <>{display(record.pointId)}<small>{record.mode === 0 ? '输入' : record.mode === 1 ? '输出' : `方向 ${record.mode}`} · {display(record.channelId)}</small></>;
  if (kind === 'mappings') return <>{display(record.sourcePointId)} → {display(record.targetPointId)}<small>{MAPPING_OPERATIONS[record.operation ?? 0] ?? '未知操作'} · 组 {display(record.groupId)}</small></>;
  if (kind === 'forwardRules') return <>{display(record.sourceChannelId)} → {display(record.targetChannelId)}<small>组 {display(record.mappingGroupId)}</small><small>{routeStrategySummary(record)}</small></>;
  return <>{display(record.name)}<small>转换和路由通过该组 ID 关联</small></>;
}

function ImpactIds({title, ids}) {
  if (!ids.length) return null;
  return <p>{title}：{ids.length} 条 · {ids.slice(0, 10).join('、')}{ids.length > 10 ? ' …' : ''}</p>;
}

function RouteStrategyForm({draft, setDraft, disabled}) {
  const {filter, sendPolicy} = routeStrategyValues(draft.record);
  const qualities = Array.isArray(filter.qualities) ? filter.qualities : [];
  const patch = (section, field, value) => setDraft(patchRouteStrategy(draft, section, field, value));
  return <>
    <h4>过滤与发送策略</h4>
    <p>过滤作用于该路由的输出点，包括原值和派生值。未配置策略时发送全部品质的输出点，采用变化发送。</p>
    <div className="management-filters">
      <label className="setting-field"><span>过滤输出点位 ID · 一行一个</span><textarea rows="4" disabled={disabled} value={draft.routePointIdsText ?? (Array.isArray(filter.pointIds) ? filter.pointIds.map(String).join('\n') : '')} onChange={event => setDraft({...draft, routePointIdsText: event.target.value})} placeholder="留空表示全部输出点"/><small>填写现有点位的稳定 ID，不重复。服务器继续检查输出点的实际可达性。</small></label>
      <fieldset className="setting-field"><legend>允许输出的品质</legend>{Object.entries(ROUTE_QUALITIES).map(([value, label]) => <label key={value}><input type="checkbox" checked={qualities.includes(value)} disabled={disabled} onChange={event => patch('filter', 'qualities', event.target.checked ? [...qualities, value] : qualities.filter(item => item !== value))}/> {label}</label>)}<small>至少选择一种品质；未观察到的点不会生成输出值。</small></fieldset>
      <label className="setting-field"><span>数值过滤下限 · 可留空</span><input type="number" step="any" value={filter.minimum ?? ''} disabled={disabled} onChange={event => patch('filter', 'minimum', event.target.value === '' ? undefined : Number(event.target.value))}/></label>
      <label className="setting-field"><span>数值过滤上限 · 可留空</span><input type="number" step="any" value={filter.maximum ?? ''} disabled={disabled} onChange={event => patch('filter', 'maximum', event.target.value === '' ? undefined : Number(event.target.value))}/></label>
      <label className="setting-field"><span>路由发送模式</span><select value={sendPolicy.mode} disabled={disabled} onChange={event => patch('sendPolicy', 'mode', event.target.value)}>{!Object.hasOwn(ROUTE_SEND_MODES, sendPolicy.mode) && <option value={String(sendPolicy.mode)}>不支持的发送模式 · {display(sendPolicy.mode)}</option>}{Object.entries(ROUTE_SEND_MODES).map(([value, label]) => <option key={value} value={value}>{label}</option>)}</select></label>
      <label className="setting-field"><span>数字变化死区</span><input type="number" min="0" step="any" value={sendPolicy.deadband} disabled={disabled} onChange={event => patch('sendPolicy', 'deadband', numberValue(event.target.value))}/><small>有限非负数；品质变化绕过死区。</small></label>
      <label className="setting-field"><span>路由发送周期 · 毫秒</span><input type="number" min="100" max="86400000" step="1" value={sendPolicy.intervalMs} disabled={disabled} onChange={event => patch('sendPolicy', 'intervalMs', numberValue(event.target.value))}/><small>100～86400000；周期模式仅发送已有观测值。</small></label>
      <label className="setting-field"><span>持久补发</span><span><input type="checkbox" checked={sendPolicy.durable === true} disabled={disabled} onChange={event => patch('sendPolicy', 'durable', event.target.checked)}/> 持久补发（失败重试可能重复）</span><small>本地 SQLite 提交成功后进入补发队列。</small></label>
    </div>
    <p>持久补发按目标顺序重试；配置变更会隔离旧队列。队列清理依据协议现有完成证据，不代表目标业务已持久提交，也不保证恰好一次。</p>
  </>;
}

export function MappingDraftEditor({text, revision, disabled, draft, setDraft, onChange, onFeedback, catalogs, kinds = Object.keys(MAPPING_KINDS), bindingMode, title = '绑定、映射与路由草稿'}) {
  const [kind, setKind] = useState(kinds[0]);
  const [query, setQuery] = useState('');
  const [offset, setOffset] = useState(0);
  const [error, setError] = useState('');
  const parsed = useMemo(() => {try {return {project: parseMappingProject(text), error: ''};} catch (failure) {return {project: null, error: failure.message};}}, [text]);
  const project = parsed.project;
  const page = project ? pageMappingRecords(project, kind, query, offset, 25, bindingMode) : {rows: [], total: 0, offset: 0, limit: 25};
  const conflict = mappingDraftConflict(draft, text, revision);
  const record = draft?.record;
  const editingDisabled = disabled || !project || !!conflict;
  const ref = (label, resourceKind, field, predicate) => <ReferenceField label={label} project={project} kind={resourceKind} value={record[field]} disabled={editingDisabled} predicate={predicate} onChange={value => patch({[field]: value})}/>;

  function patch(values) {
    setError('');
    setDraft({...draft, record: {...record, ...values}});
  }

  function start(mode, id) {
    try {
      setDraft(mode === 'delete' ? beginMappingDeletion({text, revision, kind, id}) : beginMappingDraft({text, revision, kind, id, bindingMode}));
      setError('');
    } catch (failure) {setError(failure.message);}
  }

  function write(event) {
    event.preventDefault();
    try {
      const next = writeMappingDraft({text, revision, draft});
      onChange(next);
      setDraft(null);
      setError('');
      onFeedback(`${MAPPING_KINDS[draft.kind]} ${record.id} 已${draft.mode === 'delete' ? '删除并' : ''}写入工程编辑区，尚未保存或应用；请保存并执行服务器校验。`);
    } catch (failure) {setError(failure.message);}
  }

  return <section className="panel management-section">
    <h2>{title}</h2>
    <p>引用工程中已有的点位与通道，编辑 schema 6 配置。原值直转可使用空映射组；数值转换须选择没有输入绑定的派生目标点。写入后仍须保存、校验和应用。</p>
    <div className="management-row-actions" role="group" aria-label="映射集合">{Object.entries(MAPPING_KINDS).filter(([key]) => kinds.includes(key)).map(([key, label]) => <button key={key} className={kind === key ? 'primary-button' : 'ghost-button'} aria-pressed={kind === key} disabled={!!draft} onClick={() => {setKind(key); setQuery(''); setOffset(0); setError('');}}>{label}（{key === 'bindings' && bindingMode !== undefined ? collection(project, key).filter(item => item?.mode === bindingMode).length : collection(project, key).length}）</button>)}</div>
    {parsed.error && <p role="alert">无法使用专用编辑器：{parsed.error} 请先修正下方工程 JSON。</p>}
    <div className="management-filters"><label className="setting-field"><span>搜索 {MAPPING_KINDS[kind]}</span><input value={query} onChange={event => {setQuery(event.target.value); setOffset(0);}} placeholder="ID、名称或引用 ID"/></label>
      <div className="management-filter-actions"><button className="primary-button" disabled={editingDisabled || !!draft} onClick={() => start('create')}>新增{MAPPING_KINDS[kind]}</button><button className="ghost-button" disabled={!query} onClick={() => {setQuery(''); setOffset(0);}}>清除搜索</button></div>
    </div>
    {kind === 'bindings' ? <BindingList bindings={page.rows.map(item => ({
      id: item.id, pointId: item.pointId, channelId: item.channelId,
      pointName: collection(project, 'points').find(point => point?.id === item.pointId)?.name,
      channelName: collection(project, 'channels').find(channel => channel?.id === item.channelId)?.name,
      direction: item.mode === 0 ? 'input' : item.mode === 1 ? 'output' : String(item.mode),
      enabled: item.enabled !== false, ioa: item.address?.ioa, typeId: item.address?.typeId,
      addressLabel: item.address?.type === 'iec61850' ? `${display(item.address.domain)}/${display(item.address.valueReference)}` : item.address?.type !== 'iec104' ? display(item.address?.type) : undefined,
      record: item,
    }))} rowKey={(binding, index) => `${binding.id}-${index}`}
      columns={[{label: '原始配置', render: binding => <details><summary>查看原始配置</summary><pre>{JSON.stringify(binding.record, null, 2)}</pre></details>}]}
      actions={binding => <div className="management-row-actions"><button className="text-button" disabled={editingDisabled || !!draft || typeof binding.id !== 'string' || !binding.id.trim() || !isEditableBinding(binding.record, project)} onClick={() => start('edit', binding.id)}>编辑</button><button className="text-button" disabled={editingDisabled || !!draft || typeof binding.id !== 'string' || !binding.id.trim()} onClick={() => start('delete', binding.id)}>删除</button>{!isEditableBinding(binding.record, project) && <small>其他协议地址使用高级 JSON 编辑</small>}</div>}
      emptyText={project ? '没有符合条件的点位绑定，可以新增或清除搜索。' : '等待可编辑的 schema 6 工程。'}/>
      : <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr><th>稳定 ID</th><th>引用 / 内容</th><th>启用</th><th>地址 / 详情</th><th>操作</th></tr></thead><tbody>{page.rows.map((item, index) => <tr key={`${item.id}-${index}`}>
      <td>{display(item.id)}</td><td><RecordSummary kind={kind} record={item}/></td><td>{item.enabled === false ? '禁用' : '启用'}</td>
      <td>{kind === 'bindings' && <small>{display(item.address?.type)} · IOA {display(item.address?.ioa)} · TI {display(item.address?.typeId)}</small>}<details><summary>查看原始配置</summary><pre>{JSON.stringify(item, null, 2)}</pre></details></td>
      <td><div className="management-row-actions"><button className="text-button" disabled={editingDisabled || !!draft || typeof item.id !== 'string' || !item.id.trim() || (kind === 'bindings' && !isEditableBinding(item, project))} onClick={() => start('edit', item.id)}>编辑</button><button className="text-button" disabled={editingDisabled || !!draft || typeof item.id !== 'string' || !item.id.trim()} onClick={() => start('delete', item.id)}>删除</button>{kind === 'bindings' && !isEditableBinding(item, project) && <small>其他协议地址使用高级 JSON 编辑</small>}</div></td>
    </tr>)}</tbody></table>{!page.rows.length && <div className="table-empty">{project ? `没有符合条件的${MAPPING_KINDS[kind]}，可以新增或清除搜索。` : '等待可编辑的 schema 6 工程。'}</div>}</div>}
    <div className="management-pager"><span>匹配 {page.total} 条 · 当前 {page.total ? page.offset + 1 : 0}～{Math.min(page.offset + page.limit, page.total)} · 每页 {page.limit} 条</span><button className="ghost-button" disabled={page.offset === 0} onClick={() => setOffset(Math.max(0, page.offset - page.limit))}>上一页</button><button className="ghost-button" disabled={page.offset + page.limit >= page.total} onClick={() => setOffset(page.offset + page.limit)}>下一页</button></div>
    {draft && kinds.includes(draft.kind) && (draft.kind !== 'bindings' || bindingMode === undefined || draft.record.mode === bindingMode) && <form onSubmit={write} className="management-channel-detail">
      <h3>{draft.mode === 'delete' ? '确认删除' : draft.mode === 'edit' ? '编辑' : '新增'}{MAPPING_KINDS[draft.kind]} · {record.id || '尚未填写 ID'}</h3>
      {draft.mode === 'delete' ? <>
        <p>将从工程编辑区删除 {record.id}。此操作不会立即改变运行服务。</p>
        {Object.entries(draft.impact.cascades).map(([dependentKind, ids]) => <ImpactIds key={dependentKind} title={`同时删除关联${MAPPING_KINDS[dependentKind]}`} ids={ids}/>)}
        <ImpactIds title="保留但可能受影响的路由" ids={draft.impact.affectedRoutes}/>
        <p>{draft.kind === 'mappingGroups' ? '该组的全部转换和路由将一起删除，点位、通道与绑定保留。' : '其他记录保留。剩余路由可能失去可达点或输出绑定，保存后须重新校验。'}</p>
        <div className="management-row-actions"><label><input type="checkbox" checked={draft.confirmed} disabled={editingDisabled} onChange={event => {setDraft({...draft, confirmed: event.target.checked}); setError('');}}/> 我已核对上述删除范围和关联影响</label></div>
      </> : <>
        <div className="management-filters">
          {draft.kind !== 'bindings' && <>
          <label className="setting-field"><span>稳定 ID{draft.mode === 'edit' ? ' · 不可修改' : ''}</span><input value={record.id} readOnly={draft.mode === 'edit'} disabled={editingDisabled} onChange={event => patch({id: event.target.value})} required/></label>
          <label className="setting-field"><span>启用状态</span><select value={record.enabled ? 'true' : 'false'} disabled={editingDisabled} onChange={event => patch({enabled: event.target.value === 'true'})}><option value="true">启用</option><option value="false">禁用</option></select></label>
          </>}
          {draft.kind === 'mappingGroups' && <label className="setting-field"><span>映射组名称</span><input value={record.name} disabled={editingDisabled} onChange={event => patch({name: event.target.value})} required/></label>}
          {draft.kind === 'bindings' && <div className="management-binding-fields">
            <label className="setting-field"><span>绑定地址协议{draft.mode === 'edit' ? ' · 不可转换' : ''}</span><select value={record.address.type} disabled={editingDisabled || draft.mode === 'edit'} onChange={event => {setDraft(changeBindingProtocol(draft, event.target.value)); setError('');}}><option value="iec104">IEC104</option><option value="iec61850">IEC61850 MMS</option></select><small>切换新增绑定的协议会清空所选通道与地址；已有绑定保持原地址协议。</small></label>
            {record.address.type === 'iec61850' ? <Iec61850BindingFields directionReadOnly={bindingMode !== undefined} record={record} disabled={editingDisabled} editing={draft.mode === 'edit'} onChange={next => patch(next)}
              pointField={ref('点位', 'points', 'pointId')} channelField={ref('MMS 通道', 'channels', 'channelId', channel => channel.enabled !== false && channel.protocol === 1 && channelAcceptsBinding(channel, record.mode))}
              channel={collection(project, 'channels').find(channel => channel?.id === record.channelId)}
              catalog={catalogs?.[collection(project, 'channels').find(channel => channel?.id === record.channelId)?.config?.scdResourceId]}/>
              : <Iec104BindingFields
            value={{id: record.id, pointId: record.pointId, channelId: record.channelId,
              direction: record.mode === 0 ? 'input' : record.mode === 1 ? 'output' : String(record.mode),
              enabled: record.enabled, ioa: record.address.ioa, typeId: record.address.typeId}}
            onChange={binding => patch({id: binding.id, pointId: binding.pointId, channelId: binding.channelId,
              mode: binding.direction === 'input' ? 0 : binding.direction === 'output' ? 1 : record.mode,
              enabled: binding.enabled, address: {...record.address, ioa: binding.ioa, typeId: binding.typeId}})}
            directionReadOnly={bindingMode !== undefined} disabled={editingDisabled} editing={draft.mode === 'edit'} identityReadOnly={{id: draft.mode === 'edit'}}
            typeIds={record.mode === 0 ? IEC104_INPUT_TYPES : IEC104_OUTPUT_TYPES} prefix="forward-binding"
            referenceFields={{point: ref('点位', 'points', 'pointId'), channel: ref('IEC104 通道', 'channels', 'channelId', channel => channel.enabled !== false && channel.protocol === 0 && channelAcceptsBinding(channel, record.mode))}}/>}
          </div>}
          {draft.kind === 'mappings' && <>
            {ref('源点位', 'points', 'sourcePointId')}{ref('派生目标点位', 'points', 'targetPointId')}{ref('映射组', 'mappingGroups', 'groupId')}
            <label className="setting-field"><span>转换操作</span><select value={record.operation} disabled={editingDisabled} onChange={event => {const operation = Number(event.target.value); patch({operation, ...([0, 4].includes(operation) ? {scale: 1, offset: 0} : {})});}}>{MAPPING_OPERATIONS.map((label, value) => <option key={value} value={value}>{label}</option>)}</select></label>
            <label className="setting-field"><span>比例 scale</span><input type="number" step="any" value={record.scale} disabled={editingDisabled || [0, 4].includes(record.operation)} onChange={event => patch({scale: numberValue(event.target.value)})} required/><small>直接复制 / 布尔取反固定为 1；偏移操作不使用比例。</small></label>
            <label className="setting-field"><span>偏移 offset</span><input type="number" step="any" value={record.offset} disabled={editingDisabled || [0, 4].includes(record.operation)} onChange={event => patch({offset: numberValue(event.target.value)})} required/><small>直接复制 / 布尔取反固定为 0；比例操作不使用偏移。</small></label>
          </>}
          {draft.kind === 'forwardRules' && <>{ref('源通道', 'channels', 'sourceChannelId')}{ref('目标通道', 'channels', 'targetChannelId')}{ref('映射组', 'mappingGroups', 'mappingGroupId')}</>}
        </div>
        {draft.kind === 'forwardRules' && <RouteStrategyForm draft={draft} disabled={editingDisabled} setDraft={next => {setError(''); setDraft(next);}}/>}
        <p>仅检查表单字段与基本引用。通道方向、重复地址、图环、冲突策略和路由可达性由服务器完整校验；禁用记录仍须遵守对应引用约束。</p>
      </>}
      {conflict && <p role="alert">{conflict}</p>}
      <div className="management-row-actions"><button className="primary-button" type="submit" disabled={editingDisabled || !!conflict || (draft.mode === 'delete' && !draft.confirmed)}>{draft.mode === 'delete' ? '确认删除并写入编辑区' : '写入工程编辑区'}</button><button className="ghost-button" type="button" onClick={() => {setDraft(null); setError(''); onFeedback('已取消映射表单，工程编辑区未因此变化。');}}>取消本次表单</button></div>
    </form>}
    {error && <p role="alert">{error}</p>}
  </section>;
}
