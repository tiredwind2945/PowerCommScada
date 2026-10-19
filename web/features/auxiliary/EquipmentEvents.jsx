import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {inputDate,historyRange} from '../data/model.mjs';
import {equipmentEventChoices,loadEquipmentEvents} from './equipment-events.mjs';
import {EquipmentEventRecord} from './EquipmentEventRecord.jsx';

export function EquipmentEvents({device,projectId,revisionId,preview=false,onSessionExpired,initialReference}){
  const choices=useMemo(()=>equipmentEventChoices(device),[device]),[selected,setSelected]=useState(initialReference?.slotId||choices[0]?.slotId||'');
  const [from,setFrom]=useState(()=>initialReference?.from||inputDate(Date.now()-3600000)),[through,setThrough]=useState(()=>initialReference?.through||inputDate());
  const [result,setResult]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState('选择时间窗查询此角色的原始 SOE。'),[page,setPage]=useState(0);
  const client=useMemo(()=>createDataClient({projectId,purpose:'history'}),[projectId]),pending=useRef(null),serial=useRef(0),lastQuery=useRef(null),callbacks=useRef({onSessionExpired});callbacks.current={onSessionExpired};
  const choice=choices.find(item=>item.slotId===selected);
  function clear(message){serial.current++;pending.current?.abort();pending.current=null;lastQuery.current=null;setResult(null);setBusy(false);setPage(0);setMessage(message);}
  async function query(mode='first'){
    if(preview||!choice||globalThis.document.hidden)return;
    let range,after,pageNumber;
    try{
      if(mode==='verify'){if(!lastQuery.current||pending.current)return;({range,after,pageNumber}=lastQuery.current);}
      else if(mode==='next'){if(!result?.nextAfter)return;range=lastQuery.current.range;after=result.nextAfter;pageNumber=page+1;}
      else{range=historyRange(from,through);after=null;pageNumber=1;}
    }catch(error){clear(error.message);return;}
    pending.current?.abort();const controller=new AbortController(),n=++serial.current;pending.current=controller;
    setBusy(true);if(mode!=='verify')setResult(null);setMessage(mode==='verify'?'正在复核本页授权与记录…':'正在读取原始 SOE…');
    try{
      const body=await loadEquipmentEvents(client,{projectId,revisionId,choice,range,after},controller.signal);
      if(n!==serial.current)return;
      lastQuery.current={range,after,pageNumber};setResult({...body,queryKey});setPage(pageNumber);
      setMessage(body.unavailable?'当前可见目录未列出此点的事件历史来源，请核对已发布的 events 历史策略。':body.samples.length?`本页 ${body.samples.length} 条原始 SOE · ${body.truncated?'时间窗内还有记录':'已到时间窗末尾'}`:'此点在本时间窗内未查到已保存 SOE，不代表现场未发生事件。');
    }catch(error){
      if(n!==serial.current)return;lastQuery.current=null;setResult(null);setPage(0);setMessage(error.message||'设备事件查询失败，请重试。');
      if(error.status===401)callbacks.current.onSessionExpired?.();
    }finally{if(n===serial.current){pending.current=null;setBusy(false);}}
  }
  const verify=useRef(null);verify.current=()=>void query('verify');
  const configKey=JSON.stringify([projectId,revisionId,device.equipmentId,device.auxiliaryMonitoring,device.pointBindings,device.slots]);
  const referenceKey=JSON.stringify(initialReference||null);
  const queryKey=JSON.stringify([configKey,selected,from,through]),shown=result?.queryKey===queryKey?result:null;
  useEffect(()=>{clear('选择时间窗查询此角色的原始 SOE。');setSelected(choices.find(choice=>choice.slotId===initialReference?.slotId)?.slotId||choices[0]?.slotId||'');if(initialReference){setFrom(initialReference.from);setThrough(initialReference.through);}return()=>{serial.current++;pending.current?.abort();lastQuery.current=null;};},[configKey,preview,referenceKey]);
  useEffect(()=>{
    const hidden=()=>{if(globalThis.document.hidden)clear('页面已隐藏，旧结果已清除，请重新查询。');};
    globalThis.document.addEventListener('visibilitychange',hidden);const timer=setInterval(()=>verify.current?.(),15000);
    return()=>{clearInterval(timer);globalThis.document.removeEventListener('visibilitychange',hidden);};
  },[]);
  return <section className="aux-equipment-events" aria-label="设备原始 SOE"><h3>原始 SOE 记录</h3>
    <p className="small muted">按接收时间查询单个角色点，每页最多100条。记录须由已发布的事件历史策略保存；快照不补造事件。门禁通行人员、凭证及平台记录需对端接口接入。</p>
    {preview?<p>草稿预览不查询运行事件。</p>:!choices.length?<p>尚无有效的专用角色点绑定。</p>:<>
      <form onSubmit={event=>{event.preventDefault();void query();}}>
        <label>记录角色<select aria-label="SOE 记录角色" value={selected} onChange={event=>{clear('角色已改变，请重新查询。');setSelected(event.target.value);}}>{choices.map(item=><option key={item.slotId} value={item.slotId}>{item.label} · {item.pointId}</option>)}</select></label>
        <label>起始时间<input aria-label="SOE 起始时间" type="datetime-local" step="1" required value={from} onChange={event=>{clear('时间窗已改变，请重新查询。');setFrom(event.target.value);}}/></label>
        <label>结束时间<input aria-label="SOE 结束时间" type="datetime-local" step="1" required value={through} onChange={event=>{clear('时间窗已改变，请重新查询。');setThrough(event.target.value);}}/></label>
        <button type="submit" className="button" disabled={busy}>查询 SOE</button>
      </form>
      <p role="status" className="small">{message}{page>0&&` · 第${page}页`}</p>
      {!!shown?.samples.length&&<ol className="aux-event-records">{shown.samples.map(sample=><li key={JSON.stringify([sample.nodeId,sample.event.eventId])}><EquipmentEventRecord sample={sample} choices={[choice]} revisionId={revisionId} metadata={shown.metadata}/></li>)}</ol>}
      {shown&&!shown.unavailable&&<button type="button" className="button" disabled={busy||!shown.nextAfter} onClick={()=>void query('next')}>下一页 SOE</button>}
    </>}
  </section>;
}
