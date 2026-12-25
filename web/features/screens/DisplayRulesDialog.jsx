import React, {useMemo, useState} from 'react';
import {referenceKey} from '../data/model.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {kinds, validateScene} from './model.mjs';
import {statusRoles} from './state-config.mjs';
import {conditionBinding, displayEffects, displayOperators, previewDisplayRules, validateDisplayRules} from './display-rules.mjs';
import './display-rules.css';

const symbols = new Map(kinds.map(k => [k.kind,k.label]));
const channels = [{key:'primary',label:'主绑定'}, ...statusRoles];
const bound = (e, key) => key === 'primary' ? e.binding : e.statusBindings?.[key];
const firstSource = e => channels.find(item => bound(e,item.key))?.key;
const symbolName = e => (e.text || e.bindingSlot?.label || symbols.get(e.kind)) + ' · ' + (e.binding?.pointId || e.id);
const defaultCondition = (element, owner) => {
  const source = firstSource(owner) || 'primary', numeric = bound(owner,source)?.property === 'value';
  return {...(owner.id === element.id ? {} : {elementId:owner.id}), source, op:numeric ? 'gt' : 'eq', value:numeric ? '0' : '1'};
};

function ConditionRow({index, condition, element, owners, byId, set, remove, last}) {
  const owner = byId.get(condition.elementId || element.id);
  const binding = bound(owner,condition.source);
  const options = channels.filter(c => bound(owner,c.key) || c.key === condition.source);
  const prefix = '条件 ' + (index + 1) + ' ';
  const available = owners.includes(owner) ? owners : [...owners,owner];
  return <div className="sc-display-condition">
    <label>来源图元<select aria-label={prefix + '来源图元'} value={owner.id}
      onChange={e => set(defaultCondition(element,byId.get(e.target.value)))}>
      {available.map(item => <option key={item.id} value={item.id}>
        {item.id === element.id ? '当前图元' : symbolName(item)}</option>)}
    </select></label>
    <label>绑定来源<select aria-label={prefix + '绑定来源'} value={condition.source}
      onChange={e => set({...condition,source:e.target.value})}>
      {options.map(({key,label}) => <option key={key} value={key}>{label} · {bound(owner,key)?.pointId || '未绑定'}</option>)}
    </select></label>
    <label>比较方式<select aria-label={prefix + '比较方式'} value={condition.op}
      onChange={e => set({...condition,op:e.target.value})}>
      {Object.entries(displayOperators).map(([key,label]) => <option key={key} value={key}>{label}</option>)}
    </select></label>
    <label>比较值{binding?.unit && ' / ' + binding.unit}<input aria-label={prefix + '比较值'}
      value={condition.value} maxLength={64} onChange={e => set({...condition,value:e.target.value})}
      list={binding?.states?.length ? 'sc-display-values-' + index : undefined}/>
      {binding?.states?.length > 0 && <datalist id={'sc-display-values-' + index}>
        {binding.states.map(s => <option key={s.value} value={s.value}>{s.label}</option>)}
      </datalist>}
    </label>
    <button type="button" aria-label={'删除条件 ' + (index + 1)} disabled={last} onClick={remove}>删除</button>
  </div>;
}

const sampleTypes = {number:'数值',singlePoint:'单点',doublePoint:'双点',enumeration:'枚举',text:'文本'};
const sampleStates = {singlePoint:['true','false'],doublePoint:['on','off','intermediate','indeterminate']};
function Trial({element, byId}) {
  const [samples, setSamples] = useState(new Map());
  const bindings = new Map();
  let missing = false;
  for (const rule of element.displayRules) for (const condition of rule.conditions) {
    const binding = conditionBinding(element,byId,condition);
    if (binding) bindings.set(referenceKey(binding),binding); else missing = true;
  }
  const {index,display} = previewDisplayRules(element,byId,samples);
  const summary = display.unknown ? '规则 ' + (index + 1) + ' 待确认，保留原图元'
    : index < 0 ? '未命中，' + (display.hidden ? '隐藏图元' : '保留原图元')
    : '命中规则 ' + (index + 1) + ' · ' + (display.hidden ? '隐藏图元' : display.text || (display.highlight ? '高亮边框' : '显示图元'));
  const update = (key, value) => setSamples(previous => new Map(previous).set(key,value));
  return <section className="sc-display-trial" aria-label="本地试算">
    <div className="sc-display-tools"><strong>本地试算</strong>
      <output aria-live="polite">{display.color && <i style={{backgroundColor:display.color}}/>}{summary}</output>
      <button type="button" onClick={() => setSamples(new Map())}>清空模拟值</button>
    </div>
    {missing && <p role="status">部分条件没有绑定点位，按未知处理。</p>}
    {[...bindings].map(([key, binding]) => {
      const sample = samples.get(key) || {kind:binding.property === 'state' ? 'singlePoint' : 'number',value:''};
      const name = binding.nodeId + ' / ' + binding.pointId;
      const valueProps = {'aria-label':'模拟值 ' + name,value:sample.value,
        onChange:e => update(key,{...sample,value:e.target.value})};
      return <div key={key} className="sc-display-sample">
        <span title={name}>{name}{binding.unit && ' · ' + binding.unit}</span>
        <select aria-label={'模拟类型 ' + name} value={sample.kind} onChange={e => update(key,{kind:e.target.value,value:''})}>
          {Object.entries(sampleTypes).map(([k,v]) => <option key={k} value={k}>{v}</option>)}
        </select>
        {sampleStates[sample.kind] ? <select {...valueProps}><option value="">未知</option>
          {sampleStates[sample.kind].map(v => <option key={v} value={v}>{v}</option>)}</select>
          : <input {...valueProps} placeholder="留空表示未知" maxLength={64}/>}
      </div>;
    })}
  </section>;
}

export function DisplayRulesDialog({scene, element, onClose, onApply}) {
  const byId = useMemo(() => new Map(scene.elements.map(e => [e.id,e])), [scene]);
  const owners = useMemo(() => [element, ...scene.elements.filter(e => e.id !== element.id && firstSource(e))], [scene,element]);
  const nextCondition = () => defaultCondition(element,firstSource(element) ? element : owners[1] || element);
  const create = () => ({match:'all',conditions:[nextCondition()],effect:'highlight',color:'#2563eb',text:''});
  const [rules, setRules] = useState(() => element.displayRules || [create()]);
  const [active, select] = useState(0), [failure, fail] = useState('');
  const rule = rules[active], error = rules.length ? validateDisplayRules(rules,byId) : '';
  const replace = list => {fail('');setRules(list);};
  const patch = change => replace(rules.map((r,i) => i === active ? {...r,...change} : r));
  function move(offset) {
    const list = rules.slice();
    list.splice(active,1);list.splice(active + offset,0,rule);
    replace(list);select(active + offset);
  }
  function remove() {
    replace(rules.filter((_,i) => i !== active));select(Math.max(0,active - 1));
  }
  function apply() {
    const next = {...scene,elements:scene.elements.map(item => {
      if (item.id !== element.id) return item;
      const copy = {...item};
      if (rules.length) copy.displayRules = rules;
      else delete copy.displayRules;
      return copy;
    })};
    try {
      const errors = validateScene(next);
      if (errors.length) throw new Error(errors[0]);
      onApply(next);
    } catch (e) {fail(e.message);}
  }
  return <EditorDialog title="多条件动态显示" onSubmit={apply} onClose={onClose}
    description="按顺序应用第一条命中的规则。若数据缺失或品质异常导致结果无法确定，保留原图元并标记未知。"
    action={rules.length ? '应用显示规则' : '清除显示规则'} disabled={!!error || !rules.length && !element.displayRules}>
    <div className="sc-display-rules">
      <section aria-label="规则顺序">
        <button type="button" disabled={rules.length >= 8} onClick={() => {replace([...rules,create()]);select(rules.length);}}>添加规则</button>
        {rules.map((r,i) => <button key={i} type="button" onClick={() => select(i)} aria-pressed={active === i}>
          <strong>规则 {i+1}</strong><span>{displayEffects[r.effect]}</span>
          <small>{r.conditions.length} 项 · {r.match === 'all' ? '全部满足' : '任一满足'}</small>
        </button>)}
      </section>
      {rule ? <div>
        <div className="sc-display-tools">
          <strong>规则 {active + 1}</strong>
          <select aria-label="匹配方式" value={rule.match} onChange={e => patch({match:e.target.value})}>
            <option value="all">全部满足</option><option value="any">任一满足</option>
          </select>
          <button type="button" disabled={!active} onClick={() => move(-1)}>上移</button>
          <button type="button" disabled={active === rules.length-1} onClick={() => move(1)}>下移</button>
          <button type="button" onClick={remove}>删除规则</button>
        </div>
        {rule.conditions.map((c,i) => <ConditionRow key={i} {...{element,owners,byId}} condition={c} index={i}
          last={rule.conditions.length === 1} set={next => patch({conditions:rule.conditions.map((v,j) => i === j ? next : v)})}
          remove={() => patch({conditions:rule.conditions.filter((_,j) => i !== j)})}/>)}
        <div className="sc-display-tools">
          <button type="button" disabled={rule.conditions.length >= 8}
            onClick={() => patch({conditions:[...rule.conditions,nextCondition()]})}>添加条件</button>
          <span>按原值比较。单点用 1 或 0，双点用 on 或 off，枚举用编码。大小比较仅用于数值。</span>
        </div>
        <div className="sc-display-effect">
          <label>命中效果<select aria-label="命中效果" value={rule.effect} onChange={e => patch({effect:e.target.value})}>
            {Object.entries(displayEffects).map(([key,label]) => <option key={key} value={key}>{label}</option>)}
          </select></label>
          {['label','highlight'].includes(rule.effect) && <label>颜色<input type="color" value={rule.color} onChange={e => patch({color:e.target.value})}/></label>}
          {rule.effect === 'label' && <label>标签文字<input value={rule.text} maxLength={64} onChange={e => patch({text:e.target.value})}/></label>}
        </div>
        {rules.some(r => r.effect === 'show') && <p>存在“仅命中时显示”规则，全部未命中时隐藏图元。</p>}
        <Trial element={{...element,displayRules:rules}} byId={byId}/>
      </div> : <p>应用后图元将恢复为无条件显示。</p>}
    </div>
    {(error || failure) && <p className="sc-error" role="alert">{error || failure}</p>}
  </EditorDialog>;
}
