import React, {useEffect, useMemo, useRef, useState} from 'react';
import inputs from '../../shared/communication-inputs/index.mjs';
import {createDevice, createId, devicePointCount, deviceTargets, reviewHostValid} from './review-model.mjs';
import {Badge, Dialog, EmptyState, Field, Icon} from './components.jsx';

const numberValue = event => event.target.value === '' ? '' : Number(event.target.value);
const sourceKey = device => [device.protocol, device.host.trim().toLowerCase(), Number(device.port), Number(device.commonAddress)].join(':');
const displayName = device => device.name.trim() || '未命名设备';

function deviceErrors(device) {
  const errors = {};
  if (!device.name.trim()) errors.name = '请填写设备名称';
  if (!reviewHostValid(device.host)) errors.host = '请填写设备 IP 或主机名；端口请单独填写。';
  if (!inputs.port(Number(device.port))) errors.port = '端口应为 1～65535';
  if (!inputs.scadaCommonAddress(Number(device.commonAddress))) errors.commonAddress = '公共地址应为 1～65535';
  return errors;
}

function BasicFields({device, onPatch, errors = {}, prefix = 'device', compact = false}) {
  const wideField = compact ? '' : 'eg-span-two';
  return <div className={`eg-form-grid ${compact ? 'eg-device-basics eg-config-basics' : 'eg-two-columns'}`}>
    <Field label="设备名称" error={errors.name} className={wideField}>
      <input id={`${prefix}-name`} value={device.name} maxLength={200} required
        onChange={event => onPatch({name: event.target.value})} placeholder="例如：1号保护装置"/>
    </Field>
    <Field label="通信协议" className={wideField}>
      <select id={`${prefix}-protocol`} value={device.protocol} onChange={event => onPatch({protocol: event.target.value})}>
        <option value="IEC104">IEC104</option>
      </select>
    </Field>
    <Field label="设备地址" error={errors.host} className={wideField}>
      <input id={`${prefix}-host`} value={device.host} maxLength={128} required autoComplete="off"
        onChange={event => onPatch({host: event.target.value})} placeholder="192.168.10.21"/>
    </Field>
    <Field label="端口" error={errors.port}>
      <input id={`${prefix}-port`} type="number" min={1} max={65535} step={1} value={device.port}
        required onChange={event => onPatch({port: numberValue(event)})}/>
    </Field>
    <Field label="公共地址" error={errors.commonAddress}>
      <input id={`${prefix}-common-address`} type="number" min={1} max={65535} step={1} value={device.commonAddress}
        required onChange={event => onPatch({commonAddress: numberValue(event)})}/>
    </Field>
  </div>;
}

export function DevicesView({project, selectedId, onSelect, onChange, onOpenPoints, onOpenForward, notify, issue, renderDevicePoints, pointIssue}) {
  const [search, setSearch] = useState('');
  const [enabledFilter, setEnabledFilter] = useState('all');
  const [newDevice, setNewDevice] = useState(null);
  const [newErrors, setNewErrors] = useState({});
  const [removeId, setRemoveId] = useState('');
  const [advancedOpen, setAdvancedOpen] = useState(false);
  const [scrollPointsId, setScrollPointsId] = useState('');
  const pointsRef = useRef(null);
  const removal = project.devices.find(item => item.id === removeId);
  const removalPoints = removal ? project.points.filter(point => point.deviceId === removal.id) : [];

  const visibleDevices = useMemo(() => {
    const query = search.trim().toLowerCase();
    return project.devices.filter(item => {
      const matchesSearch = !query || `${item.name} ${item.host} ${item.protocol}`.toLowerCase().includes(query);
      return matchesSearch && (enabledFilter === 'all' || item.enabled === (enabledFilter === 'enabled'));
    });
  }, [project.devices, search, enabledFilter]);
  const device = visibleDevices.find(item => item.id === selectedId);
  const activeIssue = issue && (!issue.id || issue.id === device?.id) && (!issue.view || issue.view === 'devices') ? issue : null;
  const targets = device ? deviceTargets(project, device.id) : [];
  const duplicate = device?.enabled && project.devices.find(item => item.id !== device.id && item.enabled && sourceKey(item) === sourceKey(device));

  useEffect(() => {
    setAdvancedOpen(false);
  }, [selectedId]);
  useEffect(() => {
    if (activeIssue?.advanced) setAdvancedOpen(true);
  }, [activeIssue?.id, activeIssue?.advanced]);

  function changeFilters(nextSearch, nextEnabledFilter) {
    setSearch(nextSearch);
    setEnabledFilter(nextEnabledFilter);
    const query = nextSearch.trim().toLowerCase();
    const matches = project.devices.filter(item =>
      (!query || `${item.name} ${item.host} ${item.protocol}`.toLowerCase().includes(query))
      && (nextEnabledFilter === 'all' || item.enabled === (nextEnabledFilter === 'enabled')));
    if (!matches.some(item => item.id === selectedId)) onSelect(matches[0]?.id || '');
  }
  useEffect(() => {
    const deviceIssue = issue && (!issue.view || issue.view === 'devices');
    if (!deviceIssue && !pointIssue) return;
    setSearch('');
    setEnabledFilter('all');
    const relatedDeviceId = deviceIssue ? issue.id
      : pointIssue.deviceId || project.points.find(point => point.id === pointIssue.id)?.deviceId;
    if (project.devices.some(item => item.id === relatedDeviceId)) onSelect(relatedDeviceId);
  }, [issue, pointIssue]);
  useEffect(() => {
    if (scrollPointsId && device?.id === scrollPointsId && pointsRef.current) {
      pointsRef.current.scrollIntoView({behavior: 'smooth', block: 'start'});
      setScrollPointsId('');
    }
  }, [scrollPointsId, device?.id]);

  function showAssociatedPoints(deviceId) {
    setRemoveId('');
    setSearch('');
    setEnabledFilter('all');
    onSelect(deviceId);
    setScrollPointsId(deviceId);
  }

  function patchDraft(patch) {
    if (!device) return;
    const id = device.id;
    const candidate = {...device, ...patch};
    const query = search.trim().toLowerCase();
    const matchesSearch = !query || `${candidate.name} ${candidate.host} ${candidate.protocol}`.toLowerCase().includes(query);
    if (!matchesSearch || (enabledFilter !== 'all' && candidate.enabled !== (enabledFilter === 'enabled'))) {
      setSearch(''); setEnabledFilter('all');
    }
    onChange(previous => ({...previous, devices: previous.devices.map(item => item.id === id ? {...item, ...patch, id: item.id} : item)}));
  }

  function openNewDevice() {
    setNewDevice(createDevice());
    setNewErrors({});
  }

  function addDevice(event) {
    event.preventDefault();
    const errors = deviceErrors(newDevice);
    setNewErrors(errors);
    if (Object.keys(errors).length) return;
    const added = {...newDevice, name: newDevice.name.trim(), host: newDevice.host.trim(), enabled: false};
    onChange(previous => ({...previous, devices: [...previous.devices, added]}));
    setSearch('');
    setEnabledFilter('all');
    setNewDevice(null);
    onSelect(added.id);
    notify('已添加设备，草稿默认停用。', 'success');
  }

  function copyDevice() {
    if (!device) return;
    const id = createId('device');
    const sourceId = device.id;
    onChange(previous => {
      const source = previous.devices.find(item => item.id === sourceId);
      return source ? {...previous, devices: [...previous.devices, {...source, id, name: `${displayName(source)}（副本）`, enabled: false}]} : previous;
    });
    setSearch('');
    setEnabledFilter('all');
    onSelect(id);
    notify('已复制设备，副本停用且不复制关联点。', 'success');
  }

  function removeDevice() {
    if (!removal) return;
    if (removalPoints.length) {
      notify('请先移走关联点，再移除设备。', 'error');
      return;
    }
    const id = removal.id;
    onChange(previous => previous.points.some(point => point.deviceId === id) ? previous : {
      ...previous, devices: previous.devices.filter(item => item.id !== id)
    });
    if (selectedId === id) onSelect(visibleDevices.find(item => item.id !== id)?.id || '');
    setRemoveId('');
    notify('已从草稿移除设备。', 'success');
  }

  return <div className="eg-acquisition-workspace eg-config-workspace">
    <section className="eg-acquisition-devices eg-config-list" aria-label="采集设备列表">
      <div className="eg-device-list-heading eg-config-list-heading"><h2>采集设备</h2><span>{project.devices.length} 台</span></div>
      <div className="eg-toolbar eg-acquisition-toolbar eg-config-list-toolbar">
        <label className="eg-search">
          <Icon name="search"/>
          <input type="search" value={search} onChange={event => changeFilters(event.target.value, enabledFilter)}
            placeholder="搜索设备或地址" aria-label="搜索采集设备"/>
        </label>
        <div className="eg-toolbar-group">
          <select className="eg-filter-select" value={enabledFilter} onChange={event => changeFilters(search, event.target.value)} aria-label="筛选草稿启用状态">
            <option value="all">全部设备</option>
            <option value="enabled">草稿启用</option>
            <option value="disabled">草稿停用</option>
          </select>
          <button className="eg-button eg-button-primary" type="button" onClick={openNewDevice}><Icon name="plus"/>添加设备</button>
        </div>
      </div>
      <div className="eg-device-list eg-config-object-list">
        {visibleDevices.map(item => <button key={item.id} type="button"
          className={`eg-device-card eg-config-object-card ${item.id === selectedId ? 'is-selected' : ''}`}
          onClick={() => onSelect(item.id)} aria-current={item.id === selectedId ? 'true' : undefined}>
          <span className="eg-device-card-heading eg-config-object-heading"><strong>{displayName(item)}</strong><Badge tone={item.enabled ? 'blue' : 'neutral'}>{item.enabled ? '草稿启用' : '草稿停用'}</Badge></span>
          <span className="eg-device-card-copy eg-config-object-copy"><span>{item.protocol}</span><span className="eg-mono">{reviewHostValid(item.host) ? `${item.host.includes(':') ? `[${item.host}]` : item.host}:${item.port === '' ? '—' : item.port}` : item.host ? '地址待修正' : '地址未填写'}</span></span>
          <span className="eg-device-card-footer eg-config-object-footer"><span>{devicePointCount(project, item.id)} 个点</span><Icon name="chevron" size={16}/></span>
        </button>)}
        {!visibleDevices.length && <EmptyState title={project.devices.length ? '没有匹配的设备' : '暂无采集设备'}>
          {project.devices.length ? '试试其他名称或地址。' : '添加设备后配置点表。'}
        </EmptyState>}
      </div>
      {visibleDevices.length !== project.devices.length && <p className="eg-form-hint">当前显示 {visibleDevices.length} 台</p>}
      <p className="eg-form-hint">草稿状态不代表现场连接状态</p>
    </section>

    <div className="eg-device-workbench eg-config-workbench">
      {device ? <>
        <section className="eg-device-settings eg-config-settings" aria-label="设备连接">
        <div className="eg-editor-heading eg-connection-heading">
          <h2>设备连接</h2>
          <div className="eg-connection-tools">
            <label className="eg-connection-enabled">
              <input type="checkbox" checked={device.enabled} onChange={event => patchDraft({enabled: event.target.checked})}/>
              <span>草稿启用</span>
            </label>
            <div className="eg-editor-tools">
              <button className="eg-icon-button" type="button" title="复制设备" aria-label="复制设备" onClick={copyDevice}><Icon name="copy"/></button>
              <button className="eg-icon-button" type="button" title="移除设备" aria-label="移除设备" onClick={() => setRemoveId(device.id)}><Icon name="trash"/></button>
            </div>
          </div>
        </div>
        {activeIssue && !activeIssue.advanced && <p className="eg-inline-error" role="alert">{activeIssue.message}</p>}
        {duplicate && <p className="eg-inline-error" role="alert">与“{displayName(duplicate)}”重复采集同一地址，请停用其中一台。</p>}
        <form className="eg-editor-form" onSubmit={event => event.preventDefault()}>
          <BasicFields compact device={device} onPatch={patchDraft} errors={deviceErrors(device)} prefix={`device-${device.id}`}/>
          <div className="eg-connection-options">
          <details className="eg-advanced" open={advancedOpen} onToggle={event => setAdvancedOpen(event.currentTarget.open)}>
            <summary><span><Icon name="gear"/>高级设置</span><Icon name="down" size={16}/></summary>
            <div className="eg-advanced-content">
              {activeIssue?.advanced && <p className="eg-inline-error" role="alert">{activeIssue.message}</p>}
              <div className="eg-form-grid eg-two-columns">
                {[['t0', '连接超时 t0'], ['t1', '确认超时 t1'], ['t2', '应答延时 t2'], ['t3', '空闲检测 t3']].map(([key, label]) =>
                  <Field key={key} label={`${label}（秒）`}><input type="number" min={1} step={1} value={device[key]} onChange={event => patchDraft({[key]: numberValue(event)})}/></Field>)}
                <Field label="重连间隔（秒）" className="eg-span-two"><input type="number" min={1} step={1} value={device.reconnectSeconds} onChange={event => patchDraft({reconnectSeconds: numberValue(event)})}/></Field>
                <Field label="采集节点 ID" className="eg-span-two"><input value={device.nodeId} maxLength={64} onChange={event => patchDraft({nodeId: event.target.value})}/></Field>
                <Field label="稳定 ID" className="eg-span-two"><input className="eg-mono" value={device.id} readOnly/></Field>
                <Field label="备注" className="eg-span-two"><textarea value={device.note} rows={3} maxLength={500} onChange={event => patchDraft({note: event.target.value})}/></Field>
              </div>
            </div>
          </details>
        <div className="eg-device-connection-footer eg-connection-footer"><div className="eg-section-summary">
          <div><span>转发去向</span><strong>{targets.length ? targets.map(target => target.name || '未命名转发').join('、') : '未配置'}</strong></div>
        </div>
          <button className="eg-button eg-button-secondary" type="button" onClick={() => onOpenForward(device.id)}><Icon name="forward"/>配置转发</button>
        </div>
          </div>
        </form>
        </section>
        <div className="eg-device-points eg-config-data" ref={pointsRef}>{renderDevicePoints?.(device.id)}</div>
      </> : <EmptyState title={visibleDevices.length ? '选择一台设备' : '暂无匹配设备'}>{visibleDevices.length ? '在左侧选择设备，配置连接和点表。' : '调整左侧筛选，或添加采集设备。'}</EmptyState>}
    </div>

    {newDevice && <Dialog title="添加采集设备" onClose={() => setNewDevice(null)} footer={<>
      <button className="eg-button eg-button-secondary" type="button" onClick={() => setNewDevice(null)}>取消</button>
      <button className="eg-button eg-button-primary" type="submit" form="eg-add-device-form">添加设备</button>
    </>}>
      <form id="eg-add-device-form" onSubmit={addDevice}>
        <BasicFields device={newDevice} errors={newErrors} prefix="new-device" onPatch={patch => {setNewDevice(previous => ({...previous, ...patch})); setNewErrors({});}}/>
        <p className="eg-form-hint"><Icon name="info"/>新增设备默认停用，不连接现场。</p>
      </form>
    </Dialog>}

    {removal && <Dialog title={removalPoints.length ? '设备仍有关联点' : '移除采集设备'} onClose={() => setRemoveId('')} footer={<>
      <button className="eg-button eg-button-secondary" type="button" onClick={() => setRemoveId('')}>{removalPoints.length ? '关闭' : '取消'}</button>
      {removalPoints.length
        ? <button className="eg-button eg-button-primary" type="button" onClick={() => showAssociatedPoints(removal.id)}>查看关联点</button>
        : <button className="eg-button eg-button-primary" type="button" onClick={removeDevice}>确认移除</button>}
    </>}>
      {removalPoints.length ? <>
        <p>“{displayName(removal)}”关联 {removalPoints.length} 个点，暂时不能移除。</p>
        <p className="eg-form-hint">请先将关联点移到其他设备，或从点表移除。</p>
        <ul className="eg-reference-list">{removalPoints.slice(0, 5).map(point => <li key={point.id}>{point.name || '未命名点'}</li>)}{removalPoints.length > 5 && <li>另有 {removalPoints.length - 5} 个点</li>}</ul>
      </> : <p>从草稿移除“{displayName(removal)}”？</p>}
    </Dialog>}
  </div>;
}
