import React, {useEffect, useMemo, useRef, useState} from 'react';
import {pointLabels, sourceEligibility, sourceCanRun} from './model.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {previewIec104Numbering} from './renumber.mjs';
import './forward-point-selection.css';

const addressText=mapping=>mapping.iec104Address?`IOA ${mapping.iec104Address.ioa} · TI ${mapping.iec104Address.typeId}`:mapping.udpAddress?`${mapping.udpAddress.monitorIndex===undefined?'':`索引 ${mapping.udpAddress.monitorIndex} · `}${mapping.udpAddress.key}`:`${mapping.modbusAddress?.table} · ${mapping.modbusAddress?.offset}`;
export function addressConflictIds(mappings) {
  const seen=new Map(),ids=new Set();
  for(const mapping of mappings){const address=mapping.iec104Address,udp=mapping.udpAddress;const keys=address?[`ioa:${address.ioa}`]:udp?[`key:${udp.key}`,...(udp.monitorIndex===undefined?[]:[`index:${udp.monitorIndex}`])]:[];
    for(const key of keys){if(seen.has(key)){ids.add(mapping.sourcePointId);ids.add(seen.get(key));}else seen.set(key,mapping.sourcePointId);}}
  return ids;
}

export function ForwardPointSelection({selected,mappings,client,page,visible,editable,busy,rcdPending,onSourceError,onAdd,onAll,onAddPage,onRemovePage,onBatch,renderAddress,onApplyMapping,onEditorPending,editorReset,onRenumber,ranges=[]}) {
  const [tab,setTab]=useState('selected'),[query,setQuery]=useState(''),[search,setSearch]=useState(''),[channel,setChannel]=useState(''),[type,setType]=useState(''),[status,setStatus]=useState(''),[conflictsOnly,setConflictsOnly]=useState(false);
  const [pageNumber,setPageNumber]=useState(1),[pageSize,setPageSize]=useState(50),[result,setResult]=useState(null),[loading,setLoading]=useState(false),[failure,setFailure]=useState(''),[retry,setRetry]=useState(0);
  const [checked,setChecked]=useState(new Set()),[remove,setRemove]=useState(null),[editor,setEditor]=useState(null),[editError,setEditError]=useState('');
  const [numbering,setNumbering]=useState(false),[startIoa,setStartIoa]=useState('1'),[numberError,setNumberError]=useState('');
  const serial=useRef(0),callbacks=useRef({onSourceError}),list=useRef(null);callbacks.current={onSourceError};
  const conflictIds=useMemo(()=>addressConflictIds(mappings),[mappings]);
  const selectedIds=useMemo(()=>new Set(mappings.map(mapping=>mapping.sourcePointId)),[mappings]);
  const selectedEntries=useMemo(()=>mappings.filter(mapping=>(!status||(status==='enabled')===mapping.enabled)&&(!conflictsOnly||conflictIds.has(mapping.sourcePointId))),[mappings,status,conflictsOnly,conflictIds]);
  const selectedKey=tab==='selected'?JSON.stringify(selectedEntries.map(mapping=>[mapping.mappingId,mapping.sourcePointId])):'';
  const addressMatches=useMemo(()=>search?mappings.filter(mapping=>addressText(mapping).toLocaleLowerCase().includes(search.toLocaleLowerCase())).map(mapping=>mapping.mappingId):[],[mappings,search]);
  const addressKey=tab==='selected'?JSON.stringify([...new Set(addressMatches)].sort()):'';
  useEffect(()=>{setEditor(null);setRemove(null);setEditError('');},[editorReset]);
  useEffect(()=>{onEditorPending?.(!!editor);return()=>onEditorPending?.(false);},[!!editor,onEditorPending]);
  useEffect(()=>{
    const n=++serial.current,abort=new AbortController();
    if(!visible||!page||busy)return()=>abort.abort();
    setLoading(true);setFailure('');
    const entries=tab==='selected'?JSON.parse(selectedKey):null,selectedScope=entries?.map(entry=>entry[1]),addressMatchIds=new Set(tab==='selected'?JSON.parse(addressKey):[]);
    void client.sourcePage({revisionRowVersion:page.revisionRowVersion,pageNumber,pageSize,nodeId:tab==='sources'?selected.nodeId:'',channelId:channel,pointType:type,q:search,acquiredOnly:tab==='sources',...(tab==='selected'?{selectedPointIds:selectedScope,searchSelectionIndexes:entries.flatMap((entry,index)=>addressMatchIds.has(entry[0])?[index]:[])}:{})},abort.signal).then(body=>{
      if(abort.signal.aborted||n!==serial.current)return;setResult({...body,points:body.points.map(point=>entries?{...point,mappingId:entries[point.selectionIndex]?.[0]}:point),key:[tab,search,channel,type,status,conflictsOnly,selectedKey].join('|')});
      if(list.current)list.current.scrollTop=0;
    }).catch(error=>{if(abort.signal.aborted||n!==serial.current)return;setFailure(error.message||'转发点表读取失败，请重试。');if([401,403,409].includes(error.status))callbacks.current.onSourceError?.(error);}).finally(()=>{if(!abort.signal.aborted&&n===serial.current)setLoading(false);});
    return()=>abort.abort();
  },[client,page?.revisionRowVersion,visible,busy,selected.destinationId,selected.nodeId,tab,search,channel,type,status,conflictsOnly,pageNumber,pageSize,selectedKey,addressKey,retry]);
  const locked=busy||rcdPending||loading||!!failure;
  const rows=result?.points||[],names=new Map(rows.map(point=>[point.id,point]));
  const mapped=new Map(mappings.map(mapping=>[mapping.sourcePointId,mapping]));
  const mappingsById=new Map(mappings.map(mapping=>[mapping.mappingId,mapping]));
  const pageMappings=rows.map(point=>mappingsById.get(point.mappingId)).filter(Boolean);
  const selectable=rows.filter(point=>sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected)&&point.sourceKind!=='calculated');
  const unmapped=selectable.filter(point=>!selectedIds.has(point.id));
  const checkedPage=pageMappings.filter(mapping=>checked.has(mapping.mappingId)).length;
  const currentChecked=mappings.filter(mapping=>checked.has(mapping.mappingId));
  const allChecked=pageMappings.length>0&&checkedPage===pageMappings.length;
  const numberingIds=pageMappings.filter(mapping=>checked.has(mapping.mappingId)).map(mapping=>mapping.mappingId);
  let numberPreview=[],previewError='';
  if(numbering)try{numberPreview=previewIec104Numbering(mappings,selected.destinationId,numberingIds,Number(startIoa),ranges);}catch(error){previewError=error.message;}
  const setFilter=(setter,value)=>{setter(value);setPageNumber(1);setChecked(new Set());};
  function switchTab(next){setTab(next);setQuery('');setSearch('');setChannel('');setType('');setStatus('');setConflictsOnly(false);setPageNumber(1);setChecked(new Set());}
  function edit(mapping,point){setEditor({mapping:structuredClone(mapping),point});setEditError('');}
  function apply(){if(!editable)return;const issue=onApplyMapping(editor.mapping);if(issue){setEditError(issue);return;}setEditor(null);}
  return <section className="fps-page" aria-label="转发点维护">
    <div className="fps-card"><div className="fps-tab-row"><div className="pc-tabs fps-tabs" role="tablist" aria-label="转发点列表"><button type="button" role="tab" className="pc-tab" aria-selected={tab==='sources'} disabled={busy||rcdPending} onClick={()=>switchTab('sources')}>采集点</button><button type="button" role="tab" className="pc-tab" aria-selected={tab==='selected'} disabled={busy||rcdPending} onClick={()=>switchTab('selected')}>已选转发点 <span>{mappings.length}</span></button></div><button type="button" className="fps-select-all" title="只选入当前节点已有采集点；日后新增点需再次选择。" disabled={!editable||locked||!selected.nodeId} onClick={onAll}>全选当前节点采集点</button></div>
      <div className="fps-content" role="tabpanel" aria-label={tab==='sources'?'采集点':'已选转发点'}>
        <form className="fps-toolbar" onSubmit={event=>{event.preventDefault();setSearch(query.trim());setPageNumber(1);setChecked(new Set());setRetry(value=>value+1);}}>
          <input aria-label={tab==='sources'?'搜索采集点':'搜索已选点'} placeholder={tab==='sources'?'名称 / ID':'名称 / ID / 输出地址'} maxLength={128} value={query} disabled={busy||rcdPending} onChange={event=>setQuery(event.target.value)}/>
          <select aria-label="采集通道筛选" value={channel} disabled={busy||rcdPending} onChange={event=>setFilter(setChannel,event.target.value)}><option value="">全部采集通道</option>{(result?.channels||[]).map(item=><option value={item.channelId} key={item.channelId}>{item.name||item.channelId}</option>)}</select>
          <select aria-label="点类型筛选" value={type} disabled={busy||rcdPending} onChange={event=>setFilter(setType,event.target.value)}><option value="">全部类型</option>{Object.entries(pointLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select>
          {tab==='selected'&&<select aria-label="转发点启用状态" value={status} disabled={busy||rcdPending} onChange={event=>setFilter(setStatus,event.target.value)}><option value="">全部启用状态</option><option value="enabled">已启用</option><option value="disabled">已停用</option></select>}
          <button type="submit" disabled={busy||rcdPending||loading}>搜索</button>
          {(search||query||channel||type||status||conflictsOnly)&&<button type="button" disabled={busy||rcdPending} onClick={()=>switchTab(tab)}>重置</button>}
        </form>
        <div className="fps-batch-bar">{tab==='sources'?<><span>本页已选 {rows.filter(point=>selectedIds.has(point.id)).length} 点</span><button type="button" disabled={!editable||locked||!selected.nodeId||!unmapped.length} onClick={()=>onAddPage(selectable)}>全选本页</button><button type="button" disabled={!editable||locked||!rows.some(point=>selectedIds.has(point.id))} onClick={()=>onRemovePage(rows)}>取消本页</button></>:<><span>已勾选 {currentChecked.length} 点</span>{selected.protocol==='iec104Server'&&<button type="button" disabled={!editable||locked} onClick={()=>{setNumbering(value=>!value);setNumberError('');}}>批量编号</button>}<button type="button" disabled={!editable||locked||!currentChecked.length} onClick={()=>onBatch(currentChecked.map(item=>item.mappingId),'enable')}>批量启用</button><button type="button" disabled={!editable||locked||!currentChecked.length} onClick={()=>onBatch(currentChecked.map(item=>item.mappingId),'disable')}>批量停用</button><button type="button" disabled={!editable||locked||!currentChecked.length} onClick={()=>setRemove(currentChecked)}>移除所选</button><button type="button" disabled={!checked.size} onClick={()=>setChecked(new Set())}>取消勾选</button></>}{conflictIds.size>0&&<button type="button" className="fps-conflicts" disabled={busy||rcdPending} onClick={()=>{setTab('selected');setConflictsOnly(true);setSearch('');setQuery('');setChannel('');setType('');setStatus('');setPageNumber(1);}}>仅看地址冲突（{conflictIds.size} 点）</button>}</div>
        {tab==='selected'&&numbering&&<div className="fps-numbering"><label>输出起始 IOA<input type="number" min="1" max="16777215" aria-label="输出起始 IOA" value={startIoa} disabled={!editable||locked} onChange={event=>{setStartIoa(event.target.value);setNumberError('');}}/></label><p>按本页勾选点的表格顺序连续分配；其他点保持原地址。</p>{(numberError||previewError)?<p className="sf-error" role="alert">{numberError||previewError}</p>:<p>预览：{numberPreview.map(item=>`${names.get(mappingsById.get(item.mappingId)?.sourcePointId)?.name||item.mappingId} ${item.oldIoa} → ${item.ioa}`).join('；')}</p>}<button type="button" className="sf-primary" disabled={!editable||locked||!!previewError} onClick={()=>{const error=onRenumber(numberingIds,Number(startIoa));if(error)setNumberError(error);else{setNumbering(false);setChecked(new Set());}}}>应用到所选点</button></div>}
        {loading&&<p className="fps-load-state" role="status">正在读取点表…</p>}
        {failure?<div className="fps-load-error" role="alert">{failure}<button type="button" disabled={busy||rcdPending} onClick={()=>setRetry(value=>value+1)}>重试读取</button></div>:<>
          <div className="fps-table-wrap" role="region" aria-label={tab==='sources'?'采集点表':'已选转发点表'} tabIndex={0} ref={list} aria-busy={loading}>
            <table className="fps-table"><thead><tr>{tab==='selected'&&<th><input type="checkbox" aria-label="勾选本页" checked={allChecked} disabled={locked||!pageMappings.length} onChange={event=>{const next=new Set(checked);for(const mapping of pageMappings){if(event.target.checked)next.add(mapping.mappingId);else next.delete(mapping.mappingId);}setChecked(next);}}/></th>}<th>序号</th><th>点名称</th><th>类型</th><th>采集通道</th>{tab==='selected'&&<th>采集地址</th>}<th>{tab==='sources'?'采集地址':'输出地址'}</th><th>{tab==='sources'?'选择':'启用'}</th>{tab==='selected'&&<th>操作</th>}</tr></thead><tbody>{rows.map((point,index)=>{const mapping=tab==='selected'?mappingsById.get(point.mappingId):mapped.get(point.id),eligibility=sourceEligibility(point,selected.nodeId);const inputs=point.inputs.filter(input=>input.enabled),input=inputs.length===1?inputs[0]:point.inputs[0];const channelName=result.channels.find(item=>item.channelId===input?.channelId)?.name||input?.channelId||'—';const conflict=tab==='selected'&&conflictIds.has(point.id),supported=sourceCanRun(point,selected);return <tr key={point.mappingId||point.id} className={conflict?'fps-conflict-row':undefined}>
              {tab==='selected'&&<td><input type="checkbox" aria-label={`勾选 ${point.name}`} checked={!!mapping&&checked.has(mapping.mappingId)} disabled={locked||!mapping} onChange={event=>{const next=new Set(checked);if(event.target.checked)next.add(mapping.mappingId);else next.delete(mapping.mappingId);setChecked(next);}}/></td>}
              <td>{((result?.pageNumber||1)-1)*pageSize+index+1}</td><td><span className="fps-name" title={point.id}>{point.name||point.id}</span>{!eligibility.eligible&&<small className="fps-warning">{eligibility.reason}</small>}{!supported&&tab==='sources'&&<small className="fps-warning">当前协议不支持此类型</small>}{point.sourceKind==='calculated'&&<small>计算点（保留原配置）</small>}</td><td>{pointLabels[point.type]||point.type}{point.unit&&<span className="fps-inline-meta"> · {point.unit}</span>}</td><td title={input?.channelId}>{channelName}{point.inputs.length>1&&<small>{point.inputs.length} 个来源</small>}</td>{tab==='selected'&&<td>{input?<><span>{input.ioa}</span><span className="fps-inline-meta"> · TI {input.typeId}</span></>:'—'}</td>}<td>{tab==='sources'?input?<><span>{input.ioa}</span><span className="fps-inline-meta"> · TI {input.typeId}</span></>:'—':mapping?<><span className="fps-output" title={addressText(mapping)}>{addressText(mapping)}</span>{conflict&&<small className="fps-warning">输出地址重复</small>}{mapping.operation!=='direct'&&<small>转换：{mapping.operation==='boolInvert'?'单点取反':`比例 ${mapping.scale}，偏移 ${mapping.offset}`}</small>}</>:'映射已变化'}</td>
              <td>{tab==='sources'?<input type="checkbox" checked={selectedIds.has(point.id)} disabled={!editable||locked||!selected.nodeId||(!selectedIds.has(point.id)&&(!eligibility.eligible||!supported||point.sourceKind==='calculated'||mappings.length>=200000))} aria-label={`选择采集点 ${point.name}`} onChange={event=>event.target.checked?onAdd(point):onRemovePage([point])}/>:mapping&&<input type="checkbox" aria-label={`启用 ${point.name}`} checked={mapping.enabled} disabled={!editable||locked} onChange={event=>onBatch([mapping.mappingId],event.target.checked?'enable':'disable')}/>}</td>{tab==='selected'&&<td>{mapping&&<div className="fps-row-actions"><button type="button" aria-label={`编辑 ${point.name} 输出地址`} disabled={!editable||locked} onClick={()=>edit(mapping,point)}>编辑</button><button type="button" aria-label={`移除 ${point.name}`} disabled={!editable||locked} onClick={()=>setRemove([mapping])}>移除</button></div>}</td>}
            </tr>;})}{!rows.length&&<tr><td className="fps-empty" colSpan={tab==='sources'?7:9}>{loading?'正在读取点表…':tab==='sources'?'没有找到采集点。':mappings.length?'没有找到匹配的已选点。':'还没有选择转发点。'}</td></tr>}</tbody></table>
          </div>
          <TablePagination pageNumber={result?.pageNumber||1} pageSize={pageSize} totalCount={result?.totalCount??null} totalPages={result?.totalPages||1} loading={loading} disabled={locked} onPage={setPageNumber} onPageSize={value=>{setPageSize(value);setPageNumber(1);}}/>
        </>}
      </div>
    </div>
    {editor&&<Dialog title="编辑输出地址" busy={busy||rcdPending} onClose={()=>setEditor(null)} footer={<><span className="sf-apply-note">确定后还需保存草稿，发布后生效。</span><button type="button" disabled={busy||rcdPending} onClick={()=>setEditor(null)}>取消</button><button type="button" className="eg-button primary" disabled={!editable||rcdPending} onClick={apply}>确定</button></>}><p className="fps-edit-name">{editor.point.name}</p><div className="fps-address-form">{renderAddress(editor.mapping,editor.point,(key,values)=>{setEditor(current=>({...current,mapping:{...current.mapping,[key]:{...current.mapping[key],...values}}}));setEditError('');})}</div>{editError&&<p className="sf-error" role="alert">{editError}</p>}</Dialog>}
    {remove&&<Dialog title="移除转发点" onClose={()=>setRemove(null)} busy={busy||rcdPending} footer={<><button type="button" disabled={busy||rcdPending} onClick={()=>setRemove(null)}>取消</button><button type="button" className="eg-button danger" disabled={!editable||rcdPending} onClick={()=>{onBatch(remove.map(item=>item.mappingId),'remove');setChecked(current=>new Set([...current].filter(id=>!remove.some(item=>item.mappingId===id))));setRemove(null);}}>确认移除</button></>}><p>从“{selected.name}”移除 {remove.length} 个转发点？原采集点保持不变。</p></Dialog>}
  </section>;
}
