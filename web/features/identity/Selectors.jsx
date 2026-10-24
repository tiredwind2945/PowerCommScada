import React, {useEffect, useMemo, useRef, useState} from 'react';
import {createEquipmentClient} from '../equipment/client.mjs';
import {equipmentLocation} from '../equipment/model.mjs';
import {scopeNames, validScopeId} from './model.mjs';
export function NamePicker({label, value, items = [], onChange, disabled, onSearch, busy = false, truncated = false, currentLabel = '', emptyMessage = '没有匹配的候选对象。'}) {
  const [query, setQuery] = useState('');
  const results = items.filter(item => `${item.name} ${item.description || ''}`.toLocaleLowerCase().includes(query.toLocaleLowerCase()));
  const selected = items.find(item => item.id === value);
  return <div className="pc-iam-name-picker"><label><span>{label}</span><select value={value} disabled={disabled || busy} required onChange={event => onChange(event.target.value)}><option value="">请选择{label}</option>{value && !results.some(item => item.id === value) && <option value={value}>{selected?.name || currentLabel || '当前已登记对象（详情中可核对标识）'}</option>}{results.map(item => <option value={item.id} key={item.id}>{item.name}{item.description ? ` · ${item.description}` : ''}</option>)}</select></label><div className="pc-iam-picker-search"><input aria-label={`查找${label}`} value={query} maxLength="128" placeholder={`按名称查找${label}`} disabled={disabled} onChange={event => setQuery(event.target.value)}/>{onSearch && <button type="button" disabled={disabled || busy} onClick={() => void onSearch(query)}>查询候选</button>}</div>{!results.length && <small>{busy ? '正在读取候选…' : emptyMessage}</small>}{truncated && <small>候选超过本次读取上限，请按名称缩小查询范围；此列表尚未读完。</small>}</div>;
}
export function ScopePicker({context, value, onChange, disabled}) {
  const [directory, setDirectory] = useState(null), [busy, setBusy] = useState(false), [message, setMessage] = useState(''), [advanced, setAdvanced] = useState(false);
  const controller = useRef(null), client = useMemo(() => createEquipmentClient({projectId: context.projectId}), [context.projectId]);
  useEffect(() => () => controller.current?.abort(), []);
  const items = useMemo(() => {
    if (!directory) return [];
    if (value.scopeType === 'station') return directory.stations.map(item => ({id: item.stationId, name: item.name}));
    if (value.scopeType === 'area') return directory.areas.map(item => ({id: item.areaId, name: item.name, description: directory.stations.find(station => station.stationId === item.stationId)?.name || ''}));
    if (value.scopeType === 'equipment') return directory.equipment.map(item => ({id: item.equipmentId, name: item.name, description: equipmentLocation(directory, item)}));
    const ids = new Set(); return directory.equipment.flatMap(item => item.pointBindings.filter(binding => !ids.has(binding.pointId) && ids.add(binding.pointId)).map(binding => ({id: binding.pointId, name: `${item.name} / ${item.slots.find(slot => slot.slotId === binding.slotId)?.name || '绑定点位'}`, description: equipmentLocation(directory, item)})));
  }, [directory, value.scopeType]);
  async function load() {
    controller.current?.abort(); controller.current = new AbortController(); setBusy(true); setDirectory(null);
    try {const body = await client.published(controller.current.signal); if (context.activeRevisionId && body.revisionId !== context.activeRevisionId) throw new Error('已发布版本变化，请先刷新工程。'); setDirectory(body.directory); setMessage(value.scopeType === 'point' ? '点位候选仅包含已发布设备绑定点；其他逻辑点可在高级入口填入已核验标识。' : '资源名称来自当前已发布设备目录。');}
    catch (error) {if (error.status === 401) context.onSessionExpired?.(); setMessage(error.status === 403 ? '当前授权不能读取设备目录；请使用已核验范围的高级入口。' : error.message || '没有可读取的已发布资源。');}
    finally {setBusy(false);}
  }
  return <div className="pc-iam-scope-picker"><label><span>数据范围</span><select value={value.scopeType} disabled={disabled} onChange={event => onChange({...value, scopeType: event.target.value, scopeId: event.target.value === 'project' ? context.projectId : '', scopeMatchPolicy: ['project', 'point'].includes(event.target.value) ? 'exact_v1' : value.scopeMatchPolicy || 'exact_v1'})}>{Object.entries(scopeNames).map(([key, name]) => <option value={key} key={key}>{name}</option>)}</select></label>{value.scopeType === 'project' ? <p className="pc-iam-muted">当前工程的全部资源。</p> : <><div className="pc-iam-actions"><button type="button" disabled={disabled || busy} onClick={() => void load()}>{busy ? '正在读取资源…' : '读取已发布资源'}</button><button type="button" disabled={disabled} onClick={() => setAdvanced(!advanced)}>{advanced ? '收起高级标识' : '高级：按范围标识核对'}</button></div>{directory && <NamePicker label={scopeNames[value.scopeType]} value={value.scopeId} items={items} disabled={disabled} onChange={scopeId => onChange({...value, scopeId})}/>}<p className="pc-iam-muted">{message}</p>{advanced && <label><span>已核验的范围标识</span><input value={value.scopeId} required maxLength="128" disabled={disabled} onChange={event => onChange({...value, scopeId: event.target.value})}/><small>{value.scopeId && !validScopeId(value.scopeId) ? '范围标识格式无效。' : '填写标识不证明对象已存在；授予仍由服务端核验当前权限、范围与期限。'}</small></label>}</>}</div>;
}
