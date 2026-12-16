import {PointEditorContainer} from '../points/PointMaintenanceLayout.jsx';
import React, {useEffect, useMemo, useRef, useState} from 'react';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {sourceEligibility, sourceCanRun} from './model.mjs';

export function ForwardPointInsert({reference,selected,mappings,client,page,busy,editable,localForward,onClose,onPaste,onInsert,onSourceError}) {
  const [query,setQuery]=useState(''),[search,setSearch]=useState(''),[channel,setChannel]=useState(''),[pageNumber,setPageNumber]=useState(1);
  const [result,setResult]=useState(null),[loading,setLoading]=useState(false),[failure,setFailure]=useState(''),[chosen,setChosen]=useState(null),[submitting,setSubmitting]=useState(false);
  const [retry,setRetry]=useState(0),callbacks=useRef({onSourceError});callbacks.current={onSourceError};
  const selectedIds=useMemo(()=>new Set(mappings.map(item=>item.sourcePointId)),[mappings]);
  useEffect(()=>{
    const abort=new AbortController();setLoading(true);setFailure('');setChosen(null);
    client.sourcePage({revisionRowVersion:page.revisionRowVersion,nodeId:selected.nodeId,channelId:channel,pointType:reference.mapping.expectedPointType,q:search,pageNumber,pageSize:50,acquiredOnly:true},abort.signal).then(body=>{
      if(!abort.signal.aborted)setResult(body);
    }).catch(error=>{if(!abort.signal.aborted){setResult(null);setFailure(error.message||'采集点读取失败，请重试。');if([401,403,409].includes(error.status))callbacks.current.onSourceError?.(error);}}).finally(()=>{if(!abort.signal.aborted)setLoading(false);});
    return()=>abort.abort();
  },[client,page.revisionRowVersion,selected.nodeId,reference.mapping.expectedPointType,channel,search,pageNumber,retry]);
  async function submit(){
    if(!chosen||submitting||busy||!editable)return;
    setSubmitting(true);setFailure('');
    try{const issue=await onInsert(reference,chosen);if(issue)setFailure(issue);else onClose();}
    catch(error){setFailure(error.message||'插入未完成，请核对当前转发配置。');}
    finally{setSubmitting(false);}
  }
  const locked=busy||submitting||loading;
  return <PointEditorContainer title="插入转发点" drawer busy={busy||submitting} onClose={onClose} footer={<><span className="sf-apply-note">确认后加入本页修改，点击「保存并生效」才会应用。</span><button type="button" disabled={!editable||busy||submitting} onClick={onPaste}>粘贴多行</button><button type="button" disabled={busy||submitting} onClick={onClose}>取消</button><button type="button" className="eg-button primary" disabled={!editable||locked||!chosen} onClick={()=>void submit()}>插入点</button></>}>
    <div className="fps-insert">
      <p>在“{reference.point.name||reference.point.id}”之后插入。新点输出 IOA 为 {reference.mapping.iec104Address.ioa+1}，同类型后续输出地址顺延；请同步核对接收端点表。</p>
      <form className="fps-insert-search" onSubmit={event=>{event.preventDefault();setChosen(null);setSearch(query.trim());setPageNumber(1);}}><select aria-label="插入点采集通道" value={channel} disabled={locked} onChange={event=>{setChosen(null);setChannel(event.target.value);setPageNumber(1);}}><option value="">全部采集通道</option>{(result?.channels||[]).map(item=><option key={item.channelId} value={item.channelId}>{item.name||item.channelId}</option>)}</select><input type="search" aria-label="搜索插入采集点" placeholder="搜索名称或点位 ID" maxLength={128} value={query} disabled={busy||submitting} onChange={event=>setQuery(event.target.value)}/><button type="submit" disabled={locked}>搜索</button></form>
      {failure&&<p className="sf-error" role="alert">{failure} <button type="button" disabled={locked} onClick={()=>setRetry(value=>value+1)}>重新读取</button></p>}
      <div className="fps-insert-list" role="region" aria-label="可插入采集点" aria-busy={loading}>
        {loading?<p>正在读取采集点…</p>:!result?.points.length?<p>没有找到采集点。</p>:result.points.map(point=>{const eligible=!selectedIds.has(point.id)&&point.sourceKind!=='calculated'&&sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected);return <label key={point.id} className="fps-insert-row"><input type="radio" name="insert-forward-source" value={point.id} checked={chosen?.id===point.id} disabled={!editable||locked||!eligible} onChange={()=>setChosen(point)}/><span title={`${point.name}（${point.id}）`}>{point.name||point.id}</span><small>{selectedIds.has(point.id)?'已加入':eligible?'': '不可转发'}</small></label>;})}
      </div>
      <TablePagination label="插入点分页" pageNumber={result?.pageNumber||1} pageSize={50} totalCount={result?.totalCount??null} totalPages={result?.totalPages||1} loading={loading} disabled={locked||!result} onPage={number=>{setChosen(null);setPageNumber(number);}}/>
    </div>
  </PointEditorContainer>;
}
