import React, {useMemo, useState} from 'react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {defaultArrayOptions, previewArrayCopy} from './array-copy.mjs';
import './array-copy.css';

const coordinates = box => [box.left, box.top].map(value => Number(value.toFixed(2))).join('，');

function ArrayPreview({scene, preview}) {
  const {info, candidate, rows, errors, ids} = preview;
  const boxes = info ? [info.box, ...rows.map(r => r.box)] : [];
  const left = Math.min(0, ...boxes.map(b => b.left)), top = Math.min(0, ...boxes.map(b => b.top));
  const width = Math.max(scene.width, ...boxes.map(b => b.right)) - left;
  const height = Math.max(scene.height, ...boxes.map(b => b.bottom)) - top;
  const pad = Math.max(width, height) * .025;
  return <section className="sc-array-preview" aria-label="间隔排列预览">
    <div className="sc-array-key">
      <strong>排列预览</strong>
      <span className="is-original">原件</span><span>副本</span>
      {errors.length > 0 && <span className="is-error">冲突</span>}
      <small>{scene.width} × {scene.height}</small>
    </div>
    <svg className="sc-array-canvas" role="img" aria-label={`原件和 ${rows.length} 个间隔副本的位置`}
      viewBox={`${left - pad} ${top - pad} ${width + 2 * pad} ${height + 2 * pad}`}>
      <SceneSvg scene={candidate ?? scene} />
      {boxes.map((box, i) => <rect key={i} className={!i ? 'is-original' : rows[i - 1].issue ? 'is-error' : ''}
        x={box.left} y={box.top} width={Math.max(1, box.width)} height={Math.max(1, box.height)}
        stroke="currentColor" fill="currentColor" fillOpacity=".075" strokeWidth="1.5"
        vectorEffect="non-scaling-stroke" pointerEvents="none" />)}
    </svg>
    <div className="sc-array-report" role="status" aria-live="polite">
      {errors.length ? <strong className="is-error">{errors[0]}{errors.length > 1 ? `（共 ${errors.length} 项）` : ''}</strong>
        : <span>新增 {ids.length} 个图元，画面共 {scene.elements.length + ids.length} / 2000 个
          {preview.overlap && <b> · 相邻间隔的外框重叠</b>}</span>}
    </div>
    {rows.length > 0 && <div className="sc-array-list" tabIndex={0} role="region" aria-label="副本检查结果">
      <table><thead><tr><th>副本</th><th>编号</th><th>左上角坐标</th><th>检查</th></tr></thead>
        <tbody>{rows.map(row => <tr key={row.index} className={row.issue ? 'is-error' : ''}>
          <td>{row.index}</td><td>{row.numbers.join('、') || '—'}</td>
          <td>{coordinates(row.box)}</td><td>{row.issue || '通过'}</td>
        </tr>)}</tbody>
      </table>
    </div>}
  </section>;
}

export function ArrayCopyDialog({scene, ids, onClose, onApply}) {
  const [options, setOptions] = useState(() => defaultArrayOptions(scene, ids));
  const update = fields => setOptions(current => ({...current, ...fields}));
  const preview = useMemo(() => previewArrayCopy(scene, ids, options), [scene, ids, options]);
  const {info, errors} = preview;
  const hasGroupedSlots = info?.elements.some(e => e.groupId && e.bindingSlot);
  const [includeSource, setIncludeSource] = useState(() => !!hasGroupedSlots && !info.elements.some(e => e.binding));
  function apply() {
    if (errors.length) return;
    const selected = includeSource ? [...info.elements.map(e => e.id), ...preview.ids] : preview.ids;
    onApply({scene: preview.candidate, ids: selected});
  }
  const increment = options.numbering !== 'none';
  const number = (name, label, min, max, step = 1) => <label>{label}
    <input type="number" name={name} data-array-field={name} required min={min} max={max} step={step}
      value={Number.isFinite(options[name]) ? options[name] : ''}
      onChange={event => update({[name]: event.target.valueAsNumber})} />
  </label>;
  return <div className="sc-array-dialog">
    <EditorDialog title="间隔复制" onClose={onClose} action="应用复制" disabled={errors.length > 0}
      onSubmit={apply}>
      <div className="sc-array-body">
        <section className="sc-array-settings" aria-label="间隔复制参数">
          <h3>等距排列 {info && <small>选中 {info.elements.length} 个图元</small>}</h3>
          <div className="sc-array-fields">
            {number('total', '总数（含原件）', 2, 2000)}
            <button className="sc-array-quick" type="button" onClick={() => update({total: 12})}>设为 12 回</button>
            {number('dx', '水平步距', -10000, 10000, 'any')}
            {number('dy', '垂直步距', -10000, 10000, 'any')}
          </div>
          <p>正数向右或向下，负数向左或向上。</p>
          <h3>间隔编号</h3>
          {info?.numbers.length ? <p>按文字开头的编号 {info.numbers.join('、')} 同步递增，原件不变。</p>
            : <label>编号方式<select data-array-field="numbering" value={options.numbering}
              onChange={event => update({numbering: event.target.value})}>
              <option value="none">不编号</option>
              <option value="add">在每个副本下方加编号</option>
            </select></label>}
          {increment && <div className="sc-array-fields sc-array-serial">
            {number('start', '首个副本起值', 0, 999999999999)}
            {number('step', '步长', -999999999999, 999999999999)}
            {number('digits', '最少位数', 1, 12)}
          </div>}
          {!!info?.external && <>
            <h3>外部接线</h3>
            {!!info.busEnds && <label className="sc-array-check"><input type="checkbox" data-array-field="reconnectBus"
              checked={options.reconnectBus} onChange={event => update({reconnectBus: event.target.checked})} />
              沿原母线接线（{info.busEnds} 处）</label>}
            <p>每个副本断开 {info.external - (options.reconnectBus ? info.busEnds : 0)} 个外部端点，内部接线保留。</p>
          </>}
          {hasGroupedSlots && <label className="sc-array-check"><input type="checkbox" checked={includeSource}
            onChange={event => setIncludeSource(event.target.checked)}/>复制后同时选中原件，便于整批改绑</label>}
          <p className="sc-array-note">每个副本单独成组，保留绑定槽。点位、状态、设备和画面跳转需重新关联。</p>
        </section>
        <ArrayPreview scene={scene} preview={preview} />
      </div>
    </EditorDialog>
  </div>;
}
