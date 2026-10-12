import React, {useEffect, useMemo, useRef, useState} from 'react';
import {Badge, Dialog, EmptyState, Field, Icon} from './components.jsx';
import {POINT_TYPES, createId, createPoint, createTarget, mappingPreview, pointTargets, reviewNumber, reviewHostValid} from './review-model.mjs';

const numberValue = value => value === '' ? '' : Number(value);
const numericError = (value, minimum, maximum, label) => value === '' || value === null || value === undefined
  || !Number.isInteger(reviewNumber(value)) || reviewNumber(value) < minimum || reviewNumber(value) > maximum
  ? `${label}应为 ${minimum}～${maximum} 的整数。` : '';
const pointTypeName = point => POINT_TYPES.find(type => type.id === point.type)?.name || `已有类型：${point.type}`;
const pointLabel = (project, point) => `${point.name || '未命名点'} · ${project.devices.find(device => device.id === point.deviceId)?.name || '设备已不存在'} / ${point.address}`;
const addressError = value => numericError(value, 0, 16777215, '点地址');

function DeviceOptions({project, value, allowAll = false}) {
  return <>
    <option value="">{allowAll ? '全部采集设备' : '请选择采集设备'}</option>
    {value && !project.devices.some(device => device.id === value) && <option value={value}>原设备引用已不存在</option>}
    {project.devices.map(device => <option key={device.id} value={device.id}>{device.name || '未命名设备'}</option>)}
  </>;
}
function TypeOptions({value}) {
  return <>
    {!POINT_TYPES.some(type => type.id === value) && <option value={value}>已有类型：{value}</option>}
    {POINT_TYPES.map(type => <option key={type.id} value={type.id}>{type.name}</option>)}
  </>;
}
function pointTypePatch(type) {
  const semantic = POINT_TYPES.find(item => item.id === type);
  const exampleValue = {measurement: 0, single: '正常', double: '合位', counter: '0'}[type];
  return semantic ? {type, valueKind: semantic.kind, typeId: semantic.typeId, exampleValue} : {};
}
function pointErrors(project, point, creating = false) {
  if (!point.name?.trim()) return '请填写点名称。';
  if (!project.devices.some(device => device.id === point.deviceId)) return '请选择采集设备。';
  const invalidAddress = addressError(point.address);
  if (invalidAddress) return invalidAddress;
  if (!POINT_TYPES.some(type => type.id === point.type)) return '请选择支持的点类型。';
  if (project.points.some(other => (creating || other.id !== point.id) && other.deviceId === point.deviceId && Number(other.address) === Number(point.address)))
    return '该设备已有相同采集地址的点，请使用其他地址。';
  return '';
}
function nextPointAddress(project, deviceId) {
  const addresses = new Set(project.points.filter(point => point.deviceId === deviceId).map(point => Number(point.address)));
  let candidate = 1;
  while (addresses.has(candidate) && candidate < 16777215) candidate += 1;
  return candidate;
}

export function PointsView({project, deviceFilter = '', onDeviceFilter, onChange, notify, issue,
  embedded = false, fixedDeviceId = '', onOpenDevice, selectedPointId}) {
  const [search, setSearch] = useState('');
  const [selectedId, setSelectedId] = useState(selectedPointId || project.points.find(point => !embedded || point.deviceId === fixedDeviceId)?.id || '');
  const [editingId, setEditingId] = useState('');
  const [advanced, setAdvanced] = useState(false);
  const [adding, setAdding] = useState(null);
  const [addError, setAddError] = useState('');
  const fixedDevice = project.devices.find(device => device.id === fixedDeviceId);
  const scopedPoints = useMemo(() => embedded ? project.points.filter(point => point.deviceId === fixedDeviceId) : project.points,
    [project.points, embedded, fixedDeviceId]);
  const visible = useMemo(() => {
    const needle = search.trim().toLocaleLowerCase();
    return scopedPoints.filter(point => (embedded || !deviceFilter || point.deviceId === deviceFilter)
      && (!needle || [point.name, point.address, point.unit, pointTypeName(point),
        project.devices.find(device => device.id === point.deviceId)?.name].join(' ').toLocaleLowerCase().includes(needle)));
  }, [scopedPoints, project.devices, embedded, deviceFilter, search]);
  const selected = embedded ? scopedPoints.find(point => point.id === editingId) || null
    : visible.find(point => point.id === selectedId) || visible[0] || null;
  useEffect(() => {
    // Switching device closes the previous editor, even if that device is later
    // selected again; explicit point navigation below may open the new editor.
    setEditingId(''); setAdding(null); setSearch(''); setAddError(''); setAdvanced(false);
  }, [embedded, fixedDeviceId]);
  useEffect(() => {
    if (issue?.view !== 'points' || !issue.id) return;
    const point = project.points.find(item => item.id === issue.id);
    if (!point || (embedded && point.deviceId !== fixedDeviceId)) return;
    setSelectedId(point.id); setSearch('');
    if (embedded) setEditingId(point.id);
    else onDeviceFilter?.(point.deviceId);
    if (issue.advanced) setAdvanced(true);
  }, [issue, embedded, fixedDeviceId]);
  useEffect(() => {
    if (!selectedPointId) return;
    const point = project.points.find(item => item.id === selectedPointId);
    if (!point || (embedded && point.deviceId !== fixedDeviceId)) return;
    setSelectedId(point.id); setSearch('');
    if (embedded) setEditingId(point.id);
    else onDeviceFilter?.(point.deviceId);
  }, [selectedPointId, embedded, fixedDeviceId]);
  const openPoint = point => {
    setSelectedId(point.id);
    if (embedded) setEditingId(point.id);
  };
  const update = patch => selected && onChange(previous => ({...previous,
    points: previous.points.map(point => point.id === selected.id && (!embedded || point.deviceId === fixedDeviceId)
      ? {...point, ...patch, ...(embedded ? {deviceId: fixedDeviceId} : {})} : point)}));
  const remove = () => {
    if (!selected) return;
    const references = pointTargets(project, selected.id);
    if (references.length) {
      notify(`“${selected.name || '未命名点'}”已用于${references.map(target => `“${target.name || '未命名转发'}”`).join('、')}。请先移除这些去向中的点映射。`, 'warning');
      return;
    }
    onChange(previous => pointTargets(previous, selected.id).length ? previous : {...previous, points: previous.points.filter(point => point.id !== selected.id)});
    if (embedded) setEditingId('');
    notify('点已从评审草稿删除。', 'success');
  };
  const startAdding = () => {
    const deviceId = embedded ? fixedDeviceId : deviceFilter || project.devices[0]?.id || '';
    if (embedded && !fixedDevice) { notify('请先选择有效的采集设备。', 'warning'); return; }
    setAdding({...createPoint(deviceId), address: nextPointAddress(project, deviceId)}); setAddError('');
  };
  const add = event => {
    event.preventDefault();
    const candidate = {...adding, ...(embedded ? {deviceId: fixedDeviceId} : {})};
    const error = pointErrors(project, candidate, true);
    if (error) { setAddError(error); return; }
    const point = {...candidate, name: candidate.name.trim()};
    onChange(previous => ({...previous, points: [...previous.points, point]}));
    if (!embedded) onDeviceFilter?.(point.deviceId);
    setSearch(''); setSelectedId(point.id); setAdding(null);
    notify('点已添加到评审草稿，运行配置未改变。', 'success');
  };
  const references = selected ? pointTargets(project, selected.id) : [];
  const pointEditor = selected ? <>
    {!embedded && <div className="eg-editor-heading"><div><p className="eg-eyebrow">点详情</p><h2>{selected.name || '未命名点'}</h2></div>
      <button className="eg-icon-button danger" type="button" aria-label="删除选中的点" title="删除点" onClick={remove}><Icon name="trash"/></button></div>}
    <Badge tone={selected.enabled ? 'success' : 'neutral'}>{selected.enabled ? '草稿启用' : '草稿停用'}</Badge>
    {issue?.view === 'points' && issue.id === selected.id && <p className="eg-inline-alert">{issue.message}</p>}
    <div className="eg-form-grid">
      <Field label="点名称" error={!selected.name?.trim() ? '请填写点名称。' : ''}><input value={selected.name || ''} maxLength={128} onChange={event => update({name: event.target.value})}/></Field>
      <Field label="采集设备">{embedded ? <input value={fixedDevice?.name || '采集设备已不存在'} readOnly/>
        : <select value={selected.deviceId} onChange={event => { update({deviceId: event.target.value}); onDeviceFilter?.(event.target.value); }}><DeviceOptions project={project} value={selected.deviceId}/></select>}</Field>
      <Field label="点类型" hint="按设备点表选择，不同类型分别处理。"><select value={selected.type} onChange={event => update(pointTypePatch(event.target.value))}><TypeOptions value={selected.type}/></select></Field>
      <Field label="采集地址（IOA）" error={addressError(selected.address)}><input type="number" min="0" max="16777215" step="1" value={selected.address} onChange={event => update({address: numberValue(event.target.value)})}/></Field>
      <Field label="单位"><input value={selected.unit || ''} maxLength={32} placeholder="例如 V、A、kW" onChange={event => update({unit: event.target.value})}/></Field>
    </div>
    {!embedded && onOpenDevice && <button className="eg-button" type="button" disabled={!project.devices.some(device => device.id === selected.deviceId)} onClick={() => onOpenDevice(selected.deviceId)}><Icon name="devices"/>打开采集设备</button>}
    <label className="eg-toggle"><input type="checkbox" checked={Boolean(selected.enabled)} onChange={event => update({enabled: event.target.checked})}/><span>在草稿中启用此点</span></label>
    <div className="eg-reference-box"><h3>转发使用</h3>{references.length ? <p>{references.map(target => target.name || '未命名转发').join('、')}</p> : <p>此点还没有转发映射。</p>}</div>
    <details className="eg-advanced" open={advanced} onToggle={event => setAdvanced(event.currentTarget.open)}>
      <summary><Icon name="gear"/>高级设置<Icon name="down"/></summary>
      <div className="eg-advanced-body"><Field label="稳定逻辑点 ID" hint="内部引用使用此 ID，编辑名称或地址不会改变它。"><input className="eg-mono" value={selected.id} readOnly/></Field>
        <div className="eg-form-grid"><Field label="值语义"><input value={selected.valueKind || ''} readOnly/></Field><Field label="IEC104 类型标识"><input value={selected.typeId ?? ''} readOnly/></Field></div>
        <label className="eg-toggle"><input type="checkbox" checked={Boolean(selected.historyEnabled)} onChange={event => update({historyEnabled: event.target.checked})}/><span>评审草稿中的历史记录意向</span></label>
        <Field label="备注"><textarea rows="3" value={selected.note || ''} maxLength={500} onChange={event => update({note: event.target.value})}/></Field>
      </div>
    </details>
  </> : <EmptyState title="选择一个点">从左侧点表选择要查看或编辑的点。</EmptyState>;
  const pointSearch = <label className="eg-search"><Icon name="search"/><input aria-label={embedded ? '搜索本设备点表' : '搜索点表'} value={search} onChange={event => setSearch(event.target.value)} placeholder="搜索名称、地址或单位"/></label>;
  const addPointButton = <button className="eg-button primary" type="button" disabled={embedded && !fixedDevice} onClick={startAdding}><Icon name="plus"/>添加点</button>;
  return <div className={embedded ? 'eg-device-points eg-config-data' : 'eg-workspace split'}>
    <section className="eg-list-pane">
      <div className="eg-pane-heading"><div><h2>{embedded ? '本设备点表' : '工程总点表'}</h2><p>{embedded ? `${fixedDevice?.name || '未选择采集设备'} · ${scopedPoints.length} 个点` : `${project.points.length} 个逻辑点 · 复用于采集与转发`}</p></div>
        {embedded ? <div className="eg-toolbar eg-point-toolbar eg-data-toolbar">{pointSearch}{addPointButton}</div> : addPointButton}</div>
      {!embedded && <div className="eg-toolbar">
        <select aria-label="按采集设备筛选点表" value={deviceFilter} onChange={event => onDeviceFilter?.(event.target.value)}><DeviceOptions project={project} value={deviceFilter} allowAll/></select>
        {pointSearch}
      </div>}
      {visible.length ? <div className="eg-table-wrap"><table className="eg-data-table">
        <thead><tr><th>点名称</th><th>类型</th><th>采集地址</th><th>单位</th><th>草稿启用</th>{embedded && <th>操作</th>}</tr></thead>
        <tbody>{visible.map(point => <tr key={point.id} className={(selected?.id || selectedId) === point.id ? 'selected' : ''} onClick={() => setSelectedId(point.id)}>
          <td><button className="eg-row-link" type="button" onClick={() => openPoint(point)}>{point.name || '未命名点'}</button>{!embedded && <small className="eg-table-subtext">{project.devices.find(device => device.id === point.deviceId)?.name || '设备已不存在'}</small>}</td>
          <td>{pointTypeName(point)}</td><td className="eg-mono">{point.address}</td><td>{point.unit || '—'}</td>
          <td><input type="checkbox" aria-label={`${point.name || '未命名点'}草稿启用`} checked={Boolean(point.enabled)} onClick={event => event.stopPropagation()}
            onChange={event => { const enabled = event.target.checked; onChange(previous => ({...previous, points: previous.points.map(item => item.id === point.id ? {...item, enabled} : item)})); }}/></td>
          {embedded && <td><button className="eg-button" type="button" aria-label={`编辑${point.name || '未命名点'}`} onClick={() => openPoint(point)}><Icon name="gear"/>编辑</button></td>}
        </tr>)}</tbody>
      </table></div> : <EmptyState title={scopedPoints.length ? '没有匹配的点' : embedded ? '此设备还没有点' : '还没有点'}>{scopedPoints.length ? embedded ? '调整本设备点表的搜索条件。' : '调整设备筛选或搜索条件。' : embedded ? '点击“添加点”，填写此设备要采集的点。' : '先选择采集设备，再添加要采集的点。'}</EmptyState>}
      <p className="eg-pane-footnote">同一设备内，每个点的采集地址不能重复。</p>
    </section>
    {!embedded && <aside className="eg-editor">{pointEditor}</aside>}
    {embedded && selected && <Dialog title={`编辑点 · ${selected.name || '未命名点'}`} onClose={() => setEditingId('')} footer={<><button className="eg-button danger" type="button" onClick={remove}><Icon name="trash"/>删除点</button><button className="eg-button primary" type="button" onClick={() => setEditingId('')}>完成</button></>}><div className="eg-point-edit-dialog">{pointEditor}</div></Dialog>}
    {adding && <Dialog title={embedded ? `添加点 · ${fixedDevice?.name || '本设备'}` : '添加点'} onClose={() => setAdding(null)} footer={<><button className="eg-button" type="button" onClick={() => setAdding(null)}>取消</button><button className="eg-button primary" type="submit" form="eg-add-point">添加到草稿</button></>}>
      <form id="eg-add-point" onSubmit={add} noValidate><div className="eg-form-grid">
        <Field label="点名称"><input autoFocus value={adding.name} maxLength={128} onChange={event => setAdding({...adding, name: event.target.value})} placeholder="例如 母线电压"/></Field>
        <Field label="采集设备">{embedded ? <input value={fixedDevice?.name || '采集设备已不存在'} readOnly/>
          : <select value={adding.deviceId} onChange={event => { const deviceId = event.target.value; setAdding({...adding, deviceId, address: nextPointAddress(project, deviceId)}); }}><DeviceOptions project={project} value={adding.deviceId}/></select>}</Field>
        <Field label="点类型"><select value={adding.type} onChange={event => setAdding({...adding, ...pointTypePatch(event.target.value)})}><TypeOptions value={adding.type}/></select></Field>
        <Field label="采集地址（IOA）"><input type="number" min="0" max="16777215" step="1" value={adding.address} onChange={event => setAdding({...adding, address: numberValue(event.target.value)})}/></Field>
        <Field label="单位"><input value={adding.unit} maxLength={32} onChange={event => setAdding({...adding, unit: event.target.value})} placeholder="可留空"/></Field>
      </div>{addError && <p className="eg-inline-alert" role="alert">{addError}</p>}
      {!project.devices.length && <p className="eg-inline-alert">请先在“采集设备”中添加设备。</p>}
      <p className="eg-editor-note">添加后可配置转发。</p></form>
    </Dialog>}
  </div>;
}

function targetErrors(target) {
  if (!target.name?.trim()) return '请填写转发名称。';
  if (!reviewHostValid(target.listenHost)) return '请填写本机 IP 或主机名；端口请单独填写。';
  return numericError(target.port, 1, 65535, '监听端口') || numericError(target.commonAddress, 1, 65535, '公共地址');
}
const scalingInvalid = (project, mapping) => {
  const point = project.points.find(item => item.id === mapping.pointId);
  if (mapping.scale === '' || mapping.offset === '' || !Number.isFinite(reviewNumber(mapping.scale)) || !Number.isFinite(reviewNumber(mapping.offset))) return true;
  return point && point.valueKind !== 'float64' && (reviewNumber(mapping.scale) !== 1 || reviewNumber(mapping.offset) !== 0);
};
const matchesTarget = (target, search, enabledFilter) => (!search
  || `${target.name} ${target.listenHost} ${target.port} ${target.protocol}`.toLowerCase().includes(search))
  && (enabledFilter === 'all' || Boolean(target.enabled) === (enabledFilter === 'enabled'));

export function ForwardingView({project, deviceFilter, onDeviceFilter, onChange, notify, issue}) {
  const advancedRef = useRef(null);
  const [revealMapping, setRevealMapping] = useState(false);
  const [targetSearch, setTargetSearch] = useState('');
  const [targetEnabledFilter, setTargetEnabledFilter] = useState('all');
  const [selectedId, setSelectedId] = useState(project.targets[0]?.id || '');
  const [selectedMappingId, setSelectedMappingId] = useState('');
  const [advanced, setAdvanced] = useState(false);
  const [adding, setAdding] = useState(null);
  const [addError, setAddError] = useState('');
  const [mapping, setMapping] = useState(null);
  const [mappingError, setMappingError] = useState('');
  const [previewId, setPreviewId] = useState('');
  const [removeId, setRemoveId] = useState('');
  // Source-device filtering applies only to mappings, never to destinations.
  const visibleTargets = useMemo(() => project.targets.filter(target =>
    matchesTarget(target, targetSearch.trim().toLowerCase(), targetEnabledFilter)),
  [project.targets, targetSearch, targetEnabledFilter]);
  const selected = visibleTargets.find(target => target.id === selectedId) || visibleTargets[0] || null;
  const preview = project.targets.find(target => target.id === previewId);
  const removing = project.targets.find(target => target.id === removeId);
  const advancedMapping = selected?.mappings.find(item => item.id === selectedMappingId) || selected?.mappings[0];
  const advancedPoint = advancedMapping && project.points.find(point => point.id === advancedMapping.pointId);
  const visibleMappings = selected?.mappings.filter(item => !deviceFilter || project.points.find(point => point.id === item.pointId)?.deviceId === deviceFilter) || [];
  const sourcePoints = project.points.filter(point => !deviceFilter || point.deviceId === deviceFilter);
  useEffect(() => {
    if (issue?.view !== 'forwarding' || !issue.id) return;
    const target = project.targets.find(item => item.id === issue.id);
    if (target) {
      setTargetSearch(''); setTargetEnabledFilter('all'); setMapping(null); setMappingError('');
      setSelectedId(target.id); onDeviceFilter('');
      if (issue.advanced) setSelectedMappingId(target.mappings.find(item => scalingInvalid(project, item))?.id || target.mappings[0]?.id || '');
    }
    if (issue.advanced) {setAdvanced(true); setRevealMapping(true);}
  }, [issue]);
  useEffect(() => {
    if (revealMapping && advanced) {
      advancedRef.current?.scrollIntoView({behavior: 'smooth', block: 'start'});
      setRevealMapping(false);
    }
  }, [revealMapping, advanced]);
  const selectTarget = id => {
    setSelectedId(id);
    if (selected?.id !== id) {
      setSelectedMappingId(''); setAdvanced(false); setRevealMapping(false); setMapping(null); setMappingError('');
    }
  };
  const changeTargetFilters = (search, enabledFilter) => {
    setTargetSearch(search); setTargetEnabledFilter(enabledFilter);
    const matches = project.targets.filter(target => matchesTarget(target, search.trim().toLowerCase(), enabledFilter));
    if (!matches.some(target => target.id === selected?.id)) selectTarget(matches[0]?.id || '');
  };
  const update = patch => {
    if (!selected) return;
    if (!matchesTarget({...selected, ...patch}, targetSearch.trim().toLowerCase(), targetEnabledFilter)) {
      setTargetSearch(''); setTargetEnabledFilter('all');
    }
    setSelectedId(selected.id);
    onChange(previous => ({...previous,
      targets: previous.targets.map(target => target.id === selected.id ? {...target, ...patch} : target)}));
  };
  const updateMapping = (mappingId, patch) => selected && onChange(previous => ({...previous,
    targets: previous.targets.map(target => target.id === selected.id ? {...target, mappings: target.mappings.map(item => item.id === mappingId ? {...item, ...patch} : item)} : target)}));
  const startAdding = () => {
    const candidate = createTarget();
    const ports = new Set(project.targets.map(target => Number(target.port)));
    while (ports.has(candidate.port) && candidate.port < 65535) candidate.port += 1;
    setAdding(candidate); setAddError('');
  };
  const add = event => {
    event.preventDefault(); const error = targetErrors(adding);
    if (error) { setAddError(error); return; }
    const target = {...adding, name: adding.name.trim()};
    onChange(previous => ({...previous, targets: [...previous.targets, target]}));
    setTargetSearch(''); setTargetEnabledFilter('all'); selectTarget(target.id); setAdding(null);
    notify('转发去向已添加到评审草稿。', 'success');
  };
  const startMapping = () => {
    if (!selected) return;
    let targetAddress = 1;
    const used = new Set(selected.mappings.map(item => Number(item.targetAddress)));
    while (used.has(targetAddress) && targetAddress < 16777215) targetAddress += 1;
    setMapping({id: createId('mapping'), pointId: sourcePoints[0]?.id || '', targetAddress, scale: 1, offset: 0}); setMappingError('');
  };
  const addMapping = event => {
    event.preventDefault();
    if (!project.points.some(point => point.id === mapping.pointId)) { setMappingError('请选择已有的来源点。'); return; }
    const error = addressError(mapping.targetAddress);
    if (error) { setMappingError(error); return; }
    if (selected.mappings.some(item => Number(item.targetAddress) === Number(mapping.targetAddress))) { setMappingError('此去向已有相同的转发地址，请使用其他地址。'); return; }
    onChange(previous => ({...previous, targets: previous.targets.map(target => target.id === selected.id ? {...target, mappings: [...target.mappings, mapping]} : target)}));
    setSelectedMappingId(mapping.id); setMapping(null); notify('已添加转发映射，采集点保持不变。', 'success');
  };
  const removeMapping = mappingId => {
    if (!selected) return;
    onChange(previous => ({...previous, targets: previous.targets.map(target => target.id === selected.id ? {...target, mappings: target.mappings.filter(item => item.id !== mappingId)} : target)}));
    notify('转发映射已从评审草稿移除，来源点保留。', 'success');
  };
  const advancedSettings = selected && <details ref={advancedRef} className="eg-advanced" open={advanced} onToggle={event => setAdvanced(event.currentTarget.open)}><summary><Icon name="gear"/>高级设置<Icon name="down"/></summary><div className="eg-advanced-body">
          {issue?.view === 'forwarding' && issue.id === selected.id && issue.advanced && <p className="eg-inline-error" role="alert">{issue.message}</p>}
          <Field label="去向稳定 ID"><input className="eg-mono" value={selected.id} readOnly/></Field>
          <div className="eg-form-grid"><Field label="发送策略"><select value={selected.policy} onChange={event => update({policy: event.target.value})}>{!['change', 'periodic', 'changeOrPeriodic'].includes(selected.policy) && <option value={selected.policy}>已有策略：{selected.policy}</option>}<option value="change">值或质量变化时</option><option value="periodic">周期发送</option><option value="changeOrPeriodic">变化或周期发送</option></select></Field>
            <Field label="周期（秒）" hint="评审参数，不代表已经启动调度。" error={selected.policy !== 'change' ? numericError(selected.periodSeconds, 1, 86400, '周期') : ''}><input type="number" min="1" max="86400" step="1" disabled={selected.policy === 'change'} value={selected.periodSeconds} onChange={event => update({periodSeconds: numberValue(event.target.value)})}/></Field></div>
          {selected.mappings.length > 0 && <><Field label="要编辑的映射"><select value={advancedMapping?.id || ''} onChange={event => setSelectedMappingId(event.target.value)}>{selected.mappings.map(item => <option key={item.id} value={item.id}>{project.points.find(point => point.id === item.pointId)?.name || '来源点已不存在'} → {item.targetAddress}</option>)}</select></Field>
            <div className="eg-form-grid"><Field label="比例" error={scalingInvalid(project, advancedMapping) ? '请使用有限数值；状态和累计量只能保持比例 1、偏移 0。' : ''}><input type="number" step="any" disabled={advancedPoint?.valueKind !== 'float64'} value={advancedMapping.scale} onChange={event => updateMapping(advancedMapping.id, {scale: numberValue(event.target.value)})}/></Field>
              <Field label="偏移"><input type="number" step="any" disabled={advancedPoint?.valueKind !== 'float64'} value={advancedMapping.offset} onChange={event => updateMapping(advancedMapping.id, {offset: numberValue(event.target.value)})}/></Field></div>
            {advancedPoint?.valueKind !== 'float64' && <p className="eg-editor-note">此点保留{advancedPoint ? pointTypeName(advancedPoint) : '原始'}语义，不按普通数值缩放。<button className="eg-text-button" type="button" onClick={() => updateMapping(advancedMapping.id, {scale: 1, offset: 0})}>恢复比例 1 / 偏移 0</button></p>}
            <Field label="映射稳定 ID"><input className="eg-mono" value={advancedMapping.id} readOnly/></Field></>}
        </div></details>;
  return <div className="eg-forwarding-workspace eg-config-workspace">
    <section className="eg-forwarding-targets eg-config-list" aria-label="转发去向列表">
      <div className="eg-config-list-heading"><h2>转发去向</h2><span>{project.targets.length} 个</span></div>
      <div className="eg-toolbar eg-config-list-toolbar">
        <label className="eg-search"><Icon name="search"/><input type="search" value={targetSearch}
          onChange={event => changeTargetFilters(event.target.value, targetEnabledFilter)}
          placeholder="搜索去向或监听地址" aria-label="搜索转发去向"/></label>
        <div className="eg-toolbar-group">
          <select className="eg-filter-select" value={targetEnabledFilter}
            onChange={event => changeTargetFilters(targetSearch, event.target.value)} aria-label="筛选转发草稿启用状态">
            <option value="all">全部去向</option><option value="enabled">草稿启用</option><option value="disabled">草稿停用</option>
          </select>
          <button className="eg-button eg-button-primary" type="button" onClick={startAdding}><Icon name="plus"/>添加去向</button>
        </div>
      </div>
      <div className="eg-config-object-list">
        {visibleTargets.map(target => <button key={target.id}
          className={`eg-config-object-card ${selected?.id === target.id ? 'is-selected' : ''}`}
          type="button" onClick={() => selectTarget(target.id)} aria-current={selected?.id === target.id ? 'true' : undefined}>
          <span className="eg-config-object-heading"><strong>{target.name || '未命名转发'}</strong><Badge tone={target.enabled ? 'blue' : 'neutral'}>{target.enabled ? '草稿启用' : '草稿停用'}</Badge></span>
          <span className="eg-config-object-copy"><span>{target.protocol}</span><span className="eg-mono">{reviewHostValid(target.listenHost)
            ? `${target.listenHost.includes(':') ? `[${target.listenHost}]` : target.listenHost}:${target.port === '' ? '—' : target.port}`
            : target.listenHost ? '地址待修正' : '地址未填写'}</span></span>
          <span className="eg-config-object-footer"><span>{target.mappings.length} 个点映射</span><Icon name="chevron" size={16}/></span>
        </button>)}
        {!visibleTargets.length && <EmptyState title={project.targets.length ? '没有匹配的转发去向' : '暂无转发去向'}>
          {project.targets.length ? '调整名称、地址或草稿状态筛选。' : '添加去向后，选择已有点表建立映射。'}
        </EmptyState>}
      </div>
      {visibleTargets.length !== project.targets.length && <p className="eg-form-hint">当前显示 {visibleTargets.length} 个</p>}
      <p className="eg-form-hint">草稿状态不代表现场连接状态</p>
    </section>
    <div className="eg-config-workbench">
      {selected ? <>
        <section className="eg-forward-settings eg-config-settings" aria-label="转发连接">
          <div className="eg-editor-heading eg-connection-heading">
            <h2>转发连接</h2>
            <div className="eg-connection-tools">
              <label className="eg-connection-enabled"><input type="checkbox" checked={Boolean(selected.enabled)} onChange={event => update({enabled: event.target.checked})}/><span>草稿启用</span></label>
              <button className="eg-icon-button" type="button" title="删除转发去向" aria-label="删除选中的转发去向" onClick={() => setRemoveId(selected.id)}><Icon name="trash"/></button>
            </div>
          </div>
          {issue?.view === 'forwarding' && issue.id === selected.id && !issue.advanced && <p className="eg-inline-error" role="alert">{issue.message}</p>}
          <div className="eg-form-grid eg-config-basics">
            <Field label="转发名称" error={!selected.name?.trim() ? '请填写名称。' : ''}><input value={selected.name || ''} maxLength={128} onChange={event => update({name: event.target.value})}/></Field>
            <Field label="转发协议"><select value={selected.protocol} onChange={event => update({protocol: event.target.value})}>{selected.protocol !== 'IEC104 Server' && <option value={selected.protocol}>已有协议：{selected.protocol}</option>}<option value="IEC104 Server">IEC104 Server</option></select></Field>
            <Field label="本机监听地址" error={!reviewHostValid(selected.listenHost) ? '请填写本机 IP 或主机名；端口请单独填写。' : ''}><input value={selected.listenHost} maxLength={255} onChange={event => update({listenHost: event.target.value})}/></Field>
            <Field label="监听端口" error={numericError(selected.port, 1, 65535, '端口')}><input type="number" min="1" max="65535" step="1" value={selected.port} onChange={event => update({port: numberValue(event.target.value)})}/></Field>
            <Field label="公共地址" error={numericError(selected.commonAddress, 1, 65535, '公共地址')}><input type="number" min="1" max="65535" step="1" value={selected.commonAddress} onChange={event => update({commonAddress: numberValue(event.target.value)})}/></Field>
          </div>
          <div className="eg-connection-options">
            {advancedSettings}
            <p className="eg-connection-footer eg-connection-note">本机监听，供上级系统连接；0.0.0.0 表示全部网卡。</p>
          </div>
        </section>
        <section className="eg-list-pane eg-config-data eg-forward-mappings" aria-label="转发点映射">
          <div className="eg-pane-heading"><div><h2>点映射</h2><p>{selected.name || '未命名转发'} · {deviceFilter ? `${visibleMappings.length} / ${selected.mappings.length}` : selected.mappings.length} 条</p></div>
            <div className="eg-toolbar eg-data-toolbar eg-mapping-toolbar">
              <select className="eg-filter-select" aria-label="按来源设备筛选转发" value={deviceFilter} onChange={event => onDeviceFilter(event.target.value)}><DeviceOptions project={project} value={deviceFilter} allowAll/></select>
              <div className="eg-toolbar-group">
                <button className="eg-button eg-button-secondary" type="button" onClick={() => setPreviewId(selected.id)}><Icon name="search"/>映射预览</button>
                <button className="eg-button eg-button-primary" type="button" onClick={startMapping}><Icon name="plus"/>添加映射</button>
              </div>
            </div>
          </div>
        {visibleMappings.length ? <div className="eg-table-wrap"><table className="eg-data-table eg-mapping-table"><thead><tr><th>来源点</th><th>类型</th><th>转发地址（IOA）</th><th aria-label="操作"/></tr></thead><tbody>
          {visibleMappings.map(item => { const source = project.points.find(point => point.id === item.pointId); return <tr key={item.id} className={advancedMapping?.id === item.id ? 'selected' : ''}>
            <td><button className="eg-row-link" type="button" onClick={() => { setSelectedMappingId(item.id); setAdvanced(true); setRevealMapping(true); }}>{source?.name || '来源点已不存在'}</button><small className="eg-table-subtext">{source ? project.devices.find(device => device.id === source.deviceId)?.name || '设备已不存在' : '请删除此映射，重新选择来源点'}</small></td>
            <td>{source ? pointTypeName(source) : '—'}</td><td><input className="eg-table-number" aria-label={`${source?.name || '来源点'}转发地址`} type="number" min="0" max="16777215" step="1" value={item.targetAddress} onChange={event => updateMapping(item.id, {targetAddress: numberValue(event.target.value)})}/>{addressError(item.targetAddress) && <small className="eg-field-error">{addressError(item.targetAddress)}</small>}</td>
            <td><button className="eg-icon-button danger" type="button" aria-label={`移除${source?.name || '缺失来源点'}的转发映射`} onClick={() => removeMapping(item.id)}><Icon name="trash"/></button></td>
          </tr>; })}
        </tbody></table></div> : <EmptyState title={selected.mappings.length && deviceFilter ? '当前设备没有点映射' : '此去向还没有点映射'}>{selected.mappings.length && deviceFilter ? '调整来源设备筛选，或添加此设备的点映射。' : '从已有点表选择来源点，并指定此去向的转发地址。'}</EmptyState>}
          <p className="eg-pane-footnote">复用已有逻辑点，来源点只采集一次。</p>
        </section>
      </> : <EmptyState title={project.targets.length ? '暂无匹配去向' : '选择一个转发去向'}>{project.targets.length ? '调整左侧筛选，或添加去向。' : '添加去向后配置连接和点映射。'}</EmptyState>}
    </div>
    {adding && <Dialog title="添加转发去向" onClose={() => setAdding(null)} footer={<><button className="eg-button" type="button" onClick={() => setAdding(null)}>取消</button><button className="eg-button primary" type="submit" form="eg-add-target">添加到草稿</button></>}>
      <form id="eg-add-target" onSubmit={add} noValidate><div className="eg-form-grid">
        <Field label="转发名称"><input autoFocus value={adding.name} maxLength={128} placeholder="例如 上级调度" onChange={event => setAdding({...adding, name: event.target.value})}/></Field>
        <Field label="协议"><input value="IEC104 Server" readOnly/></Field>
        <Field label="本机监听地址" hint="供上级系统连接本机；不是上级系统 IP。"><input value={adding.listenHost} maxLength={255} onChange={event => setAdding({...adding, listenHost: event.target.value})}/></Field>
        <Field label="监听端口"><input type="number" min="1" max="65535" step="1" value={adding.port} onChange={event => setAdding({...adding, port: numberValue(event.target.value)})}/></Field>
        <Field label="公共地址"><input type="number" min="1" max="65535" step="1" value={adding.commonAddress} onChange={event => setAdding({...adding, commonAddress: numberValue(event.target.value)})}/></Field>
      </div>{addError && <p className="eg-inline-alert" role="alert">{addError}</p>}<p className="eg-editor-note">新去向默认在草稿中停用。添加后选择已有来源点建立映射。</p></form>
    </Dialog>}
    {mapping && selected && <Dialog title="添加点映射" onClose={() => setMapping(null)} footer={<><button className="eg-button" type="button" onClick={() => setMapping(null)}>取消</button><button className="eg-button primary" type="submit" form="eg-add-mapping">添加映射</button></>}>
      <form id="eg-add-mapping" onSubmit={addMapping} noValidate><Field label="来源点" hint="复用点表中已有逻辑点，不新建采集来源。"><select value={mapping.pointId} onChange={event => setMapping({...mapping, pointId: event.target.value})}><option value="">请选择来源点</option>{sourcePoints.map(point => <option key={point.id} value={point.id}>{pointLabel(project, point)}</option>)}</select></Field>
        <Field label="转发地址（IOA）"><input type="number" min="0" max="16777215" step="1" value={mapping.targetAddress} onChange={event => setMapping({...mapping, targetAddress: numberValue(event.target.value)})}/></Field>
        {!sourcePoints.length && <p className="eg-inline-alert">当前筛选下没有来源点，请先添加点或调整设备筛选。</p>}{mappingError && <p className="eg-inline-alert" role="alert">{mappingError}</p>}
      </form>
    </Dialog>}
    {preview && <Dialog wide title={`${preview.name || '转发去向'} · 映射预览`} onClose={() => setPreviewId('')} footer={<button className="eg-button" type="button" onClick={() => setPreviewId('')}>关闭预览</button>}>
      <p className="eg-preview-note"><Icon name="info"/>使用草稿中的示例值检查映射，不读取现场值、不试发。</p>
      {preview.mappings.length ? <div className="eg-table-wrap"><table className="eg-data-table"><thead><tr><th>来源设备</th><th>逻辑点</th><th>转发地址</th><th>示例映射值</th></tr></thead><tbody>{preview.mappings.map(item => {
        const point = project.points.find(source => source.id === item.pointId); const value = mappingPreview(project, item);
        return <tr key={item.id}><td>{point ? project.devices.find(device => device.id === point.deviceId)?.name || '设备已不存在' : '—'}</td><td>{point?.name || '来源点已不存在'}</td><td className="eg-mono">{preview.commonAddress} / {item.targetAddress}</td><td><Badge tone={value.valid ? 'neutral' : 'warning'}>{value.valid ? value.text : '映射参数需要修正'}</Badge>{point?.unit && value.valid && <small> {point.unit}</small>}</td></tr>;
      })}</tbody></table></div> : <EmptyState title="还没有点映射">先选择来源点，再查看映射预览。</EmptyState>}
    </Dialog>}
    {removing && <Dialog title="删除转发去向" onClose={() => setRemoveId('')} footer={<><button className="eg-button" type="button" onClick={() => setRemoveId('')}>保留</button><button className="eg-button danger" type="button" onClick={() => { onChange(previous => ({...previous, targets: previous.targets.filter(target => target.id !== removing.id)})); setRemoveId(''); notify('转发去向及其映射已从评审草稿删除，来源点保留。', 'success'); }}>删除去向</button></>}>
      <p>删除“{removing.name || '未命名转发'}”及其 {removing.mappings.length} 条转发映射？</p><p className="eg-editor-note">只修改本地评审草稿。采集设备和来源点保留，已生效工程不变。</p>
    </Dialog>}
  </div>;
}
