import React, {useMemo, useState} from 'react';
import {connectionChoices, inspectWiring, wireEnds, wireEndPosition} from './wiring.mjs';
import {primaryLeadTargets} from './primary-references.mjs';
import {voltageLabel} from './electrical-model.mjs';

function ConnectionsList({entries, numbers, selected, locate}) {
  const [limit, setLimit] = useState(30);
  return <div className="sc-wire-list">
    {entries.slice(0, limit).map(({wire, key, message}, index) => {
      const {x, y} = wireEndPosition(wire, key);
      return <button type="button" key={index} title={wire.id} aria-pressed={wire.id === selected?.id}
        onClick={() => locate(wire, key)}>
        <span>线 {numbers.get(wire.id)}{message && ' · ' + message}</span><small>({Math.round(x)}, {Math.round(y)})</small>
      </button>;
    })}
    {entries.length > limit && <button type="button" className="sc-text-button" onClick={() => setLimit(limit + 30)}>
      再显示 {Math.min(30, entries.length - limit)} 条</button>}
  </div>;
}

export function WiringInspector({scene, candidateScene = scene, selected, editable, locate, update, kindLabel, layers, retarget}) {
  const {items, wires, plain, issues, junctions} = useMemo(() => inspectWiring(scene), [scene]);
  const links = selected && junctions.get(selected.id);
  const isolated = [...junctions.values()].filter(entries => !entries.length).length;
  const numbers = useMemo(() => new Map(wires.map((item, index) => [item.id, index + 1])), [wires]);
  const wire = selected?.kind === 'wire' ? selected : null;
  const primary = wire?.primaryRef?.role === 'lead';
  const targets = useMemo(() => primary ? primaryLeadTargets(scene,wire.id,layers) : [],
    [scene,primary,wire?.id,layers]);
  const canRetarget = targets.some(t => !t.reason && t.node.id !== wire.endAnchor.elementId);
  const labelOf = anchor => {
    const target = items.get(anchor.elementId);
    const deviceName = primary && target?.primaryRef?.role === 'device' &&
      scene.elements.find(e => e.primaryRef?.role === 'deviceLabel' && e.equipmentId === target.equipmentId)?.text;
    const name = deviceName || target?.bindingSlot?.label || target?.text || kindLabel(target?.kind) || anchor.elementId;
    return name + (anchor.terminal !== undefined ? ' T' + anchor.terminal : ' ' + Number((anchor.busRatio * 100).toFixed(2)) + '%');
  };
  function assign(key, anchor) {
    const next = {...wire};
    if (anchor) next[key] = anchor;
    else delete next[key];
    update(next);
  }
  return <>
    <section className="sc-property-section">
      <h3>{wire ? '线 ' + numbers.get(wire.id) : '接线检查'} <small>· 全图已关联 {wires.length - plain.length} 条</small></h3>
      <p className="sc-field-hint">母线和分支节点可接多条线。单击组内设备或导线可单独编辑。</p>
      {junctions.size > 0 && <p className="sc-field-hint">全图 {junctions.size} 个分支节点，{isolated} 个未接线。</p>}
      {wire ? <div className="sc-wire-ends">
        {wireEnds.map(([key, label]) => {
          const anchor = wire[key], choices = connectionChoices(candidateScene, wire, key);
          return <div key={key}>
            <div><strong>{label}</strong>
              <span title={anchor?.elementId}>{anchor ? labelOf(anchor) : '未关联'}</span>
              {anchor && !primary && <button type="button" className="sc-text-button" aria-label={'解除' + label + '关联'}
                disabled={!editable} onClick={() => assign(key, null)}>解除</button>}
            </div>
            {choices.map(choice => <button type="button" disabled={!editable} key={choice.elementId}
              onClick={() => assign(key, choice)} title={choice.elementId}>
              关联{label}到 {labelOf(choice)}{choices.length > 1 && ' · ' + choice.elementId}
            </button>)}
          </div>;
        })}
        {primary && <label>改接节点
          <select aria-label="一次引线改接节点" value={wire.endAnchor.elementId}
            disabled={!editable || !canRetarget}
            onChange={e => retarget(wire.id,e.target.value)}>
            {!targets.some(t => t.node.id === wire.endAnchor.elementId) &&
              <option value={wire.endAnchor.elementId}>当前节点已隐藏</option>}
            {targets.map(({node,label,reason}) => {
              const voltage = voltageLabel(node.electrical.voltageV);
              return <option key={node.id} value={node.id} disabled={!!reason} title={reason || node.primaryRef.nodeId}>
                {label}{!label.startsWith(voltage) && ' · '+voltage} ({Math.round(node.x)}, {Math.round(node.y)}){reason && ' · '+reason}
              </option>;
            })}
          </select>
        </label>}
        {primary && editable && !canRetarget && <p className="sc-field-hint">暂无其他可改接节点。请检查电压、端子和图层。</p>}
        <p className="sc-field-hint">{primary ? '可拖动终点改接，删除引线可断开。变更后请在“一次接线模型”中核对图模同步。' :
          wire.rotation !== 0 ? '将连线角度恢复为 0° 后可关联端子。' :
          '开启吸附后，将线端拖到设备端子或母线。解除关联会保留线条位置。'}</p>
      </div> : links ? <>
        <h3>分支节点 · 已接 {links.length} 条线</h3>
        <ConnectionsList entries={links} numbers={numbers} locate={locate}/>
      </> : <p className="sc-field-hint">选择导线可添加分支节点、插入设备或整理路线。也可将图元直接拖到线段上。</p>}
    </section>
    <section className="sc-property-section">
      <h3>待核对 {issues.length} 项</h3>
      {issues.length ? <ConnectionsList entries={issues} numbers={numbers} selected={wire} locate={locate} /> :
        <p className="sc-field-hint">{wires.length === plain.length ? '当前没有已关联的连线。' : '未发现悬空、错位或共接问题。'}</p>}
    </section>
    {!!plain.length && <details className="sc-property-section sc-plain-wires">
      <summary>未关联的线条 · {plain.length} 条</summary>
      <p className="sc-field-hint">包含辅助线和旧图线条。位置重合时，可在上方逐端确认关联。</p>
      <ConnectionsList selected={wire} numbers={numbers} locate={locate} entries={plain.map(wire =>
        ({wire, key: 'startAnchor'}))} />
    </details>}
  </>;
}
