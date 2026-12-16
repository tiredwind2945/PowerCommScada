import {forwardCounterTab,forwardMaintenanceKind,supportsCounterForwarding} from './forward-point-tabs.mjs';
import {PointPasteDialog} from '../points/PointPasteDialog.jsx';
import {readPointPaste} from '../points/point-paste.mjs';
import {PointEditorContainer} from '../points/PointMaintenanceLayout.jsx';
import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {pointLabels, sourceEligibility, sourceCanRun} from './model.mjs';
import {maintenancePointKind, maintenancePointKinds, maintenancePointTypeLabel} from '../points/point-entry.mjs';
import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import {PointTypeTabs,fourRemotePointTabs} from '../../shared/ui/PointTypeTabs.jsx';
import {PointNameResizeHandle,pointTableWidth,usePointSequenceColumn} from '../../shared/ui/PointNameResizeHandle.jsx';
import {Dialog, Icon} from '../../shared/ui/engineering-ui.jsx';
import {Iec104ChannelSelection} from './Iec104ChannelSelection.jsx';
import {ForwardPointInsert} from './ForwardPointInsert.jsx';
import {EngineeringForwardControlMappings} from './EngineeringForwardControlMappings.jsx';
import {LocalControlRoutePanel} from './LocalControlRoutePanel.jsx';
import '../../shared/ui/point-maintenance.css';
import './forward-point-selection.css';

const telemetryKind=type=>forwardMaintenanceKind(type,maintenancePointKind(type));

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

export function ForwardPointSelection({selected,mappings,client,page,visible,editable,busy,rcdPending,onSourceError,onAdd,onAll,onApplyChannelBatch,onAddPage,onRemovePage,onBatch,onInsert,onPlanPaste,onApplyPaste,renderAddress,onApplyMapping,onEditorPending,localForward=false,editorReset,onFinishSelection,ranges=[],initialTab='selected',readOnly=false,
  controlContext=null,forwardKind,onForwardKindChange,controlSaveSlot,controlScopeEditable=false,controlScopeAmbiguous=false,pointNames,controlMappings=[],controlPoints=[],onControlMappings}) {
  const [tab,setTab]=useState(initialTab),[query,setQuery]=useState(''),[search,setSearch]=useState(''),[channel,setChannel]=useState(''),[type,setType]=useState(''),[conflictsOnly,setConflictsOnly]=useState(false);
  const [pageNumber,setPageNumber]=useState(1),[pageSize,setPageSize]=useState(50),[result,setResult]=useState(null),[loading,setLoading]=useState(false),[failure,setFailure]=useState(''),[retry,setRetry]=useState(0);
  const [remove,setRemove]=useState(null),[editor,setEditor]=useState(null),[insert,setInsert]=useState(null),[editError,setEditError]=useState('');
  const [paste,setPaste]=useState(null),pasteRead=useRef(null);
  useEffect(()=>()=>pasteRead.current?.abort(),[]);
  const [manualSelection,setManualSelection]=useState(false),[batchPending,setBatchPending]=useState(false);
  const sequenceColumn=usePointSequenceColumn();
  const [pointNameWidth,setPointNameWidth]=useState(null),[ownedKind,setOwnedKind]=useState('signal'),[controlPending,setControlPending]=useState(false);
  const serial=useRef(0),callbacks=useRef({onSourceError}),list=useRef(null);callbacks.current={onSourceError};
  const typeTabsId=useId();
  const choosingSources=tab==='sources';
  const unified=!!controlContext;
  const selectedKind=forwardKind??ownedKind;
  const showingControl=unified&&!choosingSources&&['control','setpoint'].includes(selectedKind);
  const maintenanceKind=unified?telemetryKind:maintenancePointKind;
  const conflictIds=useMemo(()=>addressConflictIds(mappings),[mappings]);
  const selectedIds=useMemo(()=>new Set(mappings.map(mapping=>mapping.sourcePointId)),[mappings]);
  const availableTypes=useMemo(()=>{
    if(unified)return [...fourRemotePointTabs,forwardCounterTab];
    const matching=conflictsOnly?mappings.filter(mapping=>conflictIds.has(mapping.sourcePointId)):mappings;
    const kinds=new Set(matching.map(mapping=>maintenancePointKind(mapping.expectedPointType)));
    return maintenancePointKinds.filter(([kind])=>kinds.has(kind));
  },[mappings,conflictsOnly,conflictIds,unified]);
  const activeType=choosingSources?type:unified?selectedKind:
    availableTypes.some(([kind])=>kind===type)?type:availableTypes[0]?.[0]||'';
  const selectedEntries=useMemo(()=>{
    const entries=mappings.filter(mapping=>(!conflictsOnly||conflictIds.has(mapping.sourcePointId))
      &&(!activeType||maintenanceKind(mapping.expectedPointType)===activeType));
    if(selected.protocol==='iec104Server')entries.sort((a,b)=>(a.iec104Address?.ioa??0)-(b.iec104Address?.ioa??0)||(a.mappingId<b.mappingId?-1:a.mappingId>b.mappingId?1:0));
    return entries;
  },[mappings,conflictsOnly,conflictIds,selected.protocol,activeType,maintenanceKind]);
  const unsupportedCounter=unified&&!choosingSources&&activeType==='other'&&!supportsCounterForwarding(selected);
  const selectedKey=useMemo(()=>choosingSources?'':JSON.stringify(selectedEntries.map(mapping=>[mapping.mappingId,mapping.sourcePointId])),[choosingSources,selectedEntries]);
  const requestKey=JSON.stringify([page?.revisionRowVersion,selected.destinationId,selected.nodeId,tab,search,channel,activeType,pageNumber,pageSize]);
  useEffect(()=>{setEditor(null);setRemove(null);setInsert(null);setPaste(null);pasteRead.current?.abort();setEditError('');},[editorReset]);
  const pointEditPending=!!editor||!!insert||!!paste||batchPending||controlPending;
  useEffect(()=>{onEditorPending?.(pointEditPending);return()=>onEditorPending?.(false);},[pointEditPending,onEditorPending]);
  useEffect(()=>{
    const n=++serial.current,abort=new AbortController();
    if(!visible||!page||busy||showingControl){setLoading(false);return()=>abort.abort();}
    setLoading(true);setFailure('');
    const entries=tab==='selected'?JSON.parse(selectedKey):null,selectedScope=entries?.map(entry=>entry[1]);
    void client.sourcePage({revisionRowVersion:page.revisionRowVersion,pageNumber,pageSize,nodeId:choosingSources?selected.nodeId:'',channelId:channel,pointType:choosingSources?activeType:'',q:search,acquiredOnly:choosingSources,...(!choosingSources?{selectedPointIds:selectedScope}:{})},abort.signal).then(body=>{
      if(abort.signal.aborted||n!==serial.current)return;setResult({...body,points:body.points.map(point=>entries?{...point,mappingId:entries[point.selectionIndex]?.[0]}:point),key:requestKey,selectedKey});
      if(list.current)list.current.scrollTop=0;
    }).catch(error=>{if(abort.signal.aborted||n!==serial.current)return;setFailure(true);callbacks.current.onSourceError?.(error);}).finally(()=>{if(!abort.signal.aborted&&n===serial.current)setLoading(false);});
    return()=>abort.abort();
  },[client,visible,busy,requestKey,selectedKey,retry,showingControl]);
  const filtersLocked=busy||rcdPending||loading||!!editor||!!remove||!!insert||!!paste;
  const currentResult=result?.key===requestKey&&result.selectedKey===selectedKey?result:null;
  const locked=filtersLocked||!!failure||!currentResult;
  const rows=currentResult?.points||[];
  const listRegion=!choosingSources&&availableTypes.length
    ?{role:'tabpanel',id:`${typeTabsId}-panel`,'aria-labelledby':`${typeTabsId}-${activeType}`}
    :{role:'region','aria-label':choosingSources?'采集点表':'已选转发点表'};
  const mapped=new Map(mappings.map(mapping=>[mapping.sourcePointId,mapping]));
  const mappingsById=new Map(mappings.map(mapping=>[mapping.mappingId,mapping]));
  const selectable=rows.filter(point=>sourceEligibility(point,selected.nodeId).eligible&&sourceCanRun(point,selected)&&point.sourceKind!=='calculated');
  const unmapped=selectable.filter(point=>!selectedIds.has(point.id));
  const setFilter=(setter,value)=>{setter(value);setPageNumber(1);};
  const changeMaintenanceType=kind=>{
    if(!unified){setFilter(setType,kind);return;}
    (onForwardKindChange??setOwnedKind)(kind);
    setQuery('');setSearch('');setConflictsOnly(false);setPageNumber(1);
  };
  const typeTabs=<PointTypeTabs types={availableTypes} value={activeType} id={typeTabsId} label="转发点类型"
    disabled={filtersLocked||controlPending} onChange={changeMaintenanceType}/>;
  if(showingControl)return <section className="fps-page" aria-label="转发点维护">
    <div className="eg-list-pane ps-point-list fps-maintenance">
      <div className="eg-pane-heading">{typeTabs}</div>
      <div className="fps-control-pane" {...listRegion} tabIndex={0}>
        {selected.protocol==='iec104Server'&&selected.iec104Server?.commonAddress?
          (controlContext.localForward?<LocalControlRoutePanel key={editorReset} context={controlContext} kind={activeType}
            commonAddress={selected.iec104Server.commonAddress} scopeEditable={controlScopeEditable}
            ambiguous={controlScopeAmbiguous} saveSlot={controlSaveSlot} pointNames={pointNames} onPendingChange={setControlPending}/>:
          <EngineeringForwardControlMappings key={JSON.stringify([selected.destinationId,activeType,editorReset])} destination={selected} kind={activeType}
            mappings={controlMappings} points={controlPoints} pointNames={pointNames} page={page} client={client} revisionRowVersion={page?.revisionRowVersion} editable={controlScopeEditable} onChange={onControlMappings} onPendingChange={setControlPending}/>):
          <div className="eg-empty"><strong>此转发目标不支持{activeType==='control'?'遥控':'遥调'}</strong><small>请选择 IEC 104 转发目标。</small></div>}
      </div>
    </div>
  </section>;
  async function reviewPaste(text){
    pasteRead.current?.abort();
    const abort=new AbortController();pasteRead.current=abort;
    const lines=readPointPaste(text);
    const matches=[];
    for(const {line,name} of lines){
      if(name.length>128)throw Error(`第 ${line} 行：点名超过 128 字。`);
      const found=new Map();
      let number=1;
      for(;;){
        const body=await client.sourcePage({revisionRowVersion:page.revisionRowVersion,nodeId:selected.nodeId,
          q:name,pageNumber:number,pageSize:100,acquiredOnly:true},abort.signal);
        if(body.revisionRowVersion!==page.revisionRowVersion||body.pageNumber!==number)throw Error('采集来源已变化，请重新读取。');
        for(const point of body.points){
          if(point.name!==name)continue;
          const referenceType=paste.reference?.mapping.expectedPointType;
          if(referenceType?point.type!==referenceType:maintenanceKind(point.type)!==activeType)continue;
          found.set(point.id,point);
        }
        if(found.size>1)throw Error(`第 ${line} 行：存在多个同名采集点「${name}」，请改用单点选择。`);
        if(number>=body.totalPages)break;
        if(number>=20)throw Error(`第 ${line} 行：搜索结果过多，无法确认名称唯一，请改用单点选择。`);
        number++;
      }
      const point=found.values().next().value;
      if(!point)throw Error(`第 ${line} 行：当前类型找不到采集点「${name}」。`);
      matches.push(point);
    }
    if(abort.signal.aborted)throw new DOMException('已取消读取','AbortError');
    const preview=onPlanPaste(matches,paste.reference);
    return matches.map((point,index)=>({name:point.name,point,baseline:preview.before,
      detail:[preview.details[index],index===0&&preview.shifted?`已有 ${preview.shifted} 点的输出点号将顺延`:''].filter(Boolean).join('；')}));
  }
  function closePaste(){pasteRead.current?.abort();setPaste(null);}
  function switchTab(next){setTab(next);setQuery('');setSearch('');setChannel('');setType('');setConflictsOnly(false);setPageNumber(1);}
  function edit(mapping,point){setEditor({mapping:structuredClone(mapping),point});setEditError('');}
  function apply(){if(!editable)return;const issue=onApplyMapping(editor.mapping);if(issue){setEditError(issue);return;}setEditor(null);}
  if(tab==='sources'&&selected.protocol==='iec104Server'&&!manualSelection)return <section className="fps-page" aria-label="转发点维护"><div className="fps-card"><div className="fps-heading fps-list-heading"><h2>选择采集点 <span>{mappings.length} 点</span></h2><div className="fps-heading-actions"><button type="button" disabled={busy||rcdPending||batchPending} onClick={()=>{switchTab('selected');onFinishSelection?.();}}>返回转发点表</button></div></div>
    {failure?<div className="fps-load-error" role="alert">{failure}<button type="button" onClick={()=>setRetry(value=>value+1)}>重试读取</button></div>:<Iec104ChannelSelection selected={selected} mappings={mappings} ranges={ranges} channels={result?.channels||[]} client={client} page={page} editable={editable&&!rcdPending} busy={busy||loading} localForward={localForward} onSourceError={onSourceError} onPendingChange={setBatchPending} onManual={()=>setManualSelection(true)} onApply={async options=>{const error=await onApplyChannelBatch(options);if(!error){switchTab('selected');onFinishSelection?.();}return error;}}/>}
  </div></section>;
  return <section className="fps-page" aria-label="转发点维护">
    <div className="eg-list-pane ps-point-list fps-maintenance">
      <div className="eg-pane-heading">
        {!choosingSources&&typeTabs}
        <form className="eg-toolbar eg-point-toolbar eg-data-toolbar" onSubmit={event=>{event.preventDefault();if(filtersLocked)return;setSearch(query.trim());setPageNumber(1);setRetry(value=>value+1);}}>
          {choosingSources&&<>
            <select aria-label="采集通道筛选" value={channel} disabled={filtersLocked} onChange={event=>setFilter(setChannel,event.target.value)}><option value="">全部采集通道</option>{(result?.channels||[]).map(item=><option value={item.channelId} key={item.channelId}>{item.name||item.channelId}</option>)}</select>
            <select aria-label="点类型筛选" value={type} disabled={filtersLocked} onChange={event=>setFilter(setType,event.target.value)}><option value="">全部类型</option>{Object.entries(pointLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select>
          </>}
          <label className="eg-search"><Icon name="search"/><input type="search" aria-label={choosingSources?'搜索采集点':'搜索已选点'} placeholder="搜索名称或点位 ID" maxLength={128} value={query} disabled={busy||rcdPending} onChange={event=>setQuery(event.target.value)}/></label>
          <button type="submit" className="eg-button" disabled={filtersLocked}>搜索</button>
          {(search||channel||(choosingSources&&type)||conflictsOnly)&&<button type="button" className="eg-button" disabled={filtersLocked} onClick={()=>switchTab(tab)}>重置</button>}
          {!choosingSources&&!readOnly&&!unsupportedCounter&&<button type="button" className="eg-button" disabled={!editable||filtersLocked||!page} onClick={()=>setPaste({reference:null})}>粘贴添加</button>}
          {choosingSources?<>{selected.protocol==='iec104Server'?<button type="button" className="eg-button" disabled={filtersLocked} onClick={()=>setManualSelection(false)}>按通道批量选择</button>:<button type="button" className="eg-button" title="只选入当前节点已有采集点；日后新增点需再次选择。" disabled={!editable||locked||!selected.nodeId} onClick={onAll}>全选当前节点采集点</button>}
            <button type="button" className="eg-button primary" disabled={busy||rcdPending} onClick={()=>{switchTab('selected');onFinishSelection?.();}}>完成选点</button></>
             :!readOnly&&!unsupportedCounter&&<button type="button" className="eg-button primary" disabled={!editable||filtersLocked} onClick={()=>{setManualSelection(activeType==='other');switchTab('sources');if(activeType==='other')setType('counter');}}><Icon name="plus"/>添加点</button>}
        </form>
      </div>
      {(choosingSources||conflictIds.size>0)&&<div className="fps-batch-bar">{choosingSources&&<><span>本页已选 {rows.filter(point=>selectedIds.has(point.id)).length} 点</span><button type="button" className="eg-button" disabled={!editable||locked||!selected.nodeId||!unmapped.length} onClick={()=>onAddPage(selectable)}>全选本页</button><button type="button" className="eg-button" disabled={!editable||locked||!rows.some(point=>selectedIds.has(point.id))} onClick={()=>onRemovePage(rows)}>取消本页</button></>}{conflictIds.size>0&&<button type="button" className="eg-button fps-conflicts" disabled={filtersLocked} onClick={()=>{switchTab('selected');onFinishSelection?.();setConflictsOnly(true);}}>仅看地址冲突（{conflictIds.size} 点）</button>}</div>}
      {unsupportedCounter&&<p role="status">此转发目标暂不支持新增遥脉转发。</p>}
      {rows.length&&!failure?
          <div className="eg-table-wrap ps-point-table-wrap" {...listRegion} tabIndex={0} ref={list} aria-busy={loading}>
            <table className="eg-data-table ps-point-table" style={pointTableWidth(412+(choosingSources?0:150)+(choosingSources||readOnly?0:154)+sequenceColumn.width,choosingSources?null:pointNameWidth)}>
              <colgroup>
                {sequenceColumn.col}<col style={{width:choosingSources?undefined:pointNameWidth??undefined}}/>
                <col className="ps-col-type"/><col className="fps-col-channel"/><col className="ps-col-address"/>
                {!choosingSources&&<col className="fps-col-output"/>}<col className="fps-col-switch"/>
                {!choosingSources&&!readOnly&&<col className="ps-col-actions"/>}
              </colgroup>
              <thead><tr>
                {sequenceColumn.heading}
                <th scope="col" className={choosingSources?undefined:'ps-point-name-heading'}>点名称
                  {!choosingSources&&<PointNameResizeHandle width={pointNameWidth} onResize={setPointNameWidth} onReset={()=>setPointNameWidth(null)}/>}
                </th>
                <th scope="col">类型</th><th scope="col">采集通道</th><th scope="col">采集地址</th>
                {!choosingSources&&<th scope="col">输出地址</th>}
                <th scope="col">{choosingSources?'选择':'启用'}</th>
                {!choosingSources&&!readOnly&&<th scope="col">操作</th>}
              </tr></thead>
              <tbody>{rows.map((point,index)=>{
                const mapping=choosingSources?mapped.get(point.id):mappingsById.get(point.mappingId);
                const eligibility=sourceEligibility(point,selected.nodeId);
                const inputs=point.inputs.filter(input=>input.enabled);
                const input=inputs.length===1?inputs[0]:point.inputs[0];
                const channelName=currentResult.channels.find(item=>item.channelId===input?.channelId)?.name||input?.channelId||'—';
                const conflict=!choosingSources&&conflictIds.has(point.id);
                const supported=sourceCanRun(point,selected);
                const name=point.name||point.id;
                const nameTitle=`${name}（ID：${point.id}）`;
                return <tr key={point.mappingId||point.id} className={conflict?'fps-conflict-row':undefined}>
                  <td className="ps-point-row-index">{(currentResult.pageNumber-1)*pageSize+index+1}</td>
                  <td>
                    {choosingSources||!mapping||readOnly?<span className="fps-name" title={nameTitle}>{name}</span>
                      :<button className="ps-point-name" type="button" title={nameTitle} disabled={!editable||locked} onClick={()=>edit(mapping,point)}>{name}</button>}
                    {!eligibility.eligible&&<small className="fps-warning">{eligibility.reason}</small>}
                    {!supported&&choosingSources&&<small className="fps-warning">当前协议不支持此类型</small>}
                    {point.sourceKind==='calculated'&&<small>计算点（保留原配置）</small>}
                  </td>
                  <td>{maintenancePointTypeLabel(point.type)}{point.unit&&<span className="fps-inline-meta"> · {point.unit}</span>}</td>
                  <td title={`${channelName}${input?.channelId?`（${input.channelId}）`:''}`}>{channelName}
                    {point.inputs.length>1&&<small>{point.inputs.length} 个来源</small>}
                  </td>
                  <td className="ps-point-address"><SourceAddress input={input}/></td>
                  {!choosingSources&&<td className="ps-point-address">{mapping?<><span className="fps-output" title={addressText(mapping)}>{addressText(mapping)}</span>
                    {conflict&&<small className="fps-warning">输出地址重复</small>}
                    {mapping.operation!=='direct'&&<small>转换：{mapping.operation==='boolInvert'?'单点取反':`比例 ${mapping.scale}，偏移 ${mapping.offset}`}</small>}
                  </>:'映射已变化'}</td>}
                  <td>{choosingSources?<input type="checkbox" checked={selectedIds.has(point.id)}
                    disabled={!editable||locked||!selected.nodeId||(!selectedIds.has(point.id)&&(!eligibility.eligible||!supported||point.sourceKind==='calculated'||mappings.length>=200000))}
                    aria-label={`选择采集点 ${point.name}`} onChange={event=>event.target.checked?onAdd(point):onRemovePage([point])}/>
                    :readOnly?(mapping?.enabled?'已启用':'已停用'):mapping&&<input type="checkbox" aria-label={`启用 ${point.name}`} checked={mapping.enabled} disabled={!editable||locked}
                      onChange={event=>onBatch([mapping.mappingId],event.target.checked?'enable':'disable')}/>}
                  </td>
                  {!choosingSources&&!readOnly&&<td>{mapping&&<div className="ps-point-row-actions">
                    <button className="ps-point-action" type="button" aria-label={`编辑 ${point.name} 输出地址`} disabled={!editable||locked} onClick={()=>edit(mapping,point)}>编辑</button>
                    <button className="ps-point-action" type="button" aria-label={`参考 ${point.name} 插入点`} title={selected.protocol==='iec104Server'?'在此点之后插入同类型采集点':'当前协议暂不支持插入'}
                      disabled={!editable||locked||selected.protocol!=='iec104Server'} onClick={()=>setInsert({mapping:structuredClone(mapping),point,baseline:JSON.stringify({destination:selected,mappings,ranges})})}>插入</button>
                    <button className="ps-point-action" type="button" aria-label={`移除 ${point.name}`} disabled={!editable||locked} onClick={()=>setRemove([mapping])}>移除</button>
                  </div>}</td>}
                </tr>;
              })}</tbody>
            </table>
          </div>
          :<div className="eg-empty" {...listRegion} tabIndex={0} aria-busy={loading}>
            <strong>{failure?'点表读取失败':loading||busy||visible&&page&&!currentResult?'正在读取点表':choosingSources?'没有找到采集点':mappings.length?'没有找到匹配的转发点':'暂无转发点'}</strong>
            {failure&&<button type="button" className="eg-button" disabled={filtersLocked} onClick={()=>setRetry(value=>value+1)}>重新读取</button>}
          </div>}
      <TablePagination pageNumber={currentResult?.pageNumber||1} pageSize={pageSize} totalCount={currentResult?.totalCount??null} totalPages={currentResult?.totalPages||1} loading={loading} disabled={locked} onPage={setPageNumber} onPageSize={value=>{setPageSize(value);setPageNumber(1);}}/>
    </div>
    {insert&&<ForwardPointInsert reference={insert} selected={selected} mappings={mappings} client={client} page={page} busy={busy||rcdPending} editable={editable} localForward={localForward} onSourceError={onSourceError} onClose={()=>setInsert(null)} onPaste={()=>{setPaste({reference:insert});setInsert(null);}} onInsert={onInsert}/>}
    {paste&&<PointPasteDialog title={paste.reference?'粘贴插入转发点':'粘贴添加转发点'} busy={busy||rcdPending}
      prompt="粘贴 Excel 中的一列点名，或每行一个点名。只按当前类型精确匹配已有采集点；确认后仍需点击「保存并生效」。"
      onClose={closePaste} review={reviewPaste} onApply={async rows=>{onApplyPaste(rows.map(row=>row.point),paste.reference,rows[0]?.baseline);}}/>}
    {editor&&<PointEditorContainer title="编辑输出地址" drawer busy={busy||rcdPending} onClose={()=>setEditor(null)} footer={<><button type="button" disabled={busy||rcdPending} onClick={()=>setEditor(null)}>取消</button><button type="button" className="eg-button primary" disabled={!editable||rcdPending} onClick={apply}>确定</button></>}><p className="fps-edit-name">{editor.point.name}</p><div className="fps-address-form">{renderAddress(editor.mapping,editor.point,(key,values)=>{setEditor(current=>({...current,mapping:{...current.mapping,[key]:{...current.mapping[key],...values}}}));setEditError('');})}</div>{editError&&<p className="sf-error" role="alert">{editError}</p>}</PointEditorContainer>}
    {remove&&<Dialog title="移除转发点" onClose={()=>setRemove(null)} busy={busy||rcdPending} footer={<><button type="button" disabled={busy||rcdPending} onClick={()=>setRemove(null)}>取消</button><button type="button" className="eg-button danger" disabled={!editable||rcdPending} onClick={()=>{onBatch(remove.map(item=>item.mappingId),'remove');setRemove(null);}}>确认移除</button></>}><p>从“{selected.name}”移除 {remove.length} 个转发点？原采集点保持不变。</p></Dialog>}
  </section>;
}
