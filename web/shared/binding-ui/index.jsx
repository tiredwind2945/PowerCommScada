import React from 'react';
import {IEC104_INPUT_TYPES, IEC104_OUTPUT_TYPES, iec104TypeLabel, iec104TypeOptions} from './model.mjs';
import './style.css';

const display = value => value === undefined || value === null || value === '' ? '—' : String(value);
const directionLabel = direction => direction === 'input' ? '输入 · 采集' : direction === 'output' ? '输出 · 转发' : display(direction);

export function BindingList({bindings, selectedId, onSelect, actions, columns = [], rowKey, getRowId = binding => binding.id, emptyText = '暂无协议地址绑定'}) {
  return <div className="pc-binding-table-scroll"><table className="pc-binding-table"><thead><tr>
    <th scope="col">绑定 ID</th><th scope="col">逻辑点</th><th scope="col">通道</th><th scope="col">方向</th><th scope="col">协议地址</th><th scope="col">配置</th>{columns.map(column => <th scope="col" key={column.label}>{column.label}</th>)}<th scope="col">操作</th>
  </tr></thead><tbody>{bindings.map((binding, index) => {
    const rowId = getRowId(binding);
    return <tr key={rowKey ? rowKey(binding, index) : rowId} className={selectedId === rowId ? 'pc-binding-selected' : ''}>
      <td>{onSelect ? <button type="button" className="pc-binding-link" onClick={() => onSelect(rowId)}>{display(binding.id)}</button> : display(binding.id)}</td>
      <td>{display(binding.pointId)}{binding.pointName && binding.pointName !== binding.pointId && <small>{binding.pointName}</small>}</td>
      <td>{display(binding.channelId)}{binding.channelName && binding.channelName !== binding.channelId && <small>{binding.channelName}</small>}</td>
      <td>{binding.directionLabel || directionLabel(binding.direction)}</td>
      <td>{binding.addressLabel || <><span>{binding.protocolLabel || 'IEC 104'} · IOA {display(binding.ioa)}</span><small>{binding.typeId === undefined || binding.typeId === null ? 'TI —' : iec104TypeLabel(binding.typeId)}</small></>}</td>
      <td><span className={`pc-binding-badge ${binding.enabled ? 'pc-binding-enabled' : ''}`}>{binding.enabled ? '启用' : '禁用'}</span></td>
      {columns.map(column => <td key={column.label}>{column.render(binding)}</td>)}<td>{onSelect && <button type="button" className="pc-binding-button" onClick={() => onSelect(rowId)}>详情</button>}{actions?.(binding)}</td>
    </tr>;
  })}</tbody></table>{!bindings.length && <p className="pc-binding-empty">{emptyText}</p>}</div>;
}

export function Iec104BindingFields({value, onChange, disabled = false, editing = false, showPoint = true, showDirection = true, typeIds, prefix = 'draft-binding', referenceFields = {}, identityReadOnly = false, directionReadOnly = false, maxLength, fieldIds = {}}) {
  const ids = name => fieldIds[name] || `${prefix}-${name}`;
  const readOnly = key => typeof identityReadOnly === 'object' && identityReadOnly !== null ? !!identityReadOnly[key] : !!identityReadOnly;
  const limit = key => typeof maxLength === 'object' && maxLength !== null ? maxLength[key] : maxLength;
  const patch = (key, next) => onChange({...value, [key]: next});
  const allowedTypes = typeIds ?? (value.direction === 'output' ? IEC104_OUTPUT_TYPES : IEC104_INPUT_TYPES);
  const reference = (slot, key, label) => {
    const props = {id: ids(slot), value: value[key] ?? '', disabled, readOnly: key === 'pointId' && readOnly(key), maxLength: limit(key), label, onChange: next => patch(key, next)};
    if (referenceFields[slot] !== undefined) return typeof referenceFields[slot] === 'function' ? referenceFields[slot](props) : referenceFields[slot];
    return <label htmlFor={props.id}><span>{label}</span><input id={props.id} value={props.value} disabled={props.disabled} readOnly={props.readOnly} maxLength={props.maxLength} required onChange={event => props.onChange(event.target.value)}/></label>;
  };
  return <div className="pc-binding-fields">
    <label htmlFor={ids('id')}><span>输入 / 输出绑定 ID{editing && readOnly('id') ? '（保持稳定）' : ''}</span><input id={ids('id')} value={value.id ?? ''} disabled={disabled} readOnly={readOnly('id')} maxLength={limit('id')} required onChange={event => patch('id', event.target.value)}/></label>
    {showPoint && reference('point', 'pointId', '逻辑点 ID')}
    {reference('channel', 'channelId', '来源 / 目标通道 ID')}
    {showDirection && <label htmlFor={ids('direction')}><span>绑定方向</span><select id={ids('direction')} value={value.direction} disabled={disabled || directionReadOnly} onChange={event => patch('direction', event.target.value)}>{!['input', 'output'].includes(value.direction) && <option value={value.direction}>{display(value.direction)} · 方向无效</option>}<option value="input">输入 · 采集 Client</option><option value="output">输出 · 转发 Server</option></select></label>}
    <label htmlFor={ids('ioa')}><span>IEC 104 信息体地址 IOA</span><input id={ids('ioa')} type="number" min={0} max={16777215} step={1} value={value.ioa ?? ''} disabled={disabled} required onChange={event => patch('ioa', event.target.value === '' ? '' : Number(event.target.value))}/></label>
    <label htmlFor={ids('type-id')}><span>IEC 104 类型标识 TI</span><select id={ids('type-id')} value={value.typeId ?? ''} disabled={disabled} required onChange={event => patch('typeId', event.target.value === '' ? '' : Number(event.target.value))}>{!allowedTypes.includes(value.typeId) && <option value={value.typeId ?? ''}>{value.typeId === undefined || value.typeId === null || value.typeId === '' ? '请选择类型标识' : `${iec104TypeLabel(value.typeId)} · 当前选择不支持`}</option>}{iec104TypeOptions(allowedTypes).map(option => <option key={option.value} value={option.value}>{option.label}</option>)}</select></label>
    <label className="pc-binding-check" htmlFor={ids('enabled')}><input id={ids('enabled')} type="checkbox" checked={!!value.enabled} disabled={disabled} onChange={event => patch('enabled', event.target.checked)}/><span>启用输入 / 输出绑定</span></label>
  </div>;
}
