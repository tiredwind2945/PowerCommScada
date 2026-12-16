import {maxForwardControlRoutes} from './control-capacity.mjs';
import {ForwardControlTable,ForwardControlToolbar} from './ForwardControlMaintenance.jsx';
import {CommandPointAddressField} from '../points/CommandPointAddressField.jsx';
import {numberedOption,optionNumbers} from '../points/numbered-options.mjs';
import {PointPasteDialog} from '../points/PointPasteDialog.jsx';
import {readPointPaste} from '../points/point-paste.mjs';
import {PointEditorContainer} from '../points/PointMaintenanceLayout.jsx';
import React,{useEffect,useId,useRef,useState} from 'react';
import {insertAfter} from '../points/insert-after.mjs';
import './local-control-routes.css';

const labels={open:'分闸',close:'合闸',setpoint:'遥调'};
const kindOf=row=>row.action==='setpoint'?'setpoint':'control';
const rowKey=row=>JSON.stringify([row.destinationId,row.action,row.ioa,row.targetId]);
export function EngineeringForwardControlMappings({destination,kind,mappings,points,pointNames,client,revisionRowVersion,editable,page,onChange,onPendingChange}){
  const [targetId,setTargetId]=useState(''),[ioa,setIoa]=useState(''),[error,setError]=useState('');
  const options=points.filter(t=>t.nodeId===destination.nodeId&&kindOf(t)===kind);
  const rows=mappings.filter(row=>row.destinationId===destination.destinationId&&kindOf(row)===kind);
  const writable=editable;
  const [afterKey,setAfterKey]=useState('');
  const formId=useId();
  const [mode,setMode]=useState(''),[editing,setEditing]=useState(null),[query,setQuery]=useState(''),[search,setSearch]=useState(''),[find,setFind]=useState('');
  const [pasting,setPasting]=useState(null),read=useRef(null);
  const pending=!!mode||!!pasting;
  useEffect(()=>{onPendingChange?.(pending);return()=>onPendingChange?.(false);},[pending,onPendingChange]);
  useEffect(()=>()=>read.current?.abort(),[]);
  function closePaste(){read.current?.abort();setPasting(null);}
  const baseline=()=>JSON.stringify([page?.revisionRowVersion,destination.destinationId,rows,options]);
  async function reviewPaste(text){
    read.current?.abort();const abort=new AbortController();read.current=abort;
    const matched=readPointPaste(text,{columns:3});
    if(mappings.length+matched.length>maxForwardControlRoutes)throw Error(`当前工程最多配置 ${maxForwardControlRoutes} 条遥控遥调映射。`);
    const seen=new Set(rows.map(r=>`${r.ioa}/${r.action}`));
    const actionByName=new Map([['分闸','open'],['合闸','close'],['遥调','setpoint']]);
    const expected=baseline();
    const result=[];
    for(const {name,line,fields} of matched){
      const action=actionByName.get(fields[2]),number=Number(fields[1]);
      if(name.length>128||!action||kindOf({action})!==kind||!/^\d+$/.test(fields[1])||number<1||number>0xffffff)
        throw Error(`第 ${line} 行：请核对当前页签、上级命令点号和动作。`);
      const found=new Set();
      for(let n=1;;n++){
        const data=await client.sourcePage({revisionRowVersion:page.revisionRowVersion,nodeId:destination.nodeId,q:name,pageNumber:n,pageSize:100,acquiredOnly:true},abort.signal);
        for(const row of data.points)if(row.name===name)found.add(row.id);
        if(n>=data.totalPages)break;
        if(n>=20)throw Error(`第 ${line} 行：搜索结果过多，无法确认同名点。`);
      }
      const targets=options.filter(t=>t.action===action&&found.has(t.pointId));
      if(targets.length!==1)throw Error(`第 ${line} 行：${targets.length?'存在多个同名控制点':'找不到同名控制点'}「${name}」及指定动作。`);
      const key=`${number}/${action}`;
      if(seen.has(key))throw Error(`第 ${line} 行：上级命令点号 ${number} 与动作 ${fields[2]} 重复。`);
      seen.add(key);
      result.push({name,detail:`${fields[2]} · 上级命令点号 ${number}`,expected,
        mapping:{destinationId:destination.destinationId,targetId:targets[0].targetId,action,ioa:number}});
    }
    return result;
  }
  async function applyPaste(result){
    if(!editable||!pasting||result[0]?.expected!==baseline())throw Error('转发配置已变化，请重新预览。');
    if(mappings.length+result.length>maxForwardControlRoutes)throw Error(`当前工程最多配置 ${maxForwardControlRoutes} 条遥控遥调映射。`);
    const index=pasting.after?mappings.findIndex(row=>rowKey(row)===pasting.after)+1:mappings.length;
    if(pasting.after&&index===0)throw Error('参考映射已变化，请重新选择。');
    onChange([...mappings.slice(0,index),...result.map(row=>row.mapping),...mappings.slice(index)]);
  }
  const reference=afterKey&&rows.find(row=>rowKey(row)===afterKey);
  const pointScope=JSON.stringify([...new Set(options.map(row=>row.pointId))]);
  const [loadedNames,setLoadedNames]=useState(null);
  useEffect(()=>{
    if(!client||!revisionRowVersion||pointScope==='[]')return;
    const abort=new AbortController(),ids=JSON.parse(pointScope);
    async function load(){
      const names=new Map();
      for(let offset=0;offset<ids.length&&!abort.signal.aborted;offset+=100){
        const page=await client.sourcePage({revisionRowVersion,pageSize:100,acquiredOnly:false,
          selectedPointIds:ids.slice(offset,offset+100)},abort.signal);
        if(page.revisionRowVersion!==revisionRowVersion)return;
        for(const row of page.points)if(row.name)names.set(row.id,row.name);
      }
      if(!abort.signal.aborted)setLoadedNames({names,scope:pointScope,version:revisionRowVersion});
    }
    void load().catch(()=>{});
    return()=>abort.abort();
  },[client,revisionRowVersion,pointScope]);
  const localNames=loadedNames?.scope===pointScope&&loadedNames?.version===revisionRowVersion?loadedNames.names:null;
  const nameOf=t=>t&&(localNames?.get(t.pointId)||pointNames?.get(t.pointId)||t.pointName||t.name);
  const targetNumbers=optionNumbers(options,t=>t.targetId);
  const searchable=options.filter(t=>t.targetId===targetId||String(targetNumbers.get(t.targetId))===find.trim()||
    String(nameOf(t)??'').toLowerCase().includes(find.trim().toLowerCase()));
  function clearForm(){setMode('');setEditing(null);setFind('');setAfterKey('');setIoa('');setTargetId('');setError('');}
  function beginInsert(row){
    clearForm();
    setAfterKey(rowKey(row));
    setMode('插入');
  }
  function add(event){
    event.preventDefault();
    const target=options.find(t=>t.targetId===targetId),address=Number(ioa);
    if(!writable||!target||!Number.isInteger(address)||address<1||address>0xffffff){setError('请选择同节点的工程控制点并选择有效的上级命令点号。');return;}
    if(rows.some(r=>r!==editing&&r.ioa===address&&r.action===target.action)){setError('此转发目标已存在同地址、同动作的映射。');return;}
    if(!editing&&mappings.length>=maxForwardControlRoutes){setError(`当前工程最多配置 ${maxForwardControlRoutes} 条遥控遥调映射。`);return;}
    if(afterKey&&!reference){setError('参考映射已变化，请重新选择后再插入。');return;}
    const next={destinationId:destination.destinationId,targetId,action:target.action,ioa:address};
    if(editing&&!mappings.includes(editing)){setError('映射已变化，请重新选择。');return;}
    onChange(editing?mappings.map(row=>row===editing?next:row):insertAfter(mappings,next,reference?row=>rowKey(row)===afterKey:undefined));
    clearForm();
  }
  const visible=rows.filter(r=>[r.ioa,nameOf(options.find(t=>t.targetId===r.targetId))].some(v=>String(v??'').toLowerCase().includes(search.trim().toLowerCase())));
  const addDisabled=pending||!options.length||mappings.length>=maxForwardControlRoutes;
  return <section className="fcr-page" aria-label="工程转发遥控遥调映射">
    <ForwardControlToolbar search={query} onSearchChange={setQuery} onSearch={()=>setSearch(query)} locked={pending}
      modeStatus={{label:'主站下令',value:'仅配置工程映射'}}>
      {writable&&<><button className="eg-button" type="button" disabled={addDisabled||!page} onClick={()=>setPasting({})}>批量添加</button>
        <button className="eg-button primary" type="button" disabled={addDisabled} onClick={()=>setMode('添加')}>添加点</button></>}
    </ForwardControlToolbar>
    <p className="fcr-muted">映射可随工程发布装载；此页不会开通主站下令。批量添加时需提供已核对的上级命令点号及动作。</p>
    <ForwardControlTable rows={visible.map(row=>({
      key:rowKey(row),selected:reference===row,name:nameOf(options.find(t=>t.targetId===row.targetId))||row.targetId,
      identifier:row.targetId,action:labels[row.action],address:`${destination.iec104Server.commonAddress} / ${row.ioa}`,status:'工程映射'
    }))} empty={search?'没有匹配的控制点':'暂无转发控制点'} editable={writable}
      onEdit={pending?undefined:index=>{const row=visible[index];clearForm();setEditing(row);setTargetId(row.targetId);setIoa(String(row.ioa));setMode('编辑');}}
      onInsert={addDisabled?undefined:index=>beginInsert(visible[index])}
      onBatchInsert={addDisabled||!page?undefined:index=>setPasting({after:rowKey(visible[index])})}
      onRemove={pending?undefined:index=>onChange(mappings.filter(m=>m!==visible[index]))}/>
    {pasting&&<PointPasteDialog title={pasting.after?'粘贴插入命令映射':'粘贴添加命令映射'}
      prompt={`按顺序粘贴 Excel 三列：采集点名称、上级命令点号、动作（${kind==='setpoint'?'遥调':'分闸或合闸'}）。请按上级点表核对号码；不会顺延已有命令点号。`}
      busy={!editable} onClose={closePaste} review={reviewPaste} onApply={applyPaste}/>}
    {mode&&<PointEditorContainer drawer title={mode+(kind==='setpoint'?'遥调点':'遥控点')} onClose={clearForm}
      footer={<><button className="eg-button" type="button" onClick={clearForm}>取消</button><button className="eg-button primary" form={formId} type="submit" disabled={!writable||!targetId||!ioa||!!afterKey&&!reference}>确认本条修改</button></>}>
      {error&&<p role="alert">{error}</p>}
      {afterKey&&<p role="status">{reference?`插在上级点号 ${reference.ioa} 后，已有命令点号不变。`:'参考映射已变化，请重新选择。'}</p>}
      <form id={formId} className="fcr-form" onSubmit={add}>
        <label>查找下游控制点<input type="search" value={find} onChange={e=>setFind(e.target.value)}/></label>
        <label>下游控制点<select value={targetId} disabled={!writable} onChange={e=>{setTargetId(e.target.value);if(!editing)setIoa('');setError('');}}>
          <option value="">请选择同节点的控制点</option>
          {searchable.map(t=><option key={t.targetId} value={t.targetId}>{numberedOption(targetNumbers.get(t.targetId),nameOf(t))}</option>)}
        </select></label>
        <CommandPointAddressField label="上级命令点号" source="上级点表" value={ioa} disabled={!writable||!targetId} onChange={setIoa}/>
      </form>
    </PointEditorContainer>}
  </section>;
}
