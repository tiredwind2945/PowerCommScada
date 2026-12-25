import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {EditorDialog} from './ComponentPanels.jsx';
import {applyTextReplacements, previewTextReplacements, textLimit} from './paint-tools.mjs';
import './paint-tools.css';

const pageSize = 20;

export function TextReplaceDialog({scene, ids, editableIds, onClose, onApply}) {
  const query = useRef(null), selectAll = useRef(null), errorId = useId();
  const [selectionOnly, setSelectionOnly] = useState(ids.length > 0);
  const [find, setFind] = useState(''), [replace, setReplace] = useState('');
  const [excluded, setExcluded] = useState(() => new Set());
  const [page, setPage] = useState(1), [failure, setFailure] = useState('');
  const options = useMemo(() => ({find, replace, editableIds, ids:selectionOnly ? ids : null}),
    [find, replace, editableIds, ids, selectionOnly]);
  const tooLong = find.length > textLimit || replace.length > textLimit;
  const {rows, occurrences, skipped} = useMemo(() => tooLong ? {rows:[], occurrences:0, skipped:0}
    : previewTextReplacements(scene, options), [scene, options, tooLong]);
  const chosen = rows.filter(row => !excluded.has(row.id));
  const overflow = chosen.filter(row => row.after === null).length;
  const pages = Math.max(1, Math.ceil(rows.length / pageSize));
  const current = Math.min(page, pages);
  const shown = rows.slice((current - 1) * pageSize, current * pageSize);
  const error = tooLong ? '查找和替换文字各限 512 个字符。'
    : overflow ? `已选的 ${overflow} 项超过 512 个字符，请缩短替换内容或取消勾选。` : failure;
  const unchanged = find === replace;
  const all = rows.length > 0 && chosen.length === rows.length;

  useEffect(() => {query.current?.focus();}, []);
  useEffect(() => {
    if (selectAll.current) selectAll.current.indeterminate = chosen.length > 0 && !all;
  }, [chosen.length, all, current]);

  function resetMatches() {
    setFailure('');
    setExcluded(new Set());
    setPage(1);
  }
  function toggle(id) {
    setFailure('');
    setExcluded(previous => {
      const next = new Set(previous);
      if (!next.delete(id)) next.add(id);
      return next;
    });
  }
  function submit() {
    try {
      onApply(applyTextReplacements(scene, options, chosen.map(row => row.id)));
    } catch (reason) {
      setFailure(reason.message || '替换失败，画面未修改。');
    }
  }

  return <EditorDialog title="查找替换" onClose={onClose} onSubmit={submit}
    action={`替换选中（${chosen.length}）`} disabled={!chosen.length || unchanged || !!error}>
    <div className="sc-replace">
      <div className="sc-replace-fields" onKeyDown={event => {
        if (event.key === 'Enter' && event.target.tagName === 'INPUT' && !event.nativeEvent.isComposing) event.preventDefault();
      }}>
        <label>查找文字<input ref={query} value={find} placeholder="输入要查找的原文" autoComplete="off"
          aria-invalid={find.length > textLimit} aria-describedby={find.length > textLimit ? errorId : undefined}
          onChange={event => {setFind(event.target.value); resetMatches();}}/></label>
        <label>替换为<input value={replace} placeholder="留空删除匹配文字" autoComplete="off"
          aria-invalid={replace.length > textLimit || !!overflow} aria-describedby={error ? errorId : undefined}
          onChange={event => {setReplace(event.target.value); setFailure('');}}/></label>
        <label>查找范围<select value={selectionOnly ? 'selection' : 'scene'} onChange={event => {
          setSelectionOnly(event.target.value === 'selection'); resetMatches();
        }}>
          <option value="scene">全图</option>
          <option value="selection" disabled={!ids.length}>当前选区</option>
        </select></label>
      </div>
      <div className="sc-replace-summary" role="status">
        {!find ? '仅查找可编辑的普通文字，区分大小写。'
          : tooLong ? null : !rows.length ? '没有匹配的可编辑文字。'
          : `匹配 ${rows.length} 个文字图元，共 ${occurrences} 处。已选 ${chosen.length} 项。`}
        {skipped > 0 && ` 已跳过 ${skipped} 个锁定、隐藏或有关联的图元。`}
        {rows.length > 0 && unchanged && ' 替换内容与原文相同。'}
      </div>
      {error && <div className="sc-replace-error" id={errorId} role="alert">{error}</div>}
      {!!rows.length && <>
        <div className="sc-replace-list" key={current}>
          <table aria-label="文字替换预览">
            <thead><tr>
              <th scope="col"><input ref={selectAll} type="checkbox" aria-label="选择所有页的匹配文字"
                checked={all} onChange={() => {setFailure(''); setExcluded(new Set(all ? rows.map(r => r.id) : []));}}/></th>
              <th scope="col">位置（X，Y）</th><th scope="col">替换前</th><th scope="col">替换后</th><th scope="col">处数</th>
            </tr></thead>
            <tbody>{shown.map((row, index) => <tr key={row.id} data-selected={!excluded.has(row.id)}>
              <td><input type="checkbox" aria-label={`选择第 ${(current - 1) * pageSize + index + 1} 项`}
                checked={!excluded.has(row.id)} onChange={() => toggle(row.id)}/></td>
              <td>{Number(row.x.toFixed(2))}，{Number(row.y.toFixed(2))}</td>
              <td>{row.before}</td>
              <td>{row.after === null ? <span className="sc-replace-error">超过 512 个字符</span>
                : row.after || <em>清空文字</em>}</td>
              <td>{row.count}</td>
            </tr>)}</tbody>
          </table>
        </div>
        {pages > 1 && <TablePagination label="替换预览分页" itemLabel="项" pageSize={pageSize}
          pageNumber={current} totalPages={pages} totalCount={rows.length} onPage={n => setPage(n === 'last' ? pages : n)}/>}
      </>}
    </div>
  </EditorDialog>;
}
