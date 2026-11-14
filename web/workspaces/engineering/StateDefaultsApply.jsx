import React,{useState,useRef,useEffect} from 'react';
import {createScadaPointClient} from '../../features/points/scada-client.mjs';
import {candidateMatchesPoint,mappingOf,stateCategories} from '../../features/project/state-defaults-model.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {stateCategoryLabel} from './StateDefaultsPage.jsx';
import {rememberPendingWrite,clearPendingWrite,readPendingWrite,migrateLegacyPending,withPendingWriteLock,stateMappingDigest,unknownWriteStatus} from './../../features/project/pending-write.mjs';
export {candidateMatchesPoint};
export const isUnknownWrite=unknownWriteStatus;
export function StateDefaultsApply({context,setupClient,revisionId,revisionRowVersion,setupRowVersion,disabled,onPending,onChanged,onReload,onConfigure,recoveryVersion,channelOptions=[]}) {
 const storageKey=`state-defaults-unknown:${context.actorUserId||''}:${context.projectId}:${revisionId}`;
 const [page,setPage]=useState(null),[selected,setSelected]=useState(()=>new Map()),[busy,setBusy]=useState(false),[reading,setReading]=useState(false);
 const [unknown,setUnknown]=useState(()=>{try{return readPendingWrite(storageKey);}catch{return {corrupt:true};}}),[message,setMessage]=useState(''),[failure,setFailure]=useState(false),[errorStatus,setErrorStatus]=useState(0);
 const [filter,setFilter]=useState({channelId:'',category:'',text:''}),[search,setSearch]=useState(''),[pageSize,setPageSize]=useState(50);
 const serial=useRef(0),snapshot=useRef(null),request=useRef(null),pointClient=useRef(null);
 if(!pointClient.current)pointClient.current=createScadaPointClient(context);
 const pending=selected.size>0||busy||!!unknown,notify=value=>onPending?.(value);
 useEffect(()=>{onPending?.(pending);},[pending,onPending]);
 useEffect(()=>()=>{++serial.current;request.current?.abort();},[]);
 useEffect(()=>{try{setUnknown(readPendingWrite(storageKey));}catch{setUnknown({corrupt:true});}},[storageKey,recoveryVersion]);
 useEffect(()=>{let live=true;void withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,()=>migrateLegacyPending(storageKey,async old=>old.stateSemantics?{pointId:old.pointId,oldVersion:old.oldVersion,stateDigest:await stateMappingDigest(old.stateSemantics),saved:old.saved}:old)).then(value=>{if(live&&value)setUnknown(value);}).catch(()=>{});return()=>{live=false;};},[storageKey]);
 useEffect(()=>{const listener=event=>{if(event.key!==storageKey)return;try{setUnknown(readPendingWrite(storageKey));}catch{setUnknown({corrupt:true});}};window.addEventListener('storage',listener);return()=>window.removeEventListener('storage',listener);},[storageKey]);
 useEffect(()=>{
  const baseline=snapshot.current;
  if(!baseline||busy||unknown||baseline.revisionRowVersion===revisionRowVersion&&baseline.setupRowVersion===setupRowVersion)return;
  snapshot.current=null;setPage(null);setSelected(new Map());setMessage('草稿版本已变化，请重新预览。');setFailure(true);setErrorStatus(409);
 },[revisionRowVersion,setupRowVersion,busy,unknown]);
 async function preview(number=1,{scope=filter,size=pageSize,fresh=false}={}){
  if(disabled||busy||unknown||fresh&&selected.size)return;
  request.current?.abort();const abort=new AbortController();request.current=abort;
  const n=++serial.current;setBusy(true);setReading(true);setFailure(false);setMessage('');setErrorStatus(0);notify(true);
  try{
   const result=await setupClient.stateDefaultsPage({revisionId,expectedRevisionRowVersion:revisionRowVersion,expectedSetupRowVersion:setupRowVersion,page:number,limit:size,...scope,expectedPreviewSha256:fresh?'':snapshot.current?.previewSha256||''},abort.signal);
   if(n!==serial.current)return;
   snapshot.current={revisionRowVersion,setupRowVersion,previewSha256:result.previewSha256};setPage(result);setFilter(scope);setPageSize(size);
  }catch(error){if(n===serial.current){snapshot.current=null;setPage(null);setSelected(new Map());setMessage(`${selected.size?'预览未完成，已清除本次选择。':''}${error.message||'预览失败，请重新预览。'}`);setFailure(true);setErrorStatus(error.status||0);if(error.status===401)context.onSessionExpired?.();}}
  finally{if(n===serial.current){setBusy(false);setReading(false);}}
 }
 function cancelRead(){++serial.current;request.current?.abort();setBusy(false);setReading(false);setMessage('已取消读取。');setFailure(false);}
 function changeScope(patch){if(disabled||busy||unknown||selected.size)return;const next={...filter,...patch};snapshot.current=null;setFilter(next);setPage(null);void preview(1,{scope:next,fresh:true});}
 async function refreshAfterWrite(){try{await onChanged?.();}catch{setFailure(true);setErrorStatus(409);setMessage(current=>`${current} 工程读取未完成，请重新读取后继续。`);}}
 async function apply(){if(disabled||busy||unknown||!selected.size||!snapshot.current||snapshot.current.revisionRowVersion!==revisionRowVersion||snapshot.current.setupRowVersion!==setupRowVersion)return;setBusy(true);setFailure(false);notify(true);let version=revisionRowVersion,saved=0,unresolved=false;const targets=[...selected.values()].sort((a,b)=>a.point.id.localeCompare(b.point.id));
  try{await withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,async()=>{if(readPendingWrite(storageKey)||readPendingWrite(`state-defaults-save:${context.actorUserId||''}:${context.projectId}:${revisionId}`))throw Error('已有待核查写入，请先核查原操作。');for(const row of targets){const fresh=await pointClient.current.get(revisionId,row.point.id);if(fresh.rowVersion!==row.point.rowVersion||!candidateMatchesPoint(row.candidate,fresh))throw Error(`“${row.point.name}”已变化或已配置，请重新预览。`);
    const stateSemantics=mappingOf(row.candidate.stateDefaultCandidate);
    const pendingWrite={pointId:fresh.id,oldVersion:fresh.rowVersion,stateDigest:await stateMappingDigest(stateSemantics),saved};
    rememberPendingWrite(storageKey,pendingWrite);setUnknown(pendingWrite);
    try{await pointClient.current.save(revisionId,version,{...fresh,stateSemantics},true);}catch(error){if(isUnknownWrite(error)){unresolved=true;throw Error(`“${fresh.name}”保存结果未知，必须按原点核查；不会重发。`);}try{clearPendingWrite(storageKey,pendingWrite);setUnknown(null);}catch{unresolved=true;throw Error('待核查记录无法清除，请检查浏览器存储。');}throw error;}
    saved++;try{clearPendingWrite(storageKey,pendingWrite);setUnknown(null);}catch{unresolved=true;throw Error('点位已保存，但待核查记录无法清除，请先核查原点。');}const latest=await pointClient.current.page(revisionId,{pageNumber:1,pageSize:1,expectedRevisionRowVersion:String(BigInt(version)+1n)});if(BigInt(latest.revisionRowVersion)!==BigInt(version)+1n)throw Error('草稿版本发生其他变更，请重新读取。');version=latest.revisionRowVersion;
   }});
   setPage(null);setSelected(new Map());snapshot.current=null;setMessage(`已保存 ${saved} 个点的默认预设到草稿，仍须发布；请现场核对。`);await refreshAfterWrite();
  }catch(error){setPage(null);setSelected(new Map());snapshot.current=null;setFailure(true);setMessage(`已确认保存 ${saved}/${targets.length} 个点，已停止。${error.message||'请重新读取核对。'}`);await refreshAfterWrite();if(error.status===401)context.onSessionExpired?.();}
  finally{setBusy(false);if(!unresolved)notify(false);}
 }
 async function reconcile(){if(!unknown||busy)return;setBusy(true);setFailure(false);notify(true);try{await withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,async()=>{const expected=readPendingWrite(storageKey);if(!expected||JSON.stringify(expected)!==JSON.stringify(unknown)||unknown.corrupt)throw Error('待核查记录已变化或无法读取，请重新核对。');const p=await pointClient.current.get(revisionId,unknown.pointId);const x=p.stateSemantics;const matches=x&&(unknown.stateDigest?await stateMappingDigest(x)===unknown.stateDigest:unknown.stateSemantics&&['schemaVersion','falseText','trueText','origin','ruleVersion','category'].every(key=>x[key]===unknown.stateSemantics[key]));if(BigInt(p.rowVersion)!==BigInt(unknown.oldVersion)+1n||!matches)throw Error('尚不能确认原点的保存结果；不会重发，请稍后再次核查。');clearPendingWrite(storageKey,unknown);setUnknown(null);});setMessage('已读回原点的目标设置和更新版本；原批次已停止，请重新预览其他点。');await refreshAfterWrite();notify(false);}catch(error){setFailure(true);setMessage(error.message||'核查失败，结果仍未知。');}finally{setBusy(false);}}
 function choose(row,checked){const next=new Map(selected);if(checked)next.set(row.point.id,row);else next.delete(row.point.id);setSelected(next);notify(next.size>0);}
 function choosePage(checked){const next=new Map(selected);for(const row of page?.rows||[]){if(checked)next.set(row.point.id,row);else next.delete(row.point.id);}setSelected(next);notify(next.size>0);}
 function clearSelection(){setSelected(new Map());notify(false);}
 const locked=disabled||busy||!!unknown,scopeLocked=locked||selected.size>0,rows=page?.rows||[],allPage=rows.length>0&&rows.every(row=>selected.has(row.point.id));
 return <section className="ps-card ps-state-apply" aria-label="已有点状态预设">
  <div className="ps-state-card-header"><h2>已有点预览与应用</h2><button type="button" disabled={scopeLocked} onClick={()=>void preview(1,{fresh:true})}>{reading?'读取中…':'检查并预览已有点'}</button></div>
  <p className="ps-state-note">仅列出尚未配置状态含义的匹配单点；空值也可能是人工清空，请逐项核对后再应用。保存后仍需发布。</p>
  <form className="ps-state-filters" aria-label="预览范围" onSubmit={event=>{event.preventDefault();changeScope({text:search.trim()});}}>
   <label className="pc-field">采集通道<select aria-label="预览采集通道" value={filter.channelId} disabled={scopeLocked} onChange={event=>changeScope({channelId:event.target.value})}><option value="">全部通道</option>{channelOptions.map(c=><option key={c.id} value={c.id}>{c.name}</option>)}</select></label>
   <label className="pc-field">默认类别<select aria-label="预览默认类别" value={filter.category} disabled={scopeLocked} onChange={event=>changeScope({category:event.target.value})}><option value="">全部类别</option>{stateCategories.map(c=><option key={c} value={c}>{stateCategoryLabel(c)}</option>)}</select></label>
   <label className="pc-field">点名称 / ID<input type="search" aria-label="搜索预览点" maxLength={128} value={search} disabled={scopeLocked} onChange={event=>setSearch(event.target.value)}/></label><button type="submit" disabled={scopeLocked}>搜索</button>
  </form>
  {reading&&<div className="ps-state-feedback" role="status"><span>正在读取当前范围的预览…</span><button type="button" onClick={cancelRead}>取消读取</button></div>}
  {message&&<div className="ps-state-feedback" data-tone={failure?'error':'result'} role={failure?'alert':'status'}><span>{message}</span>{failure&&!unknown&&!busy&&(errorStatus===422&&onConfigure?<button type="button" onClick={onConfigure}>前往采集配置</button>:errorStatus===409&&onReload?<button type="button" onClick={()=>{setMessage('');setFailure(false);setErrorStatus(0);onReload();}}>重新读取工程</button>:<button type="button" disabled={disabled} onClick={()=>void preview(1,{fresh:true})}>重试预览</button>)}</div>}
  {unknown&&<div className="ps-state-feedback" data-tone="error" role="alert"><span>已有点保存结果待核查，其他操作暂不可用。</span><button type="button" disabled={busy} onClick={()=>void reconcile()}>按原点核查未知结果</button></div>}
  {page&&<><div className="ps-map-table state-defaults-candidates"><table><thead><tr><th scope="col"><input type="checkbox" aria-label="选择本页候选" checked={allPage} disabled={locked||!rows.length} onChange={event=>choosePage(event.target.checked)}/></th><th scope="col">点名</th><th scope="col">默认类别</th><th scope="col">0 / 1 预设</th><th scope="col">依据</th></tr></thead><tbody>{rows.map(({point,candidate})=><tr key={point.id}><td><input type="checkbox" aria-label={`选择${point.name}`} checked={selected.has(point.id)} disabled={locked} onChange={event=>choose({point,candidate},event.target.checked)}/></td><td>{point.name}</td><td>{stateCategoryLabel(candidate.stateDefaultCandidate.category)}</td><td>{candidate.stateDefaultCandidate.falseText} / {candidate.stateDefaultCandidate.trueText}</td><td>{candidate.stateDefaultCandidate.evidence?.join('、')||'—'}</td></tr>)}</tbody></table>{!rows.length&&<p className="ps-state-empty">当前范围没有可应用的点，可调整通道、类别或搜索条件。</p>}</div>
   <TablePagination pageNumber={page.pageNumber} pageSize={page.pageSize} totalCount={page.totalCount} totalPages={page.totalPages} disabled={locked} onPage={number=>void preview(number)} onPageSize={size=>void preview(1,{size})}/>
   <div className="ps-state-actions"><div className="ps-state-selection"><span aria-live="polite">已选 {selected.size} 点（跨页保留）</span><button type="button" disabled={locked||!rows.length} onClick={()=>choosePage(!allPage)}>{allPage?'取消本页':'选择本页'}</button><button type="button" disabled={locked||!selected.size} onClick={clearSelection}>清除选择</button></div><div><button type="button" disabled={locked} onClick={()=>{setPage(null);setSelected(new Map());snapshot.current=null;notify(false);}}>关闭预览</button><button className="pc-control pc-control--primary" type="button" disabled={locked||!selected.size} onClick={()=>void apply()}>{busy&&!reading?'处理中…':`应用选中 ${selected.size} 点`}</button></div></div>
  </>}
 </section>;
}
