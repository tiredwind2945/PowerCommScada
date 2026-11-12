import React,{useEffect,useRef,useState} from 'react';
import {collectorCompatibilityError,collectorManualBinding,collectorSlotIncomplete,collectorSlots} from './collector-binding.mjs';

const typeLabels={analog:'模拟量',single_point:'单点状态',double_point:'双点状态',enumeration:'枚举状态',counter:'计数',text:'文本'};

export function CollectorBindings({rows,selectedKey,onSelectRow,onUpdate,onBusyChange,onPickerChange,isAutomatic,pointNames,screenClient,revisionVersion,locked}) {
  const [picker,setPicker]=useState(null),[search,setSearch]=useState(''),[query,setQuery]=useState(''),[cursor,setCursor]=useState(''),[history,setHistory]=useState([]);
  const [points,setPoints]=useState([]),[next,setNext]=useState(''),[loaded,setLoaded]=useState(false),[busy,setBusy]=useState(false),[error,setError]=useState('');
  const request=useRef(null),serial=useRef(0),pickerElement=useRef(null);
  useEffect(()=>()=>{serial.current++;request.current?.abort();onBusyChange(false);onPickerChange(false);},[onBusyChange,onPickerChange]);
  useEffect(()=>{if(picker)pickerElement.current?.scrollIntoView({block:'nearest'});},[picker]);
  const row=rows.find(item=>item.key===selectedKey)||rows[0];
  if(!row)return null;
  const slots=collectorSlots(row);
  const setWorking=value=>{onBusyChange(value);setBusy(value);};
  const stop=()=>{serial.current++;request.current?.abort();request.current=null;setWorking(false);};
  function closePicker(){stop();onPickerChange(false);setPicker(null);setError('');}
  async function loadPage(text,after='',back=[]){
    stop();const n=++serial.current,controller=new AbortController();request.current=controller;setWorking(true);setError('');
    try{
      const result=await screenClient.points({search:text,afterPointId:after,signal:controller.signal});
      if(n!==serial.current)return;
      if(result.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后选择点位。');
      setPoints(result.points);setNext(result.nextAfterPointId||'');setCursor(after);setHistory(back);setQuery(text);setLoaded(true);
    }catch(reason){if(n===serial.current&&reason.name!=='AbortError'){setLoaded(false);setError(reason.message||'点位读取失败，请重试。');}}
    finally{if(n===serial.current){setWorking(false);request.current=null;}}
  }
  function begin(slot){onPickerChange(true);setPicker(slot);setSearch('');setQuery('');setCursor('');setHistory([]);setPoints([]);setLoaded(false);void loadPage('');}
  async function verifiedPoint(item,nodeId,signal){
    const current=await screenClient.points({search:query,afterPointId:cursor,signal});
    if(current.revisionRowVersion!==revisionVersion)throw new Error('工程草稿已变化，请重新读取后选择点位。');
    const authorized=current.points.find(point=>point.pointId===item.pointId&&point.nodes.includes(nodeId));
    if(!authorized)throw new Error('点位或来源已变化，或当前无权访问，请重新搜索。');
    if(item.type!==authorized.type||item.unit!==authorized.unit||item.name!==authorized.name)throw new Error('点位定义已变化，请重新搜索。');
    return {id:authorized.pointId,name:authorized.name,type:authorized.type,unit:authorized.unit};
  }
  async function choose(item,nodeId){
    stop();const n=++serial.current,controller=new AbortController();request.current=controller;setWorking(true);setError('');
    try{
      const point=await verifiedPoint(item,nodeId,controller.signal);if(n!==serial.current)return;
      const binding=collectorManualBinding(picker.role,point,nodeId);
      onUpdate(row.key,picker.role,'bind',binding,point.name);closePicker();
    }catch(reason){if(n===serial.current&&reason.name!=='AbortError')setError(reason.message||'点位核验失败，请重试。');}
    finally{if(n===serial.current){setWorking(false);request.current=null;}}
  }
  const chooseDevice=key=>{closePicker();onSelectRow(key);};
  return <div className="collector-bind-workspace">
    <aside className="collector-device-list" aria-label="装置列表"><div className="collector-bind-list-title"><strong>装置</strong><span>{rows.length} 台</span></div><div className="collector-device-list-scroll">{rows.map(item=>{const own=collectorSlots(item),remaining=own.filter(slot=>collectorSlotIncomplete(item,slot.role)).length;return <button type="button" key={item.key} disabled={locked} aria-current={item.key===row.key?'true':undefined} onClick={()=>chooseDevice(item.key)}><span><strong>{item.code||'未命名装置'}</strong><small>{item.line}</small></span><small>{remaining?`未关联 ${remaining}`:'无未关联项'}</small></button>;})}</div></aside>
    <section className="collector-slot-panel" aria-label={`${row.code} 点位配置`}><div className="collector-slot-heading"><div><h4>{row.code}</h4><p>{row.line} · {row.variant==='dual'?'双支路':'单支路'}</p></div><span>已关联 {slots.filter(slot=>!!row.bindings?.[slot.role]).length} 项</span></div>
      {picker&&<section ref={pickerElement} className="collector-point-picker" aria-label={`为${row.code}的${picker.label}选择点位`}><div className="collector-picker-heading"><div><h4>为 {row.code} · {picker.label} 关联采集点</h4><p>请从工程已有采集点中选择对应的{picker.metric?`模拟量（${picker.unit}）`:'开关状态点'}。</p></div><button type="button" disabled={busy} onClick={closePicker}>关闭</button></div>
        {<form className="collector-point-search" onSubmit={event=>{event.preventDefault();if(!locked&&!busy)void loadPage(search.trim());}}><label><span className="collector-sr-only">搜索点位名称或 ID</span><input value={search} disabled={locked} maxLength={128} placeholder="搜索点位名称或 ID" onChange={event=>{setSearch(event.target.value);setError('');}}/></label><button type="submit" disabled={busy||locked}>搜索</button></form>}
        {busy&&<p role="status">正在读取并核验点位…</p>}{error&&<p className="collector-field-error" role="alert">{error}</p>}
        {loaded&&<><div className="collector-picker-filter"><span>仅显示本页类型和单位匹配的采集点；可搜索或翻页查找。</span></div>{search.trim()!==query&&<p className="collector-bind-hint">搜索内容已更改，请点击搜索。</p>}<div className="collector-point-results">{points.filter(item=>!collectorCompatibilityError(picker.role,item)&&item.nodes.length).length?points.filter(item=>!collectorCompatibilityError(picker.role,item)&&item.nodes.length).map(item=><div className="collector-point-result" key={item.pointId}><div><strong>{item.name}</strong><small>{item.pointId} · {typeLabels[item.type]||item.type}{item.unit?` · ${item.unit}`:''}</small></div><div>{item.nodes.map(node=><button type="button" key={node} disabled={busy||locked||search.trim()!==query} onClick={()=>void choose(item,node)}>选择 · {node}</button>)}</div></div>):<p>本页没有可关联的采集点，可翻页或调整搜索。</p>}</div><div className="collector-point-pagination"><button type="button" disabled={busy||locked||search.trim()!==query||!history.length} onClick={()=>void loadPage(query,history.at(-1),history.slice(0,-1))}>上一页</button><button type="button" disabled={busy||locked||search.trim()!==query||!next} onClick={()=>void loadPage(query,next,[...history,cursor])}>下一页</button></div></>}

      </section>}
      {!picker&&<><div className="collector-slot-list">{slots.map((slot,index)=>{const binding=row.bindings?.[slot.role],na=row.notApplicable?.includes(slot.role),unmapped=binding?.property==='state'&&(!binding.states.some(s=>s.meaning==='open')||!binding.states.some(s=>s.meaning==='closed'));return <React.Fragment key={slot.role}>{(index===0||slot.metric&&!slots[index-1].metric)&&<div className="collector-slot-group">{slot.metric?'测量值（按需关联）':'开关状态（按需关联）'}</div>}<div className="collector-slot"><div className="collector-slot-label"><strong>{slot.label}</strong><small>{slot.metric?`模拟量 · ${slot.unit}`:'开关状态'}</small></div><div className="collector-slot-value">{na?<span>{slot.metric?'不显示':'现场无此开关'}</span>:binding?<><span>{pointNames[binding.pointId]||binding.pointId}</span>{pointNames[binding.pointId]&&<small>{binding.pointId} · {binding.nodeId}</small>}{!pointNames[binding.pointId]&&<small>来源：{binding.nodeId}</small>}<small>{unmapped?'状态含义由采集点统一配置':isAutomatic(row.key,slot.role)?'自动匹配':'已关联'}</small></>:<span>未关联</span>}</div><div className="collector-slot-actions">{!na&&<button type="button" disabled={locked||busy} onClick={()=>begin(slot)}>{binding?'更换':'选择点位'}</button>}{binding&&!na&&<button type="button" disabled={locked||busy} onClick={()=>{closePicker();onUpdate(row.key,slot.role,'clear');}}>解除</button>}<button type="button" disabled={locked||busy} onClick={()=>{closePicker();onUpdate(row.key,slot.role,na?'restore':'notApplicable');}}>{na?'恢复':slot.metric?'不显示':'现场无此开关'}</button></div></div></React.Fragment>;})}</div><p className="collector-bind-hint">点位可按需关联。未关联的开关保留在图上并显示未知；只有选择“现场无此开关”才会从图上移除。未关联的测量值显示为 —。</p></>}

    </section>
  </div>;
}
