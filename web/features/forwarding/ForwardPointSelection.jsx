import React, {useEffect, useMemo, useRef, useState} from 'react';
import {pointLabels, sourceEligibility} from './model.mjs';
import './forward-point-selection.css';

const PAGE_SIZE = 20;

function PointPager({label, page, totalPages, count, busy, hasNext, onPrevious, onNext, onJump}) {
  const [input, setInput] = useState(String(page));
  useEffect(() => setInput(String(page)), [page, totalPages]);
  const destination = /^\d+$/.test(input) ? Number(input) : 0;
  const valid = Number.isSafeInteger(destination) && destination >= 1 && destination <= totalPages;
  return <div className="fps-pages" aria-label={`${label}分页`}>
    <span>{count != null && <>共 {count} 点 · </>}第 {page}{totalPages != null && <> / {totalPages}</>} 页</span>
    <div className="fps-page-actions"><button type="button" disabled={busy || page <= 1} onClick={onPrevious}>上一页{label === '已选点' ? '已选点' : ''}</button><button type="button" disabled={busy || !hasNext} onClick={onNext}>下一页{label === '已选点' ? '已选点' : ''}</button></div>
    <form className="fps-jump" onSubmit={event => {event.preventDefault(); if (!busy && valid && destination !== page) onJump(destination);}}>
      <label>跳至 <input aria-label={`${label}跳转页码`} type="text" inputMode="numeric" maxLength="6" value={input} disabled={busy || totalPages == null} onChange={event => setInput(event.target.value)}/> 页</label><button type="submit" disabled={busy || !valid || destination === page}>跳转</button>
    </form>
  </div>;
}

// This view edits the same draft as the target card; saving remains with the parent.
export function ForwardPointSelection({selected, mappings, points, knownPoints, editable, busy, sourceReady, rcdPending, pointCursor, sourceTrail, sourceIndex, onSourceJump, onRetryIndex, pointSearch, onPointSearch, onSearch, onPrevious, onNext, onAdd, onAll, onAddPage, onRemovePage, onRemove, renderAddress, onDone, onToggleMapping, canEnableMapping}) {
  const [tab, setTab] = useState('sources');
  const [mappingSearch, setMappingSearch] = useState('');
  const [mappingPage, setMappingPage] = useState(0);
  const sourceList = useRef(null), mappingList = useRef(null);
  const pointNames = useMemo(() => new Map(knownPoints.map(point => [point.id, point])), [knownPoints]);
  const selectedPoints = useMemo(() => new Set(mappings.map(mapping => mapping.sourcePointId)), [mappings]);
  const selectable = points.filter(point => point.sourceKind !== 'calculated' && sourceEligibility(point, selected.nodeId).eligible);
  const unselectedCount = selectable.filter(point => !selectedPoints.has(point.id)).length;
  const selectedPageCount = points.filter(point => selectedPoints.has(point.id)).length;
  const filteredMappings = useMemo(() => {
    const query = mappingSearch.trim().toLocaleLowerCase();
    if (!query) return mappings;
    return mappings.filter(mapping => [mapping.sourcePointId, pointNames.get(mapping.sourcePointId)?.name, mapping.iec104Address?.ioa, mapping.udpAddress?.key, mapping.udpAddress?.monitorIndex].some(value => String(value ?? '').toLocaleLowerCase().includes(query)));
  }, [mappings, mappingSearch, pointNames]);
  const currentPage = Math.min(mappingPage, Math.max(0, Math.ceil(filteredMappings.length / PAGE_SIZE) - 1));
  useEffect(() => { if (sourceList.current) sourceList.current.scrollTop = 0; }, [points]);
  useEffect(() => { if (mappingList.current) mappingList.current.scrollTop = 0; }, [currentPage, mappingSearch]);
  const locked = busy || rcdPending;
  return <section className="fps-page" aria-label="选择转发点">
    <header className="fps-heading"><button type="button" className="fps-back" onClick={onDone} disabled={locked}>← 返回转发配置</button><div className="fps-context"><span className="fps-target-name" title={selected.name}>{selected.name}</span><span>已选 {mappings.length} 点</span></div><button type="button" className="fps-primary" disabled={locked} onClick={onDone}>完成</button></header>
    <div className="fps-card">
      <div className="fps-tab-row"><div className="fps-tabs" role="tablist" aria-label="转发点列表"><button type="button" role="tab" aria-selected={tab === 'sources'} onClick={() => setTab('sources')}>采集点</button><button type="button" role="tab" title="查看已选转发点并核对输出地址" aria-selected={tab === 'selected'} onClick={() => setTab('selected')}>已选转发点 <span>{mappings.length}</span></button></div><button type="button" className="fps-select-all" title="仅包含当前节点已有采集点，日后新增的点需要再次选择。" disabled={!editable || !sourceReady || !selected.nodeId || locked} onClick={onAll}>全选当前节点采集点</button></div>
      {tab === 'sources' ? <div role="tabpanel" className="fps-content">
        <div className="fps-toolbar"><form className="fps-search" onSubmit={event => {event.preventDefault(); onSearch();}}><input aria-label="搜索采集点" placeholder="搜索采集点名称或 ID" maxLength="128" value={pointSearch} onChange={event => onPointSearch(event.target.value)}/><button type="submit" disabled={locked || !sourceReady}>搜索</button></form>
        <div className="fps-selection-bar"><span>本页 {points.length} 点 · 已选 {selectedPageCount} 点</span><div><button type="button" disabled={!editable || locked || !sourceReady || !selected.nodeId || !unselectedCount || mappings.length >= 40000} onClick={onAddPage}>全选本页</button><button type="button" disabled={!editable || locked || !sourceReady || !selectedPageCount} onClick={onRemovePage}>取消本页</button></div></div></div>
        {!sourceReady ? <p className="fps-empty">正在读取采集点。</p> : !points.length ? <p className="fps-empty">没有找到采集点。</p> : <><div className="fps-list" role="region" aria-label="采集点列表，可滚动查看" tabIndex="0" ref={sourceList}>{points.map(point => {
          const eligibility = sourceEligibility(point, selected.nodeId);
          const already = selectedPoints.has(point.id);
          const reason = point.sourceKind === 'calculated' ? '请选择采集点' : eligibility.reason;
          return <div className="fps-item" key={point.id}><div className="fps-point"><strong>{point.name || point.id}</strong><small>{pointLabels[point.type] || point.type}</small>{(!eligibility.eligible || point.sourceKind === 'calculated') && <small>{reason}</small>}</div><button type="button" aria-label={`添加采集点 ${point.name || point.id}`} disabled={!editable || locked || !selected.nodeId || !eligibility.eligible || point.sourceKind === 'calculated' || already || mappings.length >= 40000} onClick={() => onAdd(point)}>{already ? '已选' : '添加'}</button></div>;
        })}</div></>}
        <PointPager label="采集点" page={sourceTrail.length + 1} totalPages={sourceIndex?.status === 'complete' ? sourceIndex.cursors.length : null} count={sourceIndex?.status === 'complete' ? sourceIndex.count : null} busy={locked || !sourceReady} hasNext={!!pointCursor} onPrevious={onPrevious} onNext={onNext} onJump={onSourceJump}/>
        {sourceIndex?.status === 'counting' && <p className="fps-index-status" role="status">正在统计总页数，已读取 {sourceIndex.count} 点…</p>}
        {sourceIndex?.status === 'error' && <p className="fps-index-status" role="status">总页数统计失败：{sourceIndex.message} <button type="button" disabled={locked} onClick={onRetryIndex}>重试统计</button></p>}
      </div> : <div role="tabpanel" className="fps-content">
        <div className="fps-search"><input aria-label="搜索已选点" placeholder="搜索已读取点名、ID 或地址" value={mappingSearch} onChange={event => {setMappingSearch(event.target.value); setMappingPage(0);}}/></div>
        {!filteredMappings.length ? <p className="fps-empty">{mappings.length ? '没有找到匹配的已选点。' : '还没有选择转发点。'}</p> : <><div className="fps-list" role="region" aria-label="已选转发点列表，可滚动查看" tabIndex="0" ref={mappingList}>{filteredMappings.slice(currentPage * PAGE_SIZE, (currentPage + 1) * PAGE_SIZE).map(mapping => {
          const point = pointNames.get(mapping.sourcePointId);
          const name = point?.name || mapping.sourcePointId;
          return <div className="fps-mapping" key={mapping.mappingId}><div className="fps-item"><div className="fps-point"><strong>{name}</strong><small>{pointLabels[mapping.expectedPointType] || mapping.expectedPointType}{!mapping.enabled && ' · 已停用'}</small></div><div className="fps-mapping-actions"><label><input type="checkbox" aria-label={`启用 ${name}`} checked={mapping.enabled} disabled={!editable || locked || (!mapping.enabled && !canEnableMapping(mapping))} onChange={event => onToggleMapping(mapping, event.target.checked)}/>启用</label><button type="button" aria-label={`移除 ${name}`} disabled={!editable || locked} onClick={() => onRemove(mapping)}>移除</button></div></div>{!canEnableMapping(mapping) && <p className="fps-warning">当前 IEC 104 执行器无法完整发送此类型，不能启用。</p>}{mapping.operation !== 'direct' && <p className="fps-warning">转换：{mapping.operation === 'boolInvert' ? '单点取反' : `比例 ${mapping.scale}，偏移 ${mapping.offset}`}（保留原设置）</p>}<div className="fps-address">{renderAddress(mapping, point)}</div></div>;
        })}</div></>}
        <PointPager label="已选点" page={currentPage + 1} totalPages={Math.max(1, Math.ceil(filteredMappings.length / PAGE_SIZE))} count={filteredMappings.length} hasNext={(currentPage + 1) * PAGE_SIZE < filteredMappings.length} onPrevious={() => setMappingPage(currentPage - 1)} onNext={() => setMappingPage(currentPage + 1)} onJump={number => setMappingPage(number - 1)}/>
      </div>}
    </div>
  </section>;
}
