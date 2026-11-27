import React, {useEffect, useMemo, useRef, useState} from 'react';
import {pointLabels, sourceEligibility, sourceCanRun} from './model.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {Dialog, Icon} from '../../shared/ui/engineering-ui.jsx';
import {Iec104ChannelSelection} from './Iec104ChannelSelection.jsx';
import {ForwardPointInsert} from './ForwardPointInsert.jsx';
import './forward-point-selection.css';

const addressText=mapping=>mapping.iec104Address?`IOA ${mapping.iec104Address.ioa} · TI ${mapping.iec104Address.typeId}`:mapping.udpAddress?`${mapping.udpAddress.monitorIndex===undefined?'':`索引 ${mapping.udpAddress.monitorIndex} · `}${mapping.udpAddress.key}`:`${mapping.modbusAddress?.table} · ${mapping.modbusAddress?.offset}`;
function SourceAddress({input}) {
  if (!input) return '—';
  if (input.protocol === 'iec61850') return <span title={input.reference}>{input.reference}</span>;
  return <><span>{input.ioa}</span><span className="fps-inline-meta"> · TI {input.typeId}</span></>;
}

export function addressConflictIds(mappings) {
  const seen=new Map(),ids=new Set();
  for(const mapping of mappings){const address=mapping.iec104Address,udp=mapping.udpAddress;const keys=address?[`ioa:${address.ioa}`]:udp?[`key:${udp.key}`,...(udp.monitorIndex===undefined?[]:[`index:${udp.monitorIndex}`])]:[];
    for(const key of keys){if(seen.has(key)){ids.add(mapping.sourcePointId);ids.add(seen.get(key));}else seen.set(key,mapping.sourcePointId);}}
  return ids;
}

export function ForwardPointSelection({selected,mappings,client,page,visible,editable,busy,rcdPending,onSourceError,onAdd,onAll,onApplyChannelBatch,onAddPage,onRemovePage,onBatch,onInsert,renderAddress,onApplyMapping,onEditorPending,onBatchViewChange,localForward=false,editorReset,onFinishSelection,ranges=[],initialTab='selected'}) {
  const [tab,setTab]=useState(initialTab),[query,setQuery]=useState(''),[search,setSearch]=useState(''),[channel,setChannel]=useState(''),[type,setType]=useState(initialTab==='sources'?'':'signal'),[conflictsOnly,setConflictsOnly]=useState(false);
  const [pageNumber,setPageNumber]=useState(1),[pageSize,setPageSize]=useState(50),[result,setResult]=useState(null),[loading,setLoading]=useState(false),[failure,setFailure]=useState(''),[retry,setRetry]=useState(0);
  const [remove,setRemove]=useState(null),[editor,setEditor]=useState(null),[insert,setInsert]=useState(null),[editError,setEditError]=useState('');
  const [manualSelection,setManualSelection]=useState(false),[batchPending,setBatchPending]=useState(false);
  const [pointNameWidth,setPointNameWidth]=useState(250),pointNameResize=useRef(null);
  const serial=useRef(0),callbacks=useRef({onSourceError}),list=useRef(null);callbacks.current={onSourceError};
  const conflictIds=useMemo(()=>addressConflictIds(mappings),[mappings]);
  const selectedIds=useMemo(()=>new Set(mappings.map(mapping=>mapping.sourcePointId)),[mappings]);
  const selectedEntries=useMemo(()=>{
    const entries=mappings.filter(mapping=>(!conflictsOnly||conflictIds.has(mapping.sourcePointId))&&(!type||(type==='signal'?['single_point','double_point'].includes(mapping.expectedPointType):mapping.expectedPointType==='analog')));
    if(selected.protocol==='iec104Server')entries.sort((a,b)=>(a.iec104Address?.ioa??0)-(b.iec104Address?.ioa??0)||(a.mappingId<b.mappingId?-1:a.mappingId>b.mappingId?1:0));
    return entries;
  },[mappings,conflictsOnly,conflictIds,selected.protocol,type]);
  const selectedKey=tab==='selected'?JSON.stringify(selectedEntries.map(mapping=>[mapping.mappingId,mapping.sourcePointId])):'';
  useEffect(()=>{setEditor(null);setRemove(null);setInsert(null);setEditError('');},[editorReset]);
  useEffect(()=>{onEditorPending?.(!!editor||!!insert||batchPending);return()=>onEditorPending?.(false);},[!!editor,!!insert,batchPending,onEditorPending]);
  const batchView=visible&&tab==='sources'&&selected.protocol==='iec104Server'&&!manualSelection;
  useEffect(()=>{onBatchViewChange?.(batchView);return()=>onBatchViewChange?.(false);},[batchView,onBatchViewChange]);
  useEffect(()=>{
    const n=++serial.current,abort=new AbortController();
    if(!visible||!page||busy)return()=>abort.abort();
    setLoading(true);setFailure('');
    const entries=tab==='selected'?JSON.parse(selectedKey):null,selectedScope=entries?.map(entry=>entry[1]);
    void client.sourcePage({revisionRowVersion:page.revisionRowVersion,pageNumber,pageSize,nodeId:tab==='sources'?selected.nodeId:'',channelId:channel,pointType:tab==='sources'?type:'',q:search,acquiredOnly:tab==='sources',...(tab==='selected'?{selectedPointIds:selectedScope}:{})},abort.signal).then(body=>{
      if(abort.signal.aborted||n!==serial.current)return;setResult({...body,points:body.points.map(point=>entries?{...point,mappingId:entries[point.selectionIndex]?.[0]}:point),key:[tab,search,channel,type,conflictsOnly,selectedKey].join('|')});
      if(list.current)list.current.scrollTop=0;
    }).catch(error=>{if(abort.signal.aborted||n!==serial.current)return;setFailure(error.message||'转发点表读取失败，请重试。');if([401,403,409].includes(error.status))callbacks.current.onSourceError?.(error);}).finally(()=>{if(!abort.signal.aborted&&n===serial.current)setLoading(false);});
    return()=>abort.abort();
  },[client,page?.revisionRowVersion,visible,busy,selected.destinationId,selected.nodeId,tab,search,channel,type,conflictsOnly,pageNumber,pageSize,selectedKey,retry]);
  const locked=busy||rcdPending||loading||!!failure;
  const rows=result?.points||[];
  const mapped=new Map(mappings.map(mapping=>[mapping.sourcePointId,mapping]));
  const mappingsById=new Map(mappings.map(mapping=>[mapping.mappingId,mapping]));
  const selectable=rows.filter(point=>sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected)&&point.sourceKind!=='calculated');
  const unmapped=selectable.filter(point=>!selectedIds.has(point.id));
  const setFilter=(setter,value)=>{setter(value);setPageNumber(1);};
  const resizePointName=width=>setPointNameWidth(Math.max(120,Math.min(720,Math.round(width))));
  function switchTab(next){setTab(next);setQuery('');setSearch('');setChannel('');setType(next==='sources'?'':'signal');setConflictsOnly(false);setPageNumber(1);}
  function edit(mapping,point){setEditor({mapping:structuredClone(mapping),point});setEditError('');}
  function apply(){if(!editable)return;const issue=onApplyMapping(editor.mapping);if(issue){setEditError(issue);return;}setEditor(null);}
  if(tab==='sources'&&selected.protocol==='iec104Server'&&!manualSelection)return <section className="fps-page" aria-label="转发点维护"><div className="fps-card"><div className="fps-heading fps-list-heading"><h2>选择采集点 <span>{mappings.length} 点</span></h2><div className="fps-heading-actions"><button type="button" disabled={busy||rcdPending||batchPending} onClick={()=>{switchTab('selected');onFinishSelection?.();}}>返回转发点表</button></div></div>
    {failure?<div className="fps-load-error" role="alert">{failure}<button type="button" onClick={()=>setRetry(value=>value+1)}>重试读取</button></div>:<Iec104ChannelSelection selected={selected} mappings={mappings} ranges={ranges} channels={result?.channels||[]} client={client} page={page} editable={editable&&!rcdPending} busy={busy||loading} localForward={localForward} onSourceError={onSourceError} onPendingChange={setBatchPending} onManual={()=>setManualSelection(true)} onApply={async options=>{const error=await onApplyChannelBatch(options);if(!error){switchTab('selected');onFinishSelection?.();}return error;}}/>}
  </div></section>;
  return <section className="fps-page" aria-label="转发点维护">
    <div className="fps-card"><div className="fps-heading fps-list-heading"><h2>{tab==='sources'?<>选择采集点 <span>{mappings.length} 点</span></>:<>转发点表 <button type="button" className="fps-refresh" title="重新读取本页点表" aria-label="重新读取点表" disabled={busy||rcdPending||loading} onClick={()=>setRetry(value=>value+1)}><Icon name="refresh" size={16}/></button></>}</h2>
      <form className="fps-toolbar" onSubmit={event=>{event.preventDefault();setSearch(query.trim());setPageNumber(1);setRetry(value=>value+1);}}>
        {tab==='sources'&&<select aria-label="采集通道筛选" value={channel} disabled={busy||rcdPending} onChange={event=>setFilter(setChannel,event.target.value)}><option value="">全部采集通道</option>{(result?.channels||[]).map(item=><option value={item.channelId} key={item.channelId}>{item.name||item.channelId}</option>)}</select>}
        <select className="fps-kind-select" aria-label="点类型筛选" value={type} disabled={busy||rcdPending} onChange={event=>setFilter(setType,event.target.value)}>{tab==='sources'?<><option value="">全部类型</option>{Object.entries(pointLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</>:<><option value="signal">遥信</option><option value="analog">遥测</option></>}</select>
        <label className="fps-search"><Icon name="search"/><input type="search" aria-label={tab==='sources'?'搜索采集点':'搜索已选点'} placeholder="搜索名称或点位 ID" maxLength={128} value={query} disabled={busy||rcdPending} onChange={event=>setQuery(event.target.value)}/></label>
        <button type="submit" disabled={busy||rcdPending||loading}>搜索</button>
        {(search||channel||(tab==='sources'&&type)||conflictsOnly)&&<button type="button" disabled={busy||rcdPending} onClick={()=>switchTab(tab)}>重置</button>}
        <div className="fps-heading-actions">{tab==='sources'?<>{selected.protocol==='iec104Server'?<button type="button" disabled={busy||rcdPending} onClick={()=>setManualSelection(false)}>按通道批量选择</button>:<button type="button" title="只选入当前节点已有采集点；日后新增点需再次选择。" disabled={!editable||locked||!selected.nodeId} onClick={onAll}>全选当前节点采集点</button>}<button type="button" className="sf-primary" disabled={busy||rcdPending} onClick={()=>{switchTab('selected');onFinishSelection?.();}}>完成选点</button></>:<button type="button" className="sf-primary" disabled={!editable||busy||rcdPending} onClick={()=>{setManualSelection(false);switchTab('sources');}}><Icon name="plus"/>添加点</button>}</div>
      </form></div>
      <div className="fps-content" aria-label={tab==='sources'?'选择采集点':'已选转发点'}>
        {(tab==='sources'||conflictIds.size>0)&&<div className="fps-batch-bar">{tab==='sources'&&<><span>本页已选 {rows.filter(point=>selectedIds.has(point.id)).length} 点</span><button type="button" disabled={!editable||locked||!selected.nodeId||!unmapped.length} onClick={()=>onAddPage(selectable)}>全选本页</button><button type="button" disabled={!editable||locked||!rows.some(point=>selectedIds.has(point.id))} onClick={()=>onRemovePage(rows)}>取消本页</button></>}{conflictIds.size>0&&<button type="button" className="fps-conflicts" disabled={busy||rcdPending} onClick={()=>{switchTab('selected');onFinishSelection?.();setConflictsOnly(true);}}>仅看地址冲突（{conflictIds.size} 点）</button>}</div>}
        {loading&&<p className="fps-load-state" role="status">正在读取点表…</p>}
        {failure?<div className="fps-load-error" role="alert">{failure}<button type="button" disabled={busy||rcdPending} onClick={()=>setRetry(value=>value+1)}>重试读取</button></div>:<>
          <div className="fps-table-wrap" role="region" aria-label={tab==='sources'?'采集点表':'已选转发点表'} tabIndex={0} ref={list} aria-busy={loading}>
            <table className={`fps-table fps-table--${tab}`} style={tab==='selected'?{minWidth:`${735+pointNameWidth}px`,'--fps-point-name-width':`${pointNameWidth}px`}:undefined}><thead><tr><th>序号</th><th className={tab==='selected'?'fps-point-name-heading':undefined}>点名称{tab==='selected'&&<span className="fps-point-column-resize" role="separator" aria-label="调整点名称列宽" aria-orientation="vertical" aria-valuemin={120} aria-valuemax={720} aria-valuenow={pointNameWidth} tabIndex={0} title="拖动或用左右方向键调整点名称列宽" onPointerDown={event=>{if(event.button!==0)return;event.preventDefault();pointNameResize.current={x:event.clientX,width:pointNameWidth};event.currentTarget.setPointerCapture(event.pointerId);}} onPointerMove={event=>{if(pointNameResize.current)resizePointName(pointNameResize.current.width+event.clientX-pointNameResize.current.x);}} onPointerUp={()=>{pointNameResize.current=null;}} onPointerCancel={()=>{pointNameResize.current=null;}} onKeyDown={event=>{const value=event.key==='ArrowLeft'?pointNameWidth-10:event.key==='ArrowRight'?pointNameWidth+10:event.key==='Home'?120:event.key==='End'?720:null;if(value!==null){event.preventDefault();resizePointName(value);}}}/>}</th><th>类型</th><th>采集通道</th>{tab==='selected'&&<th>采集地址</th>}<th>{tab==='sources'?'采集地址':'输出地址'}</th><th>{tab==='sources'?'选择':'启用'}</th>{tab==='selected'&&<th>操作</th>}</tr></thead><tbody>{rows.map((point,index)=>{const mapping=tab==='selected'?mappingsById.get(point.mappingId):mapped.get(point.id),eligibility=sourceEligibility(point,selected.nodeId);const inputs=point.inputs.filter(input=>input.enabled),input=inputs.length===1?inputs[0]:point.inputs[0];const channelName=result.channels.find(item=>item.channelId===input?.channelId)?.name||input?.channelId||'—';const conflict=tab==='selected'&&conflictIds.has(point.id),supported=sourceCanRun(point,selected);return <tr key={point.mappingId||point.id} className={conflict?'fps-conflict-row':undefined}>
              <td>{((result?.pageNumber||1)-1)*pageSize+index+1}</td><td><span className="fps-name" title={`${point.name||point.id}（ID：${point.id}）`}>{point.name||point.id}</span>{!eligibility.eligible&&<small className="fps-warning">{eligibility.reason}</small>}{!supported&&tab==='sources'&&<small className="fps-warning">当前协议不支持此类型</small>}{point.sourceKind==='calculated'&&<small>计算点（保留原配置）</small>}</td><td>{pointLabels[point.type]||point.type}{point.unit&&<span className="fps-inline-meta"> · {point.unit}</span>}</td><td title={`${channelName}${input?.channelId?`（${input.channelId}）`:""}`}>{channelName}{point.inputs.length>1&&<small>{point.inputs.length} 个来源</small>}</td>{tab==='selected'&&<td>{<SourceAddress input={input}/>}</td>}<td>{tab==='sources'?<SourceAddress input={input}/>:mapping?<><span className="fps-output" title={addressText(mapping)}>{addressText(mapping)}</span>{conflict&&<small className="fps-warning">输出地址重复</small>}{mapping.operation!=='direct'&&<small>转换：{mapping.operation==='boolInvert'?'单点取反':`比例 ${mapping.scale}，偏移 ${mapping.offset}`}</small>}</>:'映射已变化'}</td>
              <td>{tab==='sources'?<input type="checkbox" checked={selectedIds.has(point.id)} disabled={!editable||locked||!selected.nodeId||(!selectedIds.has(point.id)&&(!eligibility.eligible||!supported||point.sourceKind==='calculated'||mappings.length>=200000))} aria-label={`选择采集点 ${point.name}`} onChange={event=>event.target.checked?onAdd(point):onRemovePage([point])}/>:mapping&&<input type="checkbox" aria-label={`启用 ${point.name}`} checked={mapping.enabled} disabled={!editable||locked} onChange={event=>onBatch([mapping.mappingId],event.target.checked?'enable':'disable')}/>}</td>{tab==='selected'&&<td>{mapping&&<div className="fps-row-actions"><button type="button" aria-label={`编辑 ${point.name} 输出地址`} disabled={!editable||locked} onClick={()=>edit(mapping,point)}>编辑</button><button type="button" aria-label={`参考 ${point.name} 插入点`} title={selected.protocol==='iec104Server'?'在此点之后插入同类型采集点':'当前协议暂不支持插入'} disabled={!editable||locked||selected.protocol!=='iec104Server'} onClick={()=>setInsert({mapping:structuredClone(mapping),point,baseline:JSON.stringify({destination:selected,mappings,ranges})})}>插入</button><button type="button" aria-label={`移除 ${point.name}`} disabled={!editable||locked} onClick={()=>setRemove([mapping])}>移除</button></div>}</td>}
            </tr>;})}{!rows.length&&<tr><td className="fps-empty" colSpan={tab==='sources'?7:8}>{loading?'正在读取点表…':tab==='sources'?'没有找到采集点。':mappings.length?'没有找到匹配的已选点。':'还没有选择转发点。'}</td></tr>}</tbody></table>
          </div>
          <TablePagination pageNumber={result?.pageNumber||1} pageSize={pageSize} totalCount={result?.totalCount??null} totalPages={result?.totalPages||1} loading={loading} disabled={locked} onPage={setPageNumber} onPageSize={value=>{setPageSize(value);setPageNumber(1);}}/>
        </>}
      </div>
    </div>
    {insert&&<ForwardPointInsert reference={insert} selected={selected} mappings={mappings} client={client} page={page} busy={busy||rcdPending} editable={editable} localForward={localForward} onSourceError={onSourceError} onClose={()=>setInsert(null)} onInsert={onInsert}/>}
    {editor&&<Dialog title="编辑输出地址" busy={busy||rcdPending} onClose={()=>setEditor(null)} footer={<><span className="sf-apply-note">确定后请在转发配置中保存并生效。</span><button type="button" disabled={busy||rcdPending} onClick={()=>setEditor(null)}>取消</button><button type="button" className="eg-button primary" disabled={!editable||rcdPending} onClick={apply}>确定</button></>}><p className="fps-edit-name">{editor.point.name}</p><div className="fps-address-form">{renderAddress(editor.mapping,editor.point,(key,values)=>{setEditor(current=>({...current,mapping:{...current.mapping,[key]:{...current.mapping[key],...values}}}));setEditError('');})}</div>{editError&&<p className="sf-error" role="alert">{editError}</p>}</Dialog>}
    {remove&&<Dialog title="移除转发点" onClose={()=>setRemove(null)} busy={busy||rcdPending} footer={<><button type="button" disabled={busy||rcdPending} onClick={()=>setRemove(null)}>取消</button><button type="button" className="eg-button danger" disabled={!editable||rcdPending} onClick={()=>{onBatch(remove.map(item=>item.mappingId),'remove');setRemove(null);}}>确认移除</button></>}><p>从“{selected.name}”移除 {remove.length} 个转发点？原采集点保持不变。</p></Dialog>}
  </section>;
}
