import React, {useCallback, useEffect, useMemo, useState} from 'react';
import {createHistorySelectionClient,maxHistoryPoints} from './history-selection-client.mjs';
import {createScadaPointClient} from './scada-client.mjs';
import {createScreenClient} from '../screens/client.mjs';
import {defaultHistoryPolicy, pointTypeLabel} from '../../shared/point-ui/model.mjs';

const makePolicy = type => {
  const policy=defaultHistoryPolicy();
  if (type==='analog'||type==='counter') {policy.onValueChange=false;policy.periodicMillis=60000;}
  return policy;
};

export function HistorySelectionPage({context,onBack,onPendingChange}) {
  const {projectId,revisionId,actorUserId,csrfToken}=context;
  const key=`history-selection:${actorUserId}:${projectId}:${revisionId}`;
  const api=useMemo(()=>createHistorySelectionClient({projectId,csrfToken}),[projectId,csrfToken]);
  const points=useMemo(()=>createScadaPointClient({projectId,csrfToken}),[projectId,csrfToken]);
  const screens=useMemo(()=>createScreenClient({projectId,revisionId,csrfToken}),[projectId,revisionId,csrfToken]);
  const [snapshot,setSnapshot]=useState(null),[selected,setSelected]=useState(new Map()),[page,setPage]=useState(null);
  const [screenList,setScreenList]=useState([]),[screenId,setScreenId]=useState(''),[search,setSearch]=useState(''),[applied,setApplied]=useState('');
  const [cursor,setCursor]=useState('');
  const [busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false);
  const [showSelected,setShowSelected]=useState(false),[selectedPage,setSelectedPage]=useState(0);
  const [unknown,setUnknown]=useState(()=>{try{return JSON.parse(sessionStorage.getItem(key)||'null');}catch{return {invalid:true};}});
  const base=useMemo(()=>new Map((snapshot?.selected||[]).map(item=>[item.pointId,item])),[snapshot]);
  const changes=useMemo(()=>{
    const result=[];
    for(const id of base.keys())if(!selected.has(id))result.push({pointId:id,historyPolicy:null});
    for(const [id,item] of selected)if(!base.has(id))result.push({pointId:id,historyPolicy:item.historyPolicy});
    return result;
  },[base,selected]);
  const selectedPageSize=100;
  const selectedPageCount=Math.max(1,Math.ceil(selected.size/selectedPageSize));
  const currentSelectedPage=Math.min(selectedPage,selectedPageCount-1);
  const selectedRows=useMemo(()=>showSelected?[...selected.values()].slice(
    currentSelectedPage*selectedPageSize,(currentSelectedPage+1)*selectedPageSize):[],[showSelected,selected,currentSelectedPage]);
  const dirty=changes.length>0;
  const missingByScreen=useMemo(()=>{
    const counts=new Map();
    for(const item of snapshot?.screenReferences||[])if(!selected.has(item.pointId))for(const id of item.screenIds)counts.set(id,(counts.get(id)||0)+1);
    return counts;
  },[snapshot,selected]);
  useEffect(()=>{onPendingChange?.(dirty||!!unknown||busy);},[dirty,unknown,busy,onPendingChange]);
  useEffect(()=>()=>onPendingChange?.(false),[onPendingChange]);
  const fail=error=>{setFailure(true);setMessage(error?.message||'读取未完成，请重试。');};
  const load=useCallback(async()=>{
    setBusy(true);setFailure(false);
    try {
      const [state,first,list]=await Promise.all([api.load(revisionId),points.list(revisionId),screens.list(false)]);
      if(first.revisionRowVersion!==state.revisionRowVersion||list.revisionRowVersion!==state.revisionRowVersion)throw Error('读取期间草稿已变化，请重新读取。');
      const screenIds=new Set(list.screens.map(item=>item.screenId));
      if(state.screenReferences.some(item=>item.screenIds.some(id=>!screenIds.has(id))))throw Error('画面引用与画面列表不一致，请重新读取。');
      setSnapshot(state);setSelected(new Map(state.selected.map(item=>[item.pointId,item])));setPage(first);setCursor('');setScreenList(list.screens);setApplied('');setSearch('');setMessage('已读取草稿留史点；变更保存后仍需发布。');
    } catch(error){fail(error);} finally{setBusy(false);}
  },[api,points,screens,revisionId]);
  useEffect(()=>{void load();},[load]);
  async function loadPage(after='',text=applied) {
    if(busy||unknown||!snapshot)return;
    setBusy(true);setFailure(false);
    try{const next=await points.list(revisionId,{afterPointId:after,text:text.trim()});if(next.revisionRowVersion!==snapshot.revisionRowVersion)throw Error('草稿已变化，请重新读取留史点后再操作。');setPage(next);setCursor(after);setApplied(text.trim());}
    catch(error){fail(error);}finally{setBusy(false);}
  }
  function toggle(point,enabled) {
    setFailure(false);
    if(enabled&&!selected.has(point.id)&&selected.size>=maxHistoryPoints){setFailure(true);setMessage(`留史点最多 ${maxHistoryPoints} 个，请先移除其他点。`);return;}
    setSelected(old=>{const next=new Map(old);if(enabled)next.set(point.id,base.get(point.id)||{pointId:point.id,name:point.name,type:point.type,historyPolicy:makePolicy(point.type),screenIds:[]});else next.delete(point.id);return next;});
  }
  function addScreen() {
    const candidates=(snapshot?.screenReferences||[]).filter(item=>item.screenIds.includes(screenId));
    const newPoints=candidates.filter(item=>!selected.has(item.pointId));
    if(selected.size+newPoints.length>maxHistoryPoints){setFailure(true);setMessage(`添加后留史点会超过 ${maxHistoryPoints} 个，本次没有添加。`);return;}
    setSelected(old=>{const next=new Map(old);for(const item of newPoints)next.set(item.pointId,base.get(item.pointId)||{...item,name:item.pointId,historyPolicy:makePolicy(item.type)});return next;});
    setFailure(false);setMessage(`已加入画面上的 ${newPoints.length} 个点；以后画面变化不会自动改变选择。`);
  }
  function clearUnknown() {try{sessionStorage.removeItem(key);setUnknown(null);return true;}catch{setFailure(true);setMessage('无法清除操作核查记录，请检查浏览器存储。');return false;}}
  async function reconcile() {
    if(!unknown||unknown.invalid||busy)return;
    setBusy(true);setFailure(false);
    try{await api.operation(unknown.operationId,revisionId,unknown.revisionRowVersion);if(clearUnknown()){context.onChanged?.(revisionId);await load();}}
    catch(error){fail(error.status===404?Error(`操作 ${unknown.operationId} 暂无已提交回执，请稍后按原操作号继续核查。`):error);}
    finally{setBusy(false);}
  }
  async function save() {
    if(!snapshot||!dirty||busy||unknown||!context.editable)return;
    const pending={operationId:'history-'+crypto.randomUUID(),revisionRowVersion:snapshot.revisionRowVersion};
    try{sessionStorage.setItem(key,JSON.stringify(pending));}catch{setFailure(true);setMessage('无法保存操作核查记录，请检查浏览器存储后再操作。');return;}
    setUnknown(pending);setBusy(true);setFailure(false);
    try{
      await api.save(revisionId,snapshot.revisionRowVersion,pending.operationId,changes);
      if(clearUnknown()){context.onChanged?.(revisionId);await load();}
    }catch(error){
      if([400,403,404,409,422].includes(error.status))clearUnknown();
      fail(error.status===0||error.status>=500?Error(`保存结果待核查，请按原操作号 ${pending.operationId} 核查；不会自动重发。`):error);
    }finally{setBusy(false);}
  }
  return <section className="eg-config-data" aria-label={onBack?'留史点选择':'历史数据'}>
    <div className="eg-pane-heading"><div><h2>{onBack?'留史点选择':'历史数据'}</h2><p>已选择 {selected.size} / {maxHistoryPoints} 个点 · 保存草稿后发布生效</p></div>{onBack&&<button type="button" className="eg-button" disabled={busy||dirty||!!unknown} onClick={onBack}>返回点表</button>}</div>
    <p className="pc-point-hint">用户选择的点才会记录历史。画面批量添加是一次操作，之后画面变化不会自动修改选点；关闭留史不会删除已有历史。{context.business==='central'?'选中的点同时保存实际收到的设备 SOE，设备未上送时不会补造事件。':'新增选择默认记录实时历史；已有点的实时或持久事件来源策略保持，可在点位维护中调整。'}</p>
    <p className="pc-point-hint">最多选择 {maxHistoryPoints} 个留史点；接入的其他点仍可用于实时采集和显示。</p>
    {unknown&&<div className="eg-inline-alert" role="alert"><p>{unknown.invalid?'本地操作核查记录损坏，请联系维护人员。':`保存结果待核查：${unknown.operationId}`}</p><button type="button" disabled={busy||unknown.invalid} onClick={()=>void reconcile()}>按原操作号核查</button></div>}
    <div className="eg-toolbar"><label>画面或接线图 <select value={screenId} disabled={busy||!!unknown} onChange={e=>setScreenId(e.target.value)}><option value="">请选择画面</option>{screenList.map(item=><option key={item.screenId} value={item.screenId}>{item.name}（未选 {missingByScreen.get(item.screenId)||0}）</option>)}</select></label><button type="button" className="eg-button" disabled={busy||!!unknown||!screenId||!snapshot||!context.editable} onClick={addScreen}>添加该画面的全部点</button></div>
    <div className="eg-toolbar"><label>搜索点位 <input value={search} maxLength={128} disabled={busy||!!unknown} onChange={e=>setSearch(e.target.value)} onKeyDown={e=>{if(e.key==='Enter'){e.preventDefault();void loadPage('',search);}}}/></label><button type="button" className="eg-button" disabled={busy||!!unknown} onClick={()=>void loadPage('',search)}>搜索</button><button type="button" className="eg-button" disabled={busy||!!unknown} onClick={()=>void load()}>{dirty?'放弃未保存选择并重新读取':'重新读取'}</button></div>
    <div className="eg-table-wrap"><table className="eg-data-table"><thead><tr><th>留史</th><th>点名称</th><th>类型</th><th>点位 ID</th></tr></thead><tbody>{(page?.points||[]).map(point=><tr key={point.id}><td><input type="checkbox" aria-label={`留史 ${point.name}`} checked={selected.has(point.id)} disabled={busy||!!unknown||!context.editable} onChange={e=>toggle(point,e.target.checked)}/></td><td>{point.name}</td><td>{pointTypeLabel(point.type)}</td><td>{point.id}</td></tr>)}</tbody></table></div>
    <div className="eg-toolbar">{cursor&&<button type="button" disabled={busy||!!unknown} onClick={()=>void loadPage('')}>返回第一页</button>}{page?.nextAfterPointId&&<button type="button" disabled={busy||!!unknown} onClick={()=>void loadPage(page.nextAfterPointId)}>下一页</button>}<button type="button" className="eg-button primary" disabled={busy||!!unknown||!dirty||!context.editable} onClick={()=>void save()}>保存留史选择（{changes.length} 项变更）</button>{dirty&&<button type="button" disabled={busy||!!unknown} onClick={()=>{setSelected(new Map(base));setMessage('已放弃未保存的选择。');setFailure(false);}}>放弃未保存选择</button>}</div>
    <details onToggle={event=>setShowSelected(event.currentTarget.open)}><summary>查看已选择点（{selected.size}）</summary>{showSelected&&<><ul>{selectedRows.map(item=><li key={item.pointId}>{item.name} · {item.pointId} <button type="button" disabled={busy||!!unknown||!context.editable} onClick={()=>toggle({id:item.pointId},false)}>移除</button></li>)}</ul>{selectedPageCount>1&&<div className="eg-toolbar" aria-label="已选择点分页"><button type="button" disabled={currentSelectedPage===0} onClick={()=>setSelectedPage(currentSelectedPage-1)}>上一页</button><span>第 {currentSelectedPage+1} / {selectedPageCount} 页</span><button type="button" disabled={currentSelectedPage+1===selectedPageCount} onClick={()=>setSelectedPage(currentSelectedPage+1)}>下一页</button></div>}</>}</details>
    <p role={failure?'alert':'status'} aria-live="polite">{busy?'正在处理…':message}</p>
  </section>;
}
