import React, {useEffect, useMemo, useRef, useState} from 'react';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {EditorDialog} from './ComponentPanels.jsx';
import {applyBayBindings, bayLines, previewBayBindings} from './bay-bindings.mjs';
import './bay-bindings.css';

const pageSize = 20;

export function BayBindingDialog({scene, ids, editableIds, choices, loaded, busy, search, onSearch,
  more, onLoad, onClose, onApply, error}) {
  const [source, setSource] = useState(''), [active, setActive] = useState(0);
  const [allowShared, setAllowShared] = useState(false), [failure, setFailure] = useState('');
  const input = useRef(null), activeRow = useRef(null);
  useEffect(() => {input.current?.focus();}, []);

  const ready = loaded && !busy;
  const options = useMemo(() => ({ids, editableIds, choices, loaded:ready, source, allowShared}),
    [ids, editableIds, choices, ready, source, allowShared]);
  const preview = useMemo(() => {
    try {return previewBayBindings(scene, options);}
    catch (reason) {return {rows:[], error:reason.message};}
  }, [scene, options]);
  const {rows, bays, invalid, changed, clearedStates, shared, candidate, pointCount} = preview;
  const added = rows.filter(row => row.changed && row.elements.every(e => !e.binding)).length;
  const replacedStates = rows.filter(row => row.replacesStates).length;
  const current = Math.max(0, Math.min(active, rows.length - 1));
  const page = Math.floor(current / pageSize) + 1;
  const pages = Math.ceil(rows.length / pageSize);
  const alert = failure || error || preview.error;
  useEffect(() => {
    activeRow.current?.scrollIntoView?.({block:'nearest'});
  }, [current]);

  function edit(value, index = 0) {
    setSource(value);
    setActive(index);
    setAllowShared(false);
    setFailure('');
  }
  function fill(value) {
    if (!value || !ready) return;
    const lines = bayLines(source);
    lines[current] = value;
    edit(lines.join('\n'), Math.min(current + 1, rows.length - 1));
  }
  function apply() {
    try {onApply(applyBayBindings(scene, options));}
    catch (reason) {setFailure(reason.message || '未能应用间隔绑定。');}
  }

  return <EditorDialog title="跨间隔批量改绑" onClose={onClose} onSubmit={apply}
    disabled={!ready || !candidate} action="应用全部改绑">
    <div className="sc-bays">
      <div className="sc-bays-inputs">
        <label>按行粘贴映射 · 节点 ID，点 ID
          <textarea ref={input} rows={4} spellCheck={false} wrap="off" value={source}
            aria-label="间隔点位映射" aria-describedby="sc-bay-format"
            placeholder={'node-1,point-01\nnode-1,point-02'} onChange={event => edit(event.target.value)}/>
          <small id="sc-bay-format">每槽一行，按间隔从上到下、从左到右排列。用英文逗号或制表符分隔。
            断路器、隔离开关等可追加两列「分位值、合位值」，请按实际极性填写。</small>
        </label>
        <div className="sc-bays-directory">
          <div className="sc-bays-search">
            <label>授权点目录
              <input type="search" maxLength={128} value={search} placeholder="搜索点名或 ID"
                onChange={event => {setFailure(''); onSearch(event.target.value);}}
                onKeyDown={event => {
                  if (event.key === 'Enter' && !event.nativeEvent.isComposing) {
                    event.preventDefault();
                    if (!busy) onLoad(false);
                  }
                }}/>
            </label>
            <button type="button" disabled={busy} onClick={() => onLoad(false)}>读取目录</button>
            {more && <button type="button" disabled={!ready} onClick={() => onLoad(true)}>读取更多</button>}
          </div>
          <label>填入第 {current + 1} 行
            <select value="" disabled={!ready || !rows.length} onChange={event => fill(event.target.value)}>
              <option value="">选择点位及来源节点</option>
              {ready && choices.slice(-50).flatMap(point => point.nodes.map(node => {
                const pair = `${node},${point.pointId}`;
                return <option key={pair} value={pair}>{point.name} · {pair}</option>;
              }))}
            </select>
          </label>
          <small role="status">{busy ? '正在读取授权点目录…' : ready
            ? `按当前目录的 ${choices.length} 个点核对${choices.length > 50 ? '，下拉框列出末 50 个点' : ''}。`
            : '请读取授权目录，所有映射须在同一批目录结果中核对。'}</small>
        </div>
      </div>
      {alert && <div role="alert" className="sc-bays-error">{alert}</div>}
      {rows.length > 0 && <>
        <div className="sc-bays-summary" role="status">
          <strong>{bays} 个间隔 · {rows.length} 个槽</strong>
          <span>新增 {added} · 替换 {changed - added} · 待处理 {invalid}{pointCount !== undefined && ` · 全图 ${pointCount} 个来源点`}</span>
          {invalid > 0 && <button type="button" onClick={() => setActive(rows.findIndex(row => !!row.issue))}>定位首项</button>}
        </div>
        {shared > 0 && <label className="sc-bays-reuse">
          <input type="checkbox" checked={allowShared} onChange={event => setAllowShared(event.target.checked)}/>
          确认 {shared} 个槽涉及跨槽共用来源点
        </label>}
        {clearedStates > 0 && <div className="sc-bays-warning">其中 {clearedStates} 个槽更换来源后将清除原状态映射，请重新核对状态含义。</div>}
        {replacedStates > 0 && <div className="sc-bays-warning">将用表中分合值替换 {replacedStates} 个槽的原状态映射，含原文字和颜色。</div>}
        <div className="sc-bays-list" key={page}>
          <table aria-label="间隔改绑预览">
            <thead><tr><th>行号</th><th>间隔与编号</th><th>绑定槽</th><th>改绑前</th><th>改绑后</th><th>核对结果</th></tr></thead>
            <tbody>{rows.slice((page - 1) * pageSize, page * pageSize).map(row =>
              <tr key={row.index} data-current={row.index === current} ref={row.index === current ? activeRow : null}>
                <td><button type="button" aria-label={`选择第 ${row.index + 1} 行填入点位`}
                  aria-pressed={row.index === current} onClick={() => setActive(row.index)}>{row.index + 1}</button></td>
                <td>间隔 {row.bay}<small>{row.name}</small></td>
                <td>{row.slot.label}<small>{row.slot.key} · {row.slot.property === 'state' ? '状态' : '数值'}
                  {row.slot.unit && ` · ${row.slot.unit}`}{row.elements.length > 1 && ` · ${row.elements.length} 图元`}</small></td>
                <td>{row.before.join(' / ')}</td>
                <td>{row.target ? [row.target.nodeId,row.target.pointId].join(',') : row.input.length > 390 ? '输入行过长' : row.input || '—'}
                  {row.point && <small>{row.point.name}</small>}
                  {row.target?.states && <small>分位 {row.target.states[0].value} · 合位 {row.target.states[1].value}</small>}</td>
                <td className={row.issue ? 'sc-bays-error' : ''}>{row.issue || (row.changed ? '可改绑' : '保持原绑定')}
                  {row.replacesStates && <small>替换原状态映射</small>}
                  {row.clearsStates && <small>清除原状态映射</small>}{row.shared && allowShared && <small>已确认共用</small>}</td>
              </tr>)}</tbody>
          </table>
        </div>
        {pages > 1 && <TablePagination label="改绑预览分页" itemLabel="项" pageNumber={page} pageSize={pageSize}
          totalCount={rows.length} totalPages={pages} onPage={n => setActive(((n === 'last' ? pages : n) - 1) * pageSize)}/>}
      </>}
    </div>
  </EditorDialog>;
}
