import React, {useEffect,useState} from 'react';
import {CaretLeft,CaretRight,CaretLineLeft,CaretLineRight} from '@phosphor-icons/react';
import './table-pagination.css';

export function TablePagination({pageNumber=1,pageSize=50,totalCount=null,totalPages=1,loading=false,disabled,onPage,onPageSize,label="表格分页",itemLabel="点",unknownText,hasNext,canLocateUncounted=false,cursorOnly=false}) {
  const [target,setTarget]=useState(''),[error,setError]=useState('');
  useEffect(()=>{setTarget('');setError('');},[pageNumber,pageSize,totalCount]);
  const known=Number.isSafeInteger(totalCount),count=known?totalCount:0,empty=known&&count===0;
  const start=empty?0:(pageNumber-1)*pageSize+1,end=Math.min(pageNumber*pageSize,count);
  function jump(){
    if(disabled||empty)return;
    const value=target.trim(),number=Number(value);
    if(!/^[0-9]+$/.test(value)||!Number.isSafeInteger(number)||number<1||(known&&number>totalPages)){setError(known?`请输入 1–${totalPages} 的页码。`:'请输入大于零的整数页码。');return;}
    setError('');onPage(number);
  }
  return <nav className="pc-table-pagination" aria-label={label}>
    <span className="pc-table-page-total">{known?`共 ${count.toLocaleString('zh-CN')} ${itemLabel}`:unknownText|| (loading?'读取中…':'点表未读取')}<span className="pc-table-page-range">{known&&!empty?`${start.toLocaleString('zh-CN')}–${end.toLocaleString('zh-CN')}`:''}</span></span>
    <div className="pc-table-page-controls">
      {onPageSize&&<select aria-label="每页条数" value={pageSize} disabled={disabled} onChange={event=>onPageSize(Number(event.target.value))}>{[10,20,50,100].map(size=><option key={size} value={size}>{size} 条/页</option>)}</select>}
      <div className="pc-table-page-navigation" role="group" aria-label="翻页">
        <button type="button" className="pc-table-page-edge" aria-label="首页" title="首页" disabled={disabled||pageNumber<=1||empty} onClick={()=>onPage(1)}><CaretLineLeft size={16}/><span>首页</span></button>
        <button type="button" aria-label="上一页" title="上一页" disabled={disabled||pageNumber<=1||empty} onClick={()=>onPage(pageNumber-1)}><CaretLeft size={16}/></button>
        <span aria-live="polite">{known?`第 ${pageNumber} / ${totalPages} 页`:`第 ${pageNumber} 页`}</span>
        <button type="button" aria-label="下一页" title="下一页" disabled={disabled||empty||(known?pageNumber>=totalPages:!hasNext)} onClick={()=>onPage(pageNumber+1)}><CaretRight size={16}/></button>
        {!cursorOnly&&<button type="button" className="pc-table-page-edge" aria-label="末页" title="末页" disabled={disabled||empty||(known?pageNumber>=totalPages:!canLocateUncounted)} onClick={()=>onPage('last')}><CaretLineRight size={16}/><span>末页</span></button>}
      </div>
      {!cursorOnly&&<div className="pc-table-page-jump" role="group" aria-label="跳至指定页">
        <span>跳至</span><input type="text" inputMode="numeric" pattern="[0-9]*" aria-label="跳转页码" aria-invalid={!!error} maxLength={10} placeholder="页码" value={target} disabled={disabled||empty||(!known&&!canLocateUncounted)} onChange={event=>{setTarget(event.target.value);setError('');}} onKeyDown={event=>{if(event.key==='Enter'){event.preventDefault();jump();}}}/><span>页</span><button type="button" disabled={disabled||empty||(!known&&!canLocateUncounted)||!target.trim()} onClick={jump}>跳转</button>
      </div>}
    </div>
    {error&&<p className="pc-table-page-error" role="alert">{error}</p>}
  </nav>;
}
