import React, {useEffect, useState} from 'react';
import './list-pager.css';
import {listPage} from './list-page.mjs';
export function useListPage(items, scope) {
  const [requested, setRequested] = useState(1);
  useEffect(() => setRequested(1), [scope]);
  return {...listPage(items, requested), setPage: setRequested};
}
export function ListPager({value, label, disabled = false}) {
  if (value.total <= 100) return null;
  return <nav className="pc-list-pager" aria-label={label}>
    <button type="button" disabled={disabled || value.page <= 1} onClick={() => value.setPage(value.page - 1)}>上一页</button>
    <span>第 {value.page} / {value.pages} 页 · 共 {value.total} 条</span>
    <button type="button" disabled={disabled || value.page >= value.pages} onClick={() => value.setPage(value.page + 1)}>下一页</button>
  </nav>;
}
