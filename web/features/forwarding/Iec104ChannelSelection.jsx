import React, {useEffect, useMemo, useRef, useState} from 'react';
import {nextIec104OutputIoa, planIec104ChannelBatch, readChannelBatchSources} from './select-points.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {sourceEligibility, sourceCanRun} from './model.mjs';

export function Iec104ChannelSelection({selected, mappings, ranges, channels, client, page, editable, busy, localForward=false, onSourceError, onApply, onManual, onPendingChange}) {
  const [query,setQuery]=useState(''), [chosen,setChosen]=useState(new Set()), [pointType,setPointType]=useState('signal'), [starts,setStarts]=useState({});
  const [sourcePoints,setSourcePoints]=useState(null), [firstPoint,setFirstPoint]=useState('1'), [lastPoint,setLastPoint]=useState('');
  const [retry,setRetry]=useState(0);
  const [preview,setPreview]=useState(null), [error,setError]=useState(''), [loading,setLoading]=useState(false), [previewPage,setPreviewPage]=useState(1), [previewPageSize,setPreviewPageSize]=useState(50);
  const request=useRef(null), sequence=useRef(0), pending=useRef(onPendingChange), sourceError=useRef(onSourceError), applying=useRef(false); pending.current=onPendingChange;sourceError.current=onSourceError;
  const ordered=useMemo(()=>channels.filter(channel=>channel.nodeId===selected.nodeId),[channels,selected.nodeId]);
  const nextIoa=useMemo(()=>localForward?{signal:nextIec104OutputIoa(mappings,selected.destinationId,'signal'),analog:nextIec104OutputIoa(mappings,selected.destinationId,'analog')}:{signal:1,analog:1},[localForward,mappings,selected.destinationId]);
  const shown=ordered.filter(channel=>channel.name.toLocaleLowerCase().includes(query.trim().toLocaleLowerCase())||channel.channelId.toLocaleLowerCase().includes(query.trim().toLocaleLowerCase()));
  const selectedIds=ordered.filter(channel=>chosen.has(channel.channelId)).map(channel=>channel.channelId);
  const names=new Map(ordered.map(channel=>[channel.channelId,channel.name||channel.channelId]));
  const selectedKey=JSON.stringify(selectedIds), start=starts[pointType]??String(nextIoa[pointType]);
  const locked=!editable||busy;
  useEffect(()=>{pending.current?.(chosen.size>0);return()=>pending.current?.(false);},[chosen.size]);
  useEffect(()=>()=>{sequence.current++;request.current?.abort();},[]);
  useEffect(()=>{
    const ids=JSON.parse(selectedKey),n=++sequence.current,abort=new AbortController();request.current?.abort();request.current=abort;
    setSourcePoints(null);setPreview(null);setError('');setPreviewPage(1);
    if(!ids.length){setLoading(false);return()=>abort.abort();}
    setLoading(true);
    const timer=setTimeout(()=>{void readChannelBatchSources(client,{revisionRowVersion:page.revisionRowVersion,nodeId:selected.nodeId,channelIds:ids,pointType,signal:abort.signal,allTypesForOrder:localForward}).then(points=>{
      if(!abort.signal.aborted&&n===sequence.current)setSourcePoints(points);
    }).catch(e=>{if(abort.signal.aborted||n!==sequence.current||e.name==='AbortError')return;setError(e.message||'读取采集点失败，请重试。');if([401,403,409].includes(e.status))sourceError.current?.(e);}).finally(()=>{if(!abort.signal.aborted&&n===sequence.current)setLoading(false);});},150);
    return()=>{clearTimeout(timer);abort.abort();};
  },[client,selectedKey,pointType,page?.revisionRowVersion,selected.destinationId,selected.nodeId,retry]);
  function invalidate(){setPreview(null);setError('');setPreviewPage(1);}
  function changeScope(){sequence.current++;request.current?.abort();setLoading(false);setSourcePoints(null);invalidate();}
  function changeChosen(next){if(next.size===chosen.size&&[...next].every(id=>chosen.has(id)))return;changeScope();setChosen(next);}
  function toggle(id,checked){const next=new Set(chosen);checked?next.add(id):next.delete(id);changeChosen(next);}
  function prepare(){
    if(locked||loading||!sourcePoints)return;
    if(!selectedIds.length){setError('请先选择采集通道。');return;}
    const startIoa=Number(start);
    if(!start.trim()||!Number.isInteger(startIoa)||startIoa<1||startIoa>0xffffff){setError(localForward?'转发起始点号须为 1–16777215 的整数。':'输出起始 IOA 须为 1–16777215 的整数。');return;}
    const first=Number(firstPoint), last=lastPoint.trim()?Number(lastPoint):Infinity;
    if(localForward&&(!Number.isSafeInteger(first)||first<1||(last!==Infinity&&(!Number.isSafeInteger(last)||last<first)))){setError('请输入有效的点号范围，结束点号不能小于起始点号。');return;}
    if(localForward&&!sourcePoints.every(point=>Number.isSafeInteger(point.sourceOrder)&&point.sourceOrder>0&&Number.isSafeInteger(point.sourceSheetOrder)&&point.sourceSheetOrder>0&&typeof point.sourceSheet==='string')){setError('所选通道未完整保存点表原始顺序，请重新导入并核对原点表。');return;}
    const selectedPoints=localForward?sourcePoints.filter(point=>(pointType==='signal'?['single_point','double_point'].includes(point.type):point.type==='analog')&&point.sourceOrder>=first&&point.sourceOrder<=last):sourcePoints;
    try{
      const options={channelIds:selectedIds,points:selectedPoints,pointType,startIoa,useSourceOrder:localForward,revisionRowVersion:page.revisionRowVersion,baseline:JSON.stringify({destination:selected,mappings,ranges})};
      const plan=planIec104ChannelBatch({destination:selected,mappings,ranges,...options});
      setPreview({options,plan});setPreviewPage(1);setError('');
    }catch(e){setPreview(null);setError(localForward?(e.message||'无法生成编号预览，请重试。').replaceAll('输出 IOA','转发点号').replaceAll('起始 IOA','起始点号'):(e.message||'无法生成编号预览，请重试。'));}
  }
  async function apply(){
    if(locked||loading||applying.current||!preview?.plan.rows.length)return;
    applying.current=true;
    try{const message=await onApply(preview.options);if(message){setError(message);setPreview(null);return;}setChosen(new Set());setPreview(null);}
    catch(e){setError(e.message||'无法应用选点，请重试。');}
    finally{applying.current=false;}
  }
  const rows=useMemo(()=>{
   const selectedMappings=new Map(mappings.map(mapping=>[mapping.sourcePointId,mapping]));
   const planned=new Map((preview?.plan.rows||[]).map(row=>[row.point.id,row]));
   const order=new Map(JSON.parse(selectedKey).map((id,index)=>[id,index]));
   return (sourcePoints||[]).filter(point=>!localForward||(pointType==='signal'?['single_point','double_point'].includes(point.type):point.type==='analog')).map(point=>{
    const input=point.inputs?.find(item=>item.enabled&&order.has(item.channelId))||point.inputs?.find(item=>order.has(item.channelId));
    const existing=selectedMappings.get(point.id),candidate=planned.get(point.id);
    const available=point.sourceKind!=='calculated'&&sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected)&&Number.isInteger(input?.ioa)&&input.ioa>=1&&input.ioa<=0xffffff;
    return {point,input,existing,candidate,status:existing?'已加入':localForward&&(point.sourceOrder<Number(firstPoint)||(lastPoint.trim()&&point.sourceOrder>Number(lastPoint)))?'范围外':available?'可新增':'不可转发'};
   }).sort((a,b)=>(order.get(a.input?.channelId)??Infinity)-(order.get(b.input?.channelId)??Infinity)||(localForward?(a.point.sourceSheetOrder??Infinity)-(b.point.sourceSheetOrder??Infinity)||(a.point.sourceOrder??Infinity)-(b.point.sourceOrder??Infinity):(a.input?.ioa??Infinity)-(b.input?.ioa??Infinity))||(a.point.id<b.point.id?-1:a.point.id>b.point.id?1:0));
  },[sourcePoints,mappings,preview,selectedKey,selected,localForward,pointType,firstPoint,lastPoint]);
  const pages=Math.max(1,Math.ceil(rows.length/previewPageSize));
  return <div className="fps-bulk" aria-label="按通道选择转发点">
    <aside className="fps-bulk-channels" aria-label="采集通道">
      <div className="fps-bulk-title"><strong>采集通道</strong><span>已选 {selectedIds.length} / {ordered.length}</span></div>
      <input aria-label="搜索采集通道" placeholder="搜索通道名称" value={query} disabled={locked} onChange={event=>setQuery(event.target.value)}/>
      <div className="fps-bulk-channel-list" role="group" aria-label="选择采集通道">
        {shown.map(channel=><label key={channel.channelId}><input type="checkbox" checked={chosen.has(channel.channelId)} disabled={locked} onChange={event=>toggle(channel.channelId,event.target.checked)}/><span title={channel.name}>{channel.name||channel.channelId}</span></label>)}
        {!shown.length&&<p>没有找到采集通道。</p>}
      </div>
      <div className="fps-bulk-channel-actions"><button type="button" disabled={locked||!ordered.length} onClick={()=>changeChosen(new Set(ordered.slice(0,10).map(channel=>channel.channelId)))}>选前 10 个</button><button type="button" disabled={locked||!ordered.length} onClick={()=>changeChosen(new Set(ordered.map(channel=>channel.channelId)))}>全选通道</button><button type="button" disabled={locked||!chosen.size} onClick={()=>changeChosen(new Set())}>清除</button></div>
      <small>按此列表顺序选择和编号；搜索不改变选择范围。</small>
    </aside>
    <section className="fps-bulk-main" aria-label="批量选择转发点">
      <div className="fps-bulk-title"><strong role="heading" aria-level="2">批量选择转发点</strong><button type="button" disabled={locked||chosen.size>0} title={chosen.size?'请先清除通道选择':''} onClick={onManual}>逐点选择</button></div>
      {localForward&&<div className="fps-bulk-range"><span>每个所选通道的每张工作表</span><label>第 <input aria-label="起始点号" type="number" min="1" step="1" value={firstPoint} disabled={locked} onChange={event=>{invalidate();setFirstPoint(event.target.value);}}/> 号点</label><span>至</span><label>第 <input aria-label="结束点号" type="number" min="1" step="1" placeholder="末尾" value={lastPoint} disabled={locked} onChange={event=>{invalidate();setLastPoint(event.target.value);}}/> 号点</label><small>按各工作表从上到下的顺序，分别从 1 开始</small></div>}
      <div className={`fps-bulk-options${localForward?' fps-bulk-options--separate':''}`}><fieldset disabled={locked}><legend>点类型</legend><div className="fps-bulk-radios">{[['signal','遥信'],['analog','遥测']].map(([value,label])=><label key={value}><input type="radio" name="batch-point-type" checked={pointType===value} onChange={()=>{changeScope();setPointType(value);}}/>{label}</label>)}</div></fieldset>
        {localForward?['signal','analog'].map(kind=><label className="fps-bulk-start" key={kind}><span>{kind==='signal'?'遥信':'遥测'}转发起始点号</span><input aria-label={`${kind==='signal'?'遥信':'遥测'}转发起始点号`} type="number" min="1" max="16777215" step="1" value={starts[kind]??String(nextIoa[kind])} disabled={locked} onChange={event=>{const value=event.target.value;invalidate();setStarts(current=>({...current,[kind]:value}));}}/></label>):<label className="fps-bulk-start"><span>起始输出 IOA</span><input aria-label="起始输出 IOA" type="number" min="1" max="16777215" step="1" value={start} disabled={locked} onChange={event=>{const value=event.target.value;invalidate();setStarts(current=>({...current,[pointType]:value}));}}/></label>}
        <div className="fps-bulk-order"><span>排序规则</span><span>{localForward?'通道顺序、点表原始顺序':'通道顺序、采集 IOA 升序'}</span></div><button type="button" disabled={locked||loading||!sourcePoints||!selectedIds.length} onClick={prepare}>生成编号预览</button>
      </div>
      <p className="fps-bulk-note">{localForward?'遥信、遥测分别设置起始点号，仅新增点连续编号。当前转发通道不支持不同类型使用相同点号；如有冲突，请调整起始点号。':'仅新增点连续编号，已有转发点及地址保持不变；冲突时请调整起始 IOA。'}</p>
      {localForward&&sourcePoints?.some(point=>!Number.isSafeInteger(point.sourceOrder)||point.sourceOrder<1||!Number.isSafeInteger(point.sourceSheetOrder)||point.sourceSheetOrder<1||typeof point.sourceSheet!=='string')&&<p className="sf-error" role="status">所选通道未完整保存点表原始顺序，请重新导入并核对原点表后按点号选择。</p>}
      {error&&<p className="sf-error" role="alert">{error}{!sourcePoints&&selectedIds.length>0&&!loading&&<button type="button" disabled={locked} onClick={()=>setRetry(value=>value+1)}>重试读取</button>}</p>}
      {loading&&<p role="status">正在读取所选通道的采集点，请稍候…</p>}
      <div className="fps-bulk-preview-title"><strong>采集点位</strong>{preview?<span>新增 {preview.plan.rows.length} 点，已加入 {preview.plan.alreadySelected} 点，不可转发 {preview.plan.skipped} 点</span>:sourcePoints&&<span>共 {rows.length} 点，生成预览后显示新增点的{localForward?'转发点号':'输出 IOA'}</span>}</div>
      <div className="fps-table-wrap fps-bulk-preview" role="region" aria-label="采集点位及编号预览" tabIndex={0}>
        <table className="fps-table"><thead><tr><th>采集通道</th>{localForward&&<><th>工作表</th><th>点表序号</th></>}<th>点名称</th><th>类型</th>{!localForward&&<th>采集 IOA</th>}<th>{localForward?'转发点号':'输出 IOA'}</th><th>状态</th></tr></thead><tbody>{rows.slice((previewPage-1)*previewPageSize,previewPage*previewPageSize).map(row=><tr key={row.point.id}><td>{names.get(row.input?.channelId)||row.input?.channelId||'—'}</td>{localForward&&<><td>{row.point.sourceSheet||'点表'}</td><td>{row.point.sourceOrder??'—'}</td></>}<td>{row.point.name}</td><td>{row.point.type==='analog'?'遥测':'遥信'}</td>{!localForward&&<td>{row.input?.ioa??'—'}</td>}<td>{row.existing?.iec104Address?.ioa??row.candidate?.outputIoa??'—'}</td><td>{row.status}</td></tr>)}{!rows.length&&<tr><td className="fps-empty" colSpan={localForward?7:6}>{loading?'正在读取采集点…':!selectedIds.length?'请选择采集通道。':sourcePoints?'所选通道没有该类型的采集点。':'采集点尚未读取。'}</td></tr>}</tbody></table>
      </div>
      {rows.length>0&&<TablePagination pageNumber={previewPage} pageSize={previewPageSize} totalCount={rows.length} totalPages={pages} loading={loading} disabled={locked} onPage={setPreviewPage} onPageSize={value=>{setPreviewPageSize(value);setPreviewPage(1);}}/>}
      <div className="fps-bulk-footer"><span>已选 {selectedIds.length} 个通道{preview?.plan.rows.length?` · 新增${localForward?'转发点号':'输出 IOA'} ${preview.plan.rows[0].outputIoa}–${preview.plan.rows.at(-1).outputIoa}`:''}{localForward&&' · 应用后保存当前转发配置并生效'}</span><button type="button" className="sf-primary" disabled={locked||loading||!preview?.plan.rows.length} onClick={()=>void apply()}>应用到转发点表</button></div>
    </section>
  </div>;
}
