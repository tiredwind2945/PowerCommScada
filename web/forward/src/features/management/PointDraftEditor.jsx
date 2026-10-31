import {useMemo, useState} from 'react';
import {Iec104BindingFields} from '@powercomm/binding-ui/v1';
import {Iec61850BindingFields} from './Iec61850Fields.jsx';
import {IEC104_INPUT_TYPES} from './mappingDraft.mjs';
import {PointList} from '@powercomm/point-ui/v1';
import {POINT_KINDS, POINT_VALUE_TYPES, parsePointProject, pointValueTypes,
  devicePointChannel, beginPointDraft, pointDraftConflict, writePointDraft, pagePointRecords, pagePointRows} from './pointDraft.mjs';

const display = value => value == null || value === '' ? '—' : String(value);
const textValue = value => value == null ? '' : String(value);
const records = (project, kind) => project?.[kind] ?? [];
const state = record => record.enabled === false ? '禁用' : '启用';

function LocalPager({page, onChange, label = '记录'}) {
  return <div className="management-pager"><span>{label}共 {page.total} 条 · 当前 {page.total ? page.offset + 1 : 0}～{Math.min(page.offset + page.limit, page.total)} · 每页 {page.limit} 条</span>
    <button type="button" className="ghost-button" disabled={page.offset === 0} onClick={() => onChange(Math.max(0, page.offset - page.limit))}>上一页</button>
    <button type="button" className="ghost-button" disabled={page.offset + page.limit >= page.total} onClick={() => onChange(page.offset + page.limit)}>下一页</button>
  </div>;
}

function ImpactTable({title, rows, columns, empty}) {
  const [offset, setOffset] = useState(0);
  const page = pagePointRows(rows, offset);
  return <section className="management-channel-detail"><h4>{title}（{rows.length} 条）</h4>
    <div className="data-table-scroll"><table className="semantic-table management-table"><thead><tr>{columns.map(([key, label]) => <th key={key}>{label}</th>)}</tr></thead><tbody>{page.rows.map((row, index) => <tr key={`${row.id ?? row.record?.id}-${page.offset + index}`}>{columns.map(([key, , render]) => <td key={key}>{render ? render(row) : display(row[key])}</td>)}</tr>)}</tbody></table>{!rows.length && <div className="table-empty">{empty}</div>}</div>
    {rows.length > 25 && <LocalPager page={page} onChange={setOffset} label={title}/>}
  </section>;
}

function DeleteImpact({impact}) {
  return <>
    <p>同时删除所有引用该点的输入/输出绑定，以及把它用作源点或目标点的转换。通道、映射组和路由保留；保留的路由与下游转换可能失去可达数据源。</p>
    <ImpactTable title="将删除的点位绑定" rows={impact.bindings} empty="该点没有输入或输出绑定。" columns={[
      ['id', '绑定 ID'], ['mode', '方向', row => row.mode === 0 ? '输入' : row.mode === 1 ? '输出' : display(row.mode)],
      ['channelId', '通道 ID'], ['enabled', '启用', state], ['address', '协议地址', row => <details><summary>查看绑定配置</summary><pre>{JSON.stringify(row, null, 2)}</pre></details>],
    ]}/>
    <ImpactTable title="将删除的点值转换" rows={impact.mappings} empty="该点没有源点或目标点转换引用。" columns={[
      ['id', '转换 ID'], ['sourcePointId', '源点位'], ['targetPointId', '目标点位'], ['groupId', '映射组'], ['enabled', '启用', state],
    ]}/>
    <ImpactTable title="保留但可能受影响的路由" rows={impact.routes} empty="没有直接关联的路由；完整工程仍须服务器校验。" columns={[
      ['route', '路由 / 组', row => <>{display(row.record.id)}<small>{display(row.record.mappingGroupId)} · {state(row.record)}</small></>],
      ['channels', '源 → 目标', row => <>{display(row.record.sourceChannelId)} → {display(row.record.targetChannelId)}</>],
      ['inputs', '预计输入点', row => `${row.beforeInputCount} → ${row.afterInputCount}`],
      ['outputs', '预计可达输出绑定', row => <>{row.beforeOutputCount} → {row.afterOutputCount}{row.record.enabled !== false && (!row.afterInputCount || !row.afterOutputCount || row.newlyUnreachableMappings.length > 0) && <small>保存后需修复并重新校验</small>}</>],
      ['loss', '可达性变化', row => <>{row.lostOutputBindings.length} 个输出绑定失去来源<small>{row.newlyUnreachableMappings.length} 条保留转换失去可达源</small><details><summary>查看影响详情</summary><pre>{JSON.stringify({lostReachablePointIds: row.lostReachablePointIds, lostOutputBindings: row.lostOutputBindings, newlyUnreachableMappings: row.newlyUnreachableMappings}, null, 2)}</pre></details></>],
    ]}/>
    <p>上述为启用绑定与同组转换图的静态预览，不代表协议、端口、类型或完整运行约束校验通过。删除写入后，请保存并执行服务器校验。</p>
  </>;
}

export function PointDraftEditor({text, revision, disabled, draft, setDraft, onChange, onFeedback, fixedChannelId, catalogs}) {
  const [query, setQuery] = useState('');
  const [offset, setOffset] = useState(0);
  const [error, setError] = useState('');
  const parsed = useMemo(() => {try {return {project: parsePointProject(text), error: ''};} catch (failure) {return {project: null, error: failure.message};}}, [text]);
  const project = parsed.project;
  const page = pagePointRecords(project, query, offset, 25, fixedChannelId);
  const counts = useMemo(() => {
    const result = new Map();
    const count = (id, key) => {
      if (!result.has(id)) result.set(id, {bindings: 0, mappings: 0});
      result.get(id)[key] += 1;
    };
    for (const binding of records(project, 'bindings')) if (binding) count(binding.pointId, 'bindings');
    for (const mapping of records(project, 'mappings')) if (mapping) for (const id of new Set([mapping.sourcePointId, mapping.targetPointId])) count(id, 'mappings');
    return result;
  }, [project]);
  const conflict = pointDraftConflict(draft, text, revision);
  const blocked = disabled || !project;
  const record = draft?.record;
  const deviceChannel = devicePointChannel(project, fixedChannelId);
  const typeChanged = draft?.mode === 'edit' && (record.kind !== draft.originalType.kind || record.valueType !== draft.originalType.valueType);

  function start(mode, id) {
    try {setDraft(beginPointDraft({text, revision, mode, id, channelId: mode === 'create' ? fixedChannelId : undefined})); setError('');}
    catch (failure) {setError(failure.message);}
  }

  function patch(values) {
    setDraft({...draft, record: {...record, ...values}});
    setError('');
  }

  function write(event) {
    event.preventDefault();
    if (blocked) return;
    try {
      const next = writePointDraft({text, revision, draft});
      onChange(next); setDraft(null); setError('');
      onFeedback(draft.channelId !== undefined ? `点位 ${record.id} 与通道 ${draft.channelId} 的输入绑定已一起写入工程编辑区，尚未保存或应用；请保存并执行服务器校验。` : draft.mode === 'copy'
        ? `已从 ${draft.sourceId} 复制点定义为 ${record.id}，未复制绑定或转换；内容已写入工程编辑区，尚未保存或应用。`
        : `点位 ${record.id} 已${draft.mode === 'delete' ? '删除，并按实际点引用删除关联绑定与转换' : '写入工程编辑区'}，尚未保存或应用；请保存并执行服务器校验。`);
    } catch (failure) {setError(failure.message);}
  }

  return <section className="panel management-section">
    <h2>{fixedChannelId === undefined ? '工程总点表' : '设备点表'}</h2>
    {fixedChannelId !== undefined && <p role="status">当前通道：{fixedChannelId}。列表按已有输入／输出绑定筛选。启用的 IEC104 / MMS 采集通道可在此新增点位及输入地址；其他协议或复制点请使用工程总点表与原绑定入口。</p>}<p>维护工程中的点定义，包含状态 Boolean/Integer 与测量 Integer/Real。新增派生点无需创建输入绑定；点定义、协议地址绑定与点值转换分别编辑，保存、校验和应用后才影响服务。</p>
    {parsed.error && <p role="alert">无法使用点定义编辑器：{parsed.error} 请先修正下方工程 JSON。</p>}
    <div className="management-filters"><label className="setting-field"><span>搜索点定义</span><input value={query} onChange={event => {setQuery(event.target.value); setOffset(0);}} placeholder="点位 ID、名称、描述或单位"/></label><div className="management-filter-actions"><button type="button" className="primary-button" disabled={blocked || !!draft || (fixedChannelId !== undefined && !deviceChannel)} onClick={() => start('create')}>{fixedChannelId === undefined ? '新增点定义' : '新增设备采集点'}</button><button type="button" className="ghost-button" disabled={!query} onClick={() => {setQuery(''); setOffset(0);}}>清除点定义搜索</button></div></div>
    <PointList points={page.rows.map(point => ({...point,
      typeLabel: `${POINT_KINDS[point.kind] ?? display(point.kind)} / ${POINT_VALUE_TYPES[point.valueType] ?? display(point.valueType)}`,
    }))} rowKey={(point, index) => `${point.id}-${page.offset + index}`} showBindings={false} showHistory={false}
      emptyText={project ? '没有符合条件的点定义，可以新增或清除搜索。' : '等待可编辑的 schema 6 工程。'}
      columns={[{label: '工程引用', render: point => {
        const references = counts.get(point.id) || {bindings: 0, mappings: 0};
        return <>{references.bindings} 条绑定<small>{references.mappings} 条转换</small></>;
      }}]} actions={point => {
        const actionDisabled = blocked || !!draft || typeof point.id !== 'string' || !point.id.trim();
        return <div className="management-row-actions"><button type="button" className="text-button" disabled={actionDisabled} onClick={() => start('edit', point.id)}>编辑点定义</button><button type="button" className="text-button" disabled={actionDisabled || fixedChannelId !== undefined} onClick={() => start('copy', point.id)}>复制点定义</button><button type="button" className="text-button" disabled={actionDisabled} onClick={() => start('delete', point.id)}>删除点定义</button></div>;
      }}/>
    <LocalPager page={page} onChange={setOffset} label="匹配点定义"/>
    {draft && <form className="management-channel-detail" onSubmit={write}>
      <h3>{{create: '新增', copy: '复制', edit: '编辑', delete: '确认删除'}[draft.mode]}点定义 · {record.id || '尚未填写新 ID'}</h3>
      {draft.mode === 'delete' ? <><DeleteImpact impact={draft.impact}/><div className="management-row-actions"><label><input type="checkbox" disabled={blocked} checked={draft.confirmed} onChange={event => {setDraft({...draft, confirmed: event.target.checked}); setError('');}}/> 我已核对点位、全部绑定与转换的级联删除，以及保留路由的可达性影响</label></div></> : <>
        {draft.mode === 'copy' && <p>复制来源：{draft.sourceId}。仅复制点定义及其扩展字段，必须填写新 ID；不复制协议地址绑定或转换关系。</p>}
        <div className="management-filters">
          <label className="setting-field"><span>点位稳定 ID{draft.mode === 'edit' ? ' · 不可修改' : ''}</span><input value={textValue(record.id)} disabled={blocked} readOnly={draft.mode === 'edit'} onChange={event => patch({id: event.target.value})} required/></label>
          <label className="setting-field"><span>点位名称</span><input value={textValue(record.name)} disabled={blocked} onChange={event => patch({name: event.target.value})} required/></label>
          <label className="setting-field"><span>点位种类</span><select value={record.kind} disabled={blocked} onChange={event => {const kind = Number(event.target.value); const validTypes = pointValueTypes(kind); patch({kind, valueType: validTypes.includes(record.valueType) ? record.valueType : validTypes[0]});}}>{!POINT_KINDS[record.kind] && <option value={record.kind}>未知种类 {display(record.kind)}</option>}{POINT_KINDS.map((label, value) => <option key={value} value={value}>{label}</option>)}</select></label>
          <label className="setting-field"><span>点位值类型</span><select value={record.valueType} disabled={blocked} onChange={event => patch({valueType: Number(event.target.value)})}>{!pointValueTypes(record.kind).includes(record.valueType) && <option value={record.valueType}>当前组合不兼容 · {display(record.valueType)}</option>}{pointValueTypes(record.kind).map(value => <option key={value} value={value}>{POINT_VALUE_TYPES[value]}</option>)}</select></label>
          <label className="setting-field"><span>点位单位</span><input value={textValue(record.unit)} disabled={blocked} onChange={event => patch({unit: event.target.value})}/></label>
          <label className="setting-field"><span>点位描述</span><textarea className="management-editor management-point-description" rows={3} value={textValue(record.description)} disabled={blocked} onChange={event => patch({description: event.target.value})}/></label>
        </div>
        {draft.inputBinding && <section aria-label="新点采集输入绑定">
          <h4>采集输入地址</h4><p>通道固定为 {draft.channelId}，输入绑定引用上方新点。请填写实际地址；完整工程仍须服务器校验。</p>
          {draft.inputBinding.address.type === 'iec61850'
            ? <Iec61850BindingFields directionReadOnly record={{...draft.inputBinding, channelId: draft.channelId, pointId: record.id, mode: 0}}
                disabled={blocked} editing={false} channel={deviceChannel} catalog={catalogs?.[deviceChannel?.config?.scdResourceId]}
                onChange={inputBinding => {setDraft({...draft, inputBinding}); setError('');}}/>
            : <Iec104BindingFields prefix="device-point-binding" directionReadOnly showPoint={false}
                value={{...draft.inputBinding, channelId: draft.channelId, pointId: record.id, direction: 'input', ...draft.inputBinding.address}}
                referenceFields={{channel: <p>采集通道：{draft.channelId}</p>}} disabled={blocked} typeIds={IEC104_INPUT_TYPES}
                onChange={value => {setDraft({...draft, inputBinding: {...draft.inputBinding, id: value.id, enabled: value.enabled,
                  address: {...draft.inputBinding.address, ioa: value.ioa, typeId: value.typeId}}}); setError('');}}/>}
        </section>}
        {typeChanged && <p role="status">点位种类或值类型已变化。现有 {draft.references.bindings.length} 条输入/输出绑定与 {draft.references.mappings.length} 条源/目标转换保持原样，可能需要调整协议类型或转换操作；保存后须重新执行服务器校验。</p>}
      </>}
      {conflict && <p role="alert">{conflict}</p>}
      <div className="management-row-actions"><button type="submit" className="primary-button" disabled={blocked || !!conflict || (draft.mode === 'delete' && !draft.confirmed)}>{draft.mode === 'delete' ? '确认删除点位并写入编辑区' : draft.inputBinding ? '写入点位与输入绑定到工程编辑区' : '写入点定义到工程编辑区'}</button><button type="button" className="ghost-button" onClick={() => {setDraft(null); setError(''); onFeedback('已取消点定义表单，工程编辑区未因此变化。');}}>取消点定义表单</button></div>
    </form>}
    {error && <p role="alert">{error}</p>}
  </section>;
}
