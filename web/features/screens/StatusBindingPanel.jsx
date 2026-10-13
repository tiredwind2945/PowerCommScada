import React, {useId, useState} from 'react';
import {defaultStatusBinding} from './equipment-status.mjs';
import {equipmentStatusRoleChoices, statusRoleMeaningKeys} from './equipment-status-roles.mjs';
import {meaningLabels} from './state-config.mjs';

export function StatusBindingPanel({element, options = [], editable, pointsLoaded, pointsBusy = false, pointError = '', onLoadPoints, onChange}) {
  const hintId = useId();
  const [added, setAdded] = useState({elementId: element.id, keys: []});
  const addedKeys = added.elementId === element.id ? added.keys : [];
  const roles = equipmentStatusRoleChoices(element, addedKeys);
  const clear = key => {
    onChange(key, null);
    setAdded({elementId: element.id, keys: addedKeys.filter(role => role !== key)});
  };
  return <section className="sc-property-section sc-equipment-status-panel">
    <h3>设备组合状态</h3>
    <p className="sc-field-hint">各状态独立绑定逻辑点；枚举代码需指定显示语义。告警标志应绑定权威告警状态点。</p>
    <button type="button" className="sc-text-button" disabled={!editable || pointsBusy} onClick={onLoadPoints}>{pointsBusy ? '查询中…' : '读取点目录'}</button>
    {pointError && <p className="sc-field-error" role="alert">{pointError}</p>}
    {!pointsLoaded && !pointsBusy && <p id={hintId} className="sc-field-hint">先读取授权点目录，再选择状态点。</p>}
    {roles.visible.map(({key, label}) => {
      const binding = element.statusBindings?.[key];
      const boundOption = binding && options.find(option => option.point.pointId === binding.pointId && option.nodeId === binding.nodeId);
      const meanings = statusRoleMeaningKeys(key);
      const choose = value => {
        if (!value) {clear(key); return;}
        const option = options.find(item => JSON.stringify([item.point.pointId, item.nodeId]) === value);
        if (option) onChange(key, defaultStatusBinding(key, option.point, option.nodeId));
      };
      const updateState = (index, field, value) => {
        const states = binding.states.map((state, at) => at === index ? {...state, [field]: value} : state);
        if (field === 'meaning' && !value) delete states[index].meaning;
        onChange(key, {...binding, states});
      };
      return <details key={`${element.id}:${key}`} className="sc-status-binding-row" open={addedKeys.includes(key) || undefined}>
        <summary>{label}<span title={binding ? `${binding.pointId} · ${binding.nodeId}` : undefined}>{binding ? boundOption?.point.name || binding.pointId : '未配置'}</span></summary>
        <label>逻辑点与来源<select aria-label={`${label}绑定点`} disabled={!editable || !pointsLoaded || pointsBusy}
          aria-describedby={!pointsLoaded && !pointsBusy ? hintId : undefined}
          value={binding ? JSON.stringify([binding.pointId, binding.nodeId]) : ''} onChange={event => choose(event.target.value)}>
          <option value="">未配置</option>
          {binding && !options.some(option => option.point.pointId === binding.pointId && option.nodeId === binding.nodeId)
            && <option value={JSON.stringify([binding.pointId, binding.nodeId])}>{binding.pointId} · {binding.nodeId}（当前绑定）</option>}
          {options.map(option => <option key={`${option.point.pointId}:${option.nodeId}`} value={JSON.stringify([option.point.pointId, option.nodeId])}>
            {option.point.name || option.point.pointId} · {option.nodeId}</option>)}
        </select></label>
        {binding && <>
          {key === 'racking' && !binding.states.length && <p className="sc-field-hint">添加现场枚举代码，分别映射到工作、试验、移出位置。</p>}
          {binding.states.map((state, index) => <div className="sc-status-state-row" key={index}>
            <input aria-label={`${label}源值 ${index + 1}`} value={state.value} maxLength={128} disabled={!editable} onChange={event => updateState(index, 'value', event.target.value)} />
            <input aria-label={`${label}文字 ${index + 1}`} value={state.label} maxLength={512} disabled={!editable} onChange={event => updateState(index, 'label', event.target.value)} />
            <select aria-label={`${label}显示语义 ${index + 1}`} value={state.meaning || ''} disabled={!editable} onChange={event => updateState(index, 'meaning', event.target.value)}>
              <option value="">仅文字</option>
              {state.meaning && !meanings.includes(state.meaning) && <option value={state.meaning}>{meaningLabels[state.meaning]}（当前配置）</option>}
              {meanings.map(meaning => <option key={meaning} value={meaning}>{meaningLabels[meaning]}</option>)}
            </select>
            <input type="color" aria-label={`${label}颜色 ${index + 1}`} value={state.color} disabled={!editable} onChange={event => updateState(index, 'color', event.target.value)} />
            <button type="button" aria-label={`删除${label}映射 ${index + 1}`} disabled={!editable} onClick={() => onChange(key, {...binding, states: binding.states.filter((_, at) => at !== index)})}>×</button>
          </div>)}
          <button type="button" className="sc-text-button" disabled={!editable || binding.states.length >= 32} onClick={() => {
            const used = new Set(binding.states.map(state => state.value)); let index = 1;
            while (used.has(`state-${index}`)) index++;
            onChange(key, {...binding, states: [...binding.states, {value: `state-${index}`, label: '新状态', color: '#64748b'}]});
          }}>添加状态映射</button>
          <button type="button" className="sc-text-button" disabled={!editable} onClick={() => clear(key)}>清除该状态绑定</button>
        </>}
        {!binding && addedKeys.includes(key) && <button type="button" className="sc-text-button" disabled={!editable}
          onClick={() => setAdded({elementId: element.id, keys: addedKeys.filter(role => role !== key)})}>移除未配置状态</button>}
      </details>;
    })}
    {roles.available.length > 0 && <label>添加状态<select aria-label="添加设备状态" value="" disabled={!editable}
      onChange={event => {
        const key = event.target.value;
        if (roles.available.some(role => role.key === key)) setAdded({elementId: element.id, keys: [...addedKeys, key]});
      }}>
      <option value="">选择其他状态…</option>
      {roles.available.map(role => <option key={role.key} value={role.key}>{role.label}</option>)}
    </select></label>}
    {!roles.visible.length && <p className="sc-field-hint">此图元默认没有设备状态；需要时可添加。</p>}
  </section>;
}
