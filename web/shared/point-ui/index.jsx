import React, {useRef, useState} from 'react';
import {Iec104BindingFields} from '@powercomm/binding-ui/v1';
import {suggestPointUnits, defaultHistoryPolicy, defaultInput, pointTypeLabel, pointTypeOptions, validatePoint} from './model.mjs';
import './style.css';

export function PointList({points, selectedId, onSelect, emptyText = '暂无逻辑点', columns = [], actions, showBindings = true, showHistory = true, centralHistory = false, rowKey, bindingsLabel = '输入绑定', emptyBindingsText = '无输入绑定'}) {
  return <div className="pc-point-table-scroll"><table className="pc-point-table"><thead><tr>
    <th scope="col">逻辑点</th><th scope="col">类型</th><th scope="col">单位</th>{showBindings && <th scope="col">{bindingsLabel}</th>}{showHistory && <th scope="col">历史记录</th>}{columns.map(column => <th scope="col" key={column.label}>{column.label}</th>)}<th scope="col">操作</th>
  </tr></thead><tbody>{points.map((point, index) => <tr key={rowKey ? rowKey(point, index) : point.id} className={selectedId === point.id ? 'pc-point-selected' : ''}>
    <td>{onSelect ? <button type="button" className="pc-point-link" onClick={() => onSelect(point.id)}>{point.name || point.id}</button> : point.name || point.id}{point.name && point.name !== point.id && <small>{point.id}</small>}{point.description && <small>{point.description}</small>}</td>
    <td>{point.typeLabel || pointTypeLabel(point.type)}</td><td>{point.unit || '—'}</td>{showBindings && <td>{point.inputs?.length ? <>{point.inputs.length} 项<small>{point.inputs.filter(input => input.enabled).length} 项启用</small></> : emptyBindingsText}</td>}
    {showHistory && <td>{point.historyPolicy ? (centralHistory ? '已启用' : point.historyPolicy.inputSource === 'events' ? '持久事件' : '实时增量') : '未启用'}</td>}{columns.map(column => <td key={column.label}>{column.render(point)}</td>)}<td>{onSelect && <button type="button" className="pc-point-button" onClick={() => onSelect(point.id)}>详情</button>}{actions?.(point)}</td>
  </tr>)}</tbody></table>{!points.length && <p className="pc-point-empty">{emptyText}</p>}</div>;
}

export function PointDetail({point, children, centralHistory = false, bindingsLabel = '输入绑定'}) {
  if (!point) return null;
  const policy = point.historyPolicy;
  return <section className="pc-point-detail" aria-label="逻辑点详情"><div className="pc-point-heading"><div><small>POINT DETAIL</small><h3>{point.name || point.id}</h3></div><span className="pc-point-badge">{point.typeLabel || pointTypeLabel(point.type)}</span></div>
    <dl>{[['稳定 ID', point.id], ['单位', point.unit || '—'], [bindingsLabel, point.inputs?.length || 0], ['记录版本', point.rowVersion]].filter(([, value]) => value != null).map(([label, value]) => <div key={label}><dt>{label}</dt><dd>{String(value)}</dd></div>)}</dl>
    {point.description && <p className="pc-point-hint">{point.description}</p>}
    {!!point.inputs?.length && <div className="pc-point-table-scroll"><table className="pc-point-table pc-point-input-table"><thead><tr>{['绑定 ID', '来源通道', 'IOA', 'TypeId', '配置'].map(label => <th scope="col" key={label}>{label}</th>)}</tr></thead><tbody>{point.inputs.map(input => <tr key={input.bindingId}><td>{input.bindingId}</td><td>{input.channelId}</td><td>{input.ioa}</td><td>{input.typeId}</td><td><span className={`pc-point-badge ${input.enabled ? 'pc-point-enabled' : ''}`}>{input.enabled ? '启用' : '禁用'}</span></td></tr>)}</tbody></table></div>}
    <p className="pc-point-hint">{policy ? `${centralHistory ? '实时历史及设备上送的 SOE' : `历史来源：${policy.inputSource === 'events' ? '持久事件' : '实时增量'}`}；值变化 ${policy.onValueChange ? '启用' : '禁用'}；质量变化 ${policy.onQualityChange ? '启用' : '禁用'}；周期 ${policy.periodicMillis === null ? '未设置' : `${policy.periodicMillis} 毫秒`}；最长间隔 ${policy.maximumGapMillis === null ? '未设置' : `${policy.maximumGapMillis} 毫秒`}；死区 ${policy.floatDeadband}。` : '历史记录未启用。'}</p>
    {children}
  </section>;
}

export function PointEditor({value, onChange, onSave, onCancel, busy = false, editing = false, canSave = true, showHistory = true, centralHistory = false, allowEmptyInputs = editing, typeOptions = pointTypeOptions, saveLabel = '保存逻辑点草稿', hint = '保存只修改草稿。输入绑定和历史策略发布后才影响运行。', prefix = 'draft-point', inputProtocolOptions}) {
  const [error, setError] = useState('');
  const advanced = value.inputProtocol === 'iec61850';
  const [feedback, setFeedback] = useState('');
  const retainedHistory = useRef(value.historyPolicy || defaultHistoryPolicy());
  if (value.historyPolicy) retainedHistory.current = value.historyPolicy;
  const change = next => {setError(''); onChange(next);};
  const fieldId = (name, index = 0) => `${prefix}-${name}${index ? `-${index + 1}` : ''}`;
  const updateInput = (index, next) => change({...value, inputs: value.inputs.map((input, item) => item === index ? {...input, bindingId: next.id, channelId: next.channelId, ioa: next.ioa, typeId: next.typeId, enabled: next.enabled} : input)});
  const updateHistory = (key, next) => change({...value, historyPolicy: {...value.historyPolicy, [key]: next}});
  const toggleHistory = enabled => change({...value, historyPolicy: enabled ? {...retainedHistory.current} : null});
  const numeric = event => event.target.value === '' ? '' : Number(event.target.value);
  const interval = event => event.target.value === '' || Number(event.target.value) === 0 ? null : Number(event.target.value);
  return <form className="pc-point-editor" id={`${prefix}-form`} onSubmit={event => {event.preventDefault(); if (busy || !canSave) return; const failure = validatePoint(value, {allowEmptyInputs, typeOptions: editing ? undefined : typeOptions}); setError(failure); if (!failure) onSave(value);}}>
    <div className="pc-point-heading"><h3>{editing ? '编辑逻辑点' : '新建逻辑点'}</h3><span className="pc-point-badge">草稿</span></div>
    <div className="pc-point-fields pc-point-basic-fields">
      {inputProtocolOptions && !editing && <label htmlFor={`${prefix}-input-protocol`}><span>输入协议</span><select id={`${prefix}-input-protocol`} value={value.inputProtocol || 'iec104'} disabled={busy} onChange={event=>change({...value,inputProtocol:event.target.value,inputs:event.target.value === 'iec61850' ? [] : [defaultInput(value.type)],type:event.target.value === 'iec61850' && !['single_point','analog'].includes(value.type) ? 'single_point' : value.type})}>{inputProtocolOptions.map(option=><option key={option.value} value={option.value}>{option.label}</option>)}</select></label>}
      {!editing && <label htmlFor={`${prefix}-id`}><span>逻辑点 ID</span><input id={`${prefix}-id`} value={value.id} readOnly={editing} disabled={busy} required pattern="[A-Za-z0-9][A-Za-z0-9._:-]{0,63}" maxLength={64} onChange={event => change({...value, id: event.target.value})}/></label>}
      <label htmlFor={`${prefix}-name`}><span>名称</span><input id={`${prefix}-name`} value={value.name} disabled={busy} required maxLength={200} onChange={event => change({...value, name: event.target.value})}/></label>
      <label htmlFor={`${prefix}-type`}><span>点类型{editing ? '（保持稳定）' : ''}</span><select id={`${prefix}-type`} value={value.type} disabled={busy || editing} onChange={event => {setFeedback('点类型已修改，请核对所有输入绑定的 TypeId。'); change({...value, type: event.target.value, ...(value.stateSemantics != null && event.target.value !== value.type ? {stateSemantics:null} : {})});}}>{(editing && !typeOptions.some(option => option.value === value.type) ? [...typeOptions, {value: value.type, label: pointTypeLabel(value.type)}] : typeOptions).map(option => <option key={option.value} value={option.value}>{option.label}</option>)}</select></label>
      <label htmlFor={`${prefix}-unit`}><span>单位（可空）</span><input id={`${prefix}-unit`} value={value.unit} disabled={busy} maxLength={32} onChange={event => change({...value, unit: event.target.value})}/></label>
      <div className="pc-point-unit-help"><span>单位仅作标注，不换算数值。修改后作为人工设置保存，发布后生效。</span>{(() => {const suggestion=suggestPointUnits(value);const choices=suggestion.explicit?[suggestion.explicit]:suggestion.candidates;return choices.length>0&&<div className="pc-point-unit-choices">{suggestion.explicit?'点名明确单位：':'候选单位（请核对量级）：'}{choices.map(unit=><button key={unit} type="button" className="pc-point-button" disabled={busy} onClick={()=>change({...value,unit})}>{unit}</button>)}</div>;})()}</div>
    </div>
    {value.type === 'single_point' && <fieldset className="pc-point-history"><legend>单点状态含义</legend>
      <label className="pc-point-check" htmlFor={`${prefix}-semantics-enabled`}><input id={`${prefix}-semantics-enabled`} type="checkbox" checked={value.stateSemantics != null} disabled={busy} onChange={event=>change({...value,stateSemantics:event.target.checked?{schemaVersion:1,falseText:'',trueText:'',origin:'manual',ruleVersion:'',category:''}:null})}/><span>按已核对的现场资料填写状态文字</span></label>
      {value.stateSemantics != null && <div className="pc-point-fields"><label htmlFor={`${prefix}-state-false`}>原始值 0 对应<input id={`${prefix}-state-false`} value={value.stateSemantics.falseText} maxLength={64} required disabled={busy} onChange={event=>change({...value,stateSemantics:{...value.stateSemantics,falseText:event.target.value,origin:'manual',ruleVersion:'',category:''}})}/></label><label htmlFor={`${prefix}-state-true`}>原始值 1 对应<input id={`${prefix}-state-true`} value={value.stateSemantics.trueText} maxLength={64} required disabled={busy} onChange={event=>change({...value,stateSemantics:{...value.stateSemantics,trueText:event.target.value,origin:'manual',ruleVersion:'',category:''}})}/></label></div>}
      {value.stateSemantics?.origin==='default'&&<p className="pc-point-hint">当前为默认预设（待现场核对），修改文字并保存会作为人工设置。 <button type="button" className="pc-point-button" disabled={busy} onClick={()=>change({...value,stateSemantics:{...value.stateSemantics,origin:'manual',ruleVersion:'',category:''}})}>已核对，改为人工确认</button></p>}
      <p className="pc-point-hint">请按现场资料确认 0 和 1 的含义；接线图开关使用已人工确认的“分/合”（也支持分位、合位、分闸、合闸）。取消勾选将清除状态文字。保存并发布后生效。</p>
    </fieldset>}
    {['double_point','enumeration'].includes(value.type) && <fieldset className="pc-point-history"><legend>开关状态含义</legend>
      <label className="pc-point-check" htmlFor={`${prefix}-switch-semantics`}><input id={`${prefix}-switch-semantics`} type="checkbox" checked={value.stateSemantics!=null} disabled={busy} onChange={event=>change({...value,stateSemantics:event.target.checked?{schemaVersion:2,openValue:'',closedValue:'',origin:'manual'}:null})}/><span>按已核对的现场资料配置分合状态</span></label>
      {value.stateSemantics!=null&&<div className="pc-point-fields">{[['openValue','分位对应源值'],['closedValue','合位对应源值']].map(([key,label])=><label key={key} htmlFor={`${prefix}-${key}`}>{label}{value.type==='double_point'?<select id={`${prefix}-${key}`} value={value.stateSemantics[key]} required disabled={busy} onChange={event=>change({...value,stateSemantics:{...value.stateSemantics,[key]:event.target.value}})}><option value="">请选择</option><option value="off">off</option><option value="on">on</option></select>:<input id={`${prefix}-${key}`} value={value.stateSemantics[key]} maxLength="64" required disabled={busy} onChange={event=>change({...value,stateSemantics:{...value.stateSemantics,[key]:event.target.value}})}/>}</label>)}</div>}
      <p className="pc-point-hint">按现场点表填写不同的分合源值，保存并发布后供接线图使用；双点中间位和异常位始终单独显示。</p>
    </fieldset>}
    {editing && <details className="pc-point-identity"><summary>逻辑点标识（只读）</summary><code>{value.id}</code></details>}
    {advanced ? <p className="pc-point-hint">此逻辑点的 MMS 输入绑定在高级运行模型工件中配置。该模型须使用本点 ID，单点对应 Boolean，模拟量对应 Real；保存工件时核对通道、品质和源时标引用。</p> : <><div className="pc-point-subheading"><h4>IEC 104 输入绑定</h4><span className="pc-point-badge">{value.inputs.length} / 16</span></div>
    {value.inputs.map((input, index) => <fieldset className="pc-point-binding" key={index}><legend>输入绑定 {index + 1}</legend>
      <Iec104BindingFields value={{id: input.bindingId, pointId: value.id, channelId: input.channelId, direction: 'input', ioa: input.ioa, typeId: input.typeId, enabled: input.enabled}} onChange={next => updateInput(index, next)} disabled={busy} showPoint={false} showDirection={false} identityReadOnly={false} maxLength={64} prefix={prefix} fieldIds={{id: fieldId('binding', index), channel: fieldId('channel', index), ioa: fieldId('ioa', index), 'type-id': fieldId('type-id', index), enabled: fieldId('enabled', index)}}/>
      <div className="pc-point-binding-action"><button type="button" className="pc-point-button" disabled={busy || (!allowEmptyInputs && value.inputs.length === 1)} onClick={() => {change({...value, inputs: value.inputs.filter((_, item) => item !== index)}); setFeedback(`已从编辑区移除输入绑定 ${index + 1}；保存后才修改草稿。`);}}>移除输入绑定 {index + 1}</button></div>
    </fieldset>)}
    <p className="pc-point-hint">常用 TypeId：单点 1 / 30，双点 3 / 31，模拟量 9 / 11 / 13 / 34 / 35 / 36，累计量 15 / 37（BCR）。累计量历史选择实时增量。禁用绑定仍保留通道引用。{allowEmptyInputs ? '可清空来源绑定，发布前仍需满足运行模型校验。' : '新建逻辑点至少保留一项输入绑定。'}</p>
    <button type="button" id={`${prefix}-add-input`} className="pc-point-button" disabled={busy || value.inputs.length >= 16} onClick={() => {change({...value, inputs: [...value.inputs, defaultInput(value.type)]}); setFeedback('已添加输入绑定，请填写独立的绑定 ID 和地址。');}}>添加输入绑定</button>
    {value.inputs.length >= 16 && <p className="pc-point-hint">已达到每个点 16 项输入绑定上限。</p>}
    </>}
    {!!feedback && <p className="pc-point-status" role="status" aria-live="polite">{feedback}</p>}
    {showHistory && <fieldset className="pc-point-history"><legend>历史记录策略</legend><label className="pc-point-check" htmlFor={`${prefix}-history`}><input id={`${prefix}-history`} type="checkbox" checked={!!value.historyPolicy} disabled={busy} onChange={event => toggleHistory(event.target.checked)}/><span>启用历史记录</span></label>
      {value.historyPolicy && <div className="pc-point-fields pc-point-history-fields">
        <label className="pc-point-check" htmlFor={`${prefix}-history-value`}><input id={`${prefix}-history-value`} type="checkbox" checked={value.historyPolicy.onValueChange} disabled={busy} onChange={event => updateHistory('onValueChange', event.target.checked)}/><span>按值变化记录</span></label>
        <label className="pc-point-check" htmlFor={`${prefix}-history-quality`}><input id={`${prefix}-history-quality`} type="checkbox" checked={value.historyPolicy.onQualityChange} disabled={busy} onChange={event => updateHistory('onQualityChange', event.target.checked)}/><span>按质量变化记录</span></label>
        {!centralHistory && <label htmlFor={`${prefix}-history-source`}><span>历史来源</span><select id={`${prefix}-history-source`} value={value.historyPolicy.inputSource || 'realtime'} disabled={busy} onChange={event => updateHistory('inputSource', event.target.value)}><option value="realtime">实时增量</option><option value="events" disabled={value.type === 'counter'}>持久事件</option></select></label>}
        <label htmlFor={`${prefix}-history-periodic`}><span>周期（毫秒，可空）</span><input id={`${prefix}-history-periodic`} type="number" min={0} max={2592000000} step={1} value={value.historyPolicy.periodicMillis ?? ''} disabled={busy} onChange={event => updateHistory('periodicMillis', interval(event))}/></label>
        <label htmlFor={`${prefix}-history-gap`}><span>最长间隔（毫秒，可空）</span><input id={`${prefix}-history-gap`} type="number" min={0} max={2592000000} step={1} value={value.historyPolicy.maximumGapMillis ?? ''} disabled={busy} onChange={event => updateHistory('maximumGapMillis', interval(event))}/></label>
        <label htmlFor={`${prefix}-history-deadband`}><span>浮点死区{value.type !== 'analog' ? '（此类型固定为 0）' : ''}</span><input id={`${prefix}-history-deadband`} type="number" min={0} step="any" value={value.historyPolicy.floatDeadband} disabled={busy || value.type !== 'analog'} onChange={event => updateHistory('floatDeadband', numeric(event))}/></label>
      </div>}
      <p className="pc-point-hint">{centralHistory && '同时保存所选点实际收到的设备 SOE；没有上送的事件不会生成。'}周期和最长间隔留空或填 0 表示不启用。仅在收到新观测时判定记录条件，不补造离线样本。</p>
    </fieldset>}
    <p className="pc-point-hint">{hint}</p>
    {!!error && <p className="pc-point-error" role="alert">{error}</p>}
    <div className="pc-point-actions"><button className="pc-point-button pc-point-primary" id={`${prefix}-create`} disabled={busy || !canSave} type="submit">{busy ? '正在处理…' : saveLabel}</button><button className="pc-point-button" disabled={busy} type="button" onClick={onCancel}>取消</button></div>
  </form>;
}
