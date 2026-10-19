import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {historyRange,inputDate} from '../data/model.mjs';
import {equipmentEventChoices} from './equipment-events.mjs';
import {defaultEventComparison,loadEquipmentEventComparison} from './equipment-event-comparison.mjs';
import {EquipmentEventRecord} from './EquipmentEventRecord.jsx';

export function EquipmentEventComparison({device,projectId,revisionId,preview=false,onSessionExpired,onInspectRole}){
  const choices=useMemo(()=>equipmentEventChoices(device),[device]),[selected,setSelected]=useState(()=>defaultEventComparison(choices));
  const [from,setFrom]=useState(()=>inputDate(Date.now()-3600000)),[through,setThrough]=useState(()=>inputDate());
  const [result,setResult]=useState(null),[message,setMessage]=useState('选择角色与同一时间窗查询原始事件对照。'),[busy,setBusy]=useState(false);
  const client=useMemo(()=>createDataClient({projectId,purpose:'history'}),[projectId]),pending=useRef(null),serial=useRef(0),lastQuery=useRef(null),callbacks=useRef({onSessionExpired});callbacks.current={onSessionExpired};
  const configKey=JSON.stringify([projectId,revisionId,device.equipmentId,device.auxiliaryMonitoring,device.slots,device.pointBindings]);
  const queryKey=JSON.stringify([configKey,selected,from,through]),shown=result?.queryKey===queryKey?result:null;
  function clear(message){serial.current++;pending.current?.abort();pending.current=null;lastQuery.current=null;setResult(null);setBusy(false);setMessage(message);}
  async function query(verify=false){
    if(preview||!selected.length||globalThis.document.hidden||verify&&(!lastQuery.current||pending.current))return;
    let range;try{range=verify?lastQuery.current:historyRange(from,through);}catch(error){clear(error.message);return;}
    pending.current?.abort();const controller=new AbortController(),n=++serial.current;pending.current=controller;
    const timeout=setTimeout(()=>controller.abort(),30000);setBusy(true);if(!verify)setResult(null);setMessage(verify?'正在复核全部角色授权与原始记录…':'正在读取同窗原始事件…');
    try{
      const body=await loadEquipmentEventComparison(client,{projectId,revisionId,choices:choices.filter(choice=>selected.includes(choice.slotId)),range},controller.signal);
      if(n!==serial.current)return;lastQuery.current=range;setResult({...body,queryKey});setMessage(`本批${body.rows.length}条原始事件 · ${body.coverage.length}个逻辑点${body.truncated?'；部分角色截断，对照范围不完整，请缩小窗口或进入单角色分页':'；已到各点本次查询末尾，未见记录不证明未发生'}。`);
    }catch(error){if(n!==serial.current)return;lastQuery.current=null;setResult(null);setMessage(controller.signal.aborted?'查询已中止或超时，请重新读取。':error.message||'多信号事件对照暂不可用。');if(error.status===401)callbacks.current.onSessionExpired?.();}
    finally{clearTimeout(timeout);if(n===serial.current){pending.current=null;setBusy(false);}}
  }
  const recheck=useRef(null);recheck.current=()=>void query(true);
  useEffect(()=>{clear('选择角色与同一时间窗查询原始事件对照。');setSelected(defaultEventComparison(choices));return()=>{serial.current++;pending.current?.abort();lastQuery.current=null;};},[configKey,preview]);
  useEffect(()=>{const hidden=()=>{if(globalThis.document.hidden)clear('页面已隐藏，旧结果已清除，请重新查询。');};globalThis.document.addEventListener('visibilitychange',hidden);const timer=setInterval(()=>recheck.current?.(),15000);return()=>{clearInterval(timer);globalThis.document.removeEventListener('visibilitychange',hidden);};},[]);
  return <section className="aux-event-comparison" aria-label="设备多信号 SOE 对照"><h3>多信号 SOE 对照</h3>
    <p className="small muted">同设备最多4个角色，逻辑点去重后共100条，按点均分，各点独立读取。依接收时间和原流序号排列，源时间另列；跨来源排列仅供对照，现场顺序与因果需原系统核验。各角色使用已保存的原始记录。</p>
    {preview?<p>草稿预览不查询运行事件。</p>:!choices.length?<p>尚无有效的专用角色点绑定。</p>:<><form onSubmit={event=>{event.preventDefault();void query();}}>
      <fieldset><legend>选择事件角色（最多4项）</legend>{choices.map(choice=><label className="aux-trend-choice" key={choice.slotId}><input type="checkbox" checked={selected.includes(choice.slotId)} disabled={!selected.includes(choice.slotId)&&selected.length>=4} onChange={event=>{clear('角色已改变，请重新查询。');setSelected(previous=>event.target.checked?[...previous,choice.slotId]:previous.filter(id=>id!==choice.slotId));}}/>{choice.label}<small>{choice.pointId}</small></label>)}</fieldset>
      <label>起始时间<input type="datetime-local" step="1" required aria-label="对照起始时间" value={from} onChange={event=>{clear('时间窗已改变，请重新查询。');setFrom(event.target.value);}}/></label>
      <label>结束时间<input type="datetime-local" step="1" required aria-label="对照结束时间" value={through} onChange={event=>{clear('时间窗已改变，请重新查询。');setThrough(event.target.value);}}/></label>
      <button type="submit" className="button" disabled={busy||!selected.length}>查询多信号 SOE</button>
    </form><p role="status" className="small">{message}</p>
    {shown&&<><details open className="aux-event-coverage" aria-label="各角色事件覆盖"><summary>本批角色记录范围</summary>{shown.coverage.map(item=><div key={item.pointId}><strong>{item.choices.map(choice=>choice.label).join(' / ')} · {item.count}条</strong><p className="small">{item.pointId} · 单点上限{shown.limitPerPoint}条 · {item.truncated?'已截断，仅含窗口起始部分；未读记录可能与其他角色已返回时间重叠':'已到本次查询末尾；无记录时段保持未知'}</p>{onInspectRole&&item.choices.map(choice=><button key={choice.slotId} type="button" className="button" onClick={()=>onInspectRole({slotId:choice.slotId,from,through})}>查看{choice.label}单角色分页</button>)}</div>)}</details>
      {shown.rows.length>0?<ol className="aux-event-records aux-event-comparison-records">{shown.rows.map(row=><li key={row.key}><h4>{row.choices.map(choice=>choice.label).join(' / ')}</h4><EquipmentEventRecord sample={row.sample} choices={row.choices} revisionId={revisionId} metadata={row.metadata} compact/></li>)}</ol>:<p className="small">所选点在本时间窗没有已保存 SOE，无法据此判断现场过程。</p>}
    </>}
    </>}
  </section>;
}
