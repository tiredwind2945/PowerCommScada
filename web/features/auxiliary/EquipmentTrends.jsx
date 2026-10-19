import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {inputDate,historyRange,valueLabel,qualityLabel,formatPointTime,exactPointTime,kindLabel} from '../data/model.mjs';
import {equipmentTrendChoices,loadEquipmentTrends,plotEquipmentTrend,trendSampleReason,historySampleKey} from './equipment-trends.mjs';

function RoleTrend({choice,series,metadata,revisionId,range}){
  const plot=plotEquipmentTrend(series.samples,choice,revisionId,metadata,range);
  return <section className="aux-role-trend" aria-label={`${choice.label}量测历史`}><h4>{choice.label} <small>{choice.unit||'无量纲'} · {choice.pointId}</small></h4>
    <p className="small muted">本次返回{series.samples.length}条，绘制{plot.points.length}条。{series.truncated?'返回已截断，只含时间窗起始部分，请缩小时间窗。':'已到查询末尾；没有记录的时段保持空白。'}</p>
    {plot.points.length>0?<figure><figcaption>{choice.label}原始散点 · 各图纵轴独立</figcaption><div className="aux-trend-scale"><span>上界 {plot.maximum}</span><span>下界 {plot.minimum} {choice.unit}</span></div>
      <svg viewBox="0 0 640 210" role="img" aria-label={`${choice.label}原始散点趋势`}><line x1="48" y1="16" x2="48" y2="176"/><line x1="48" y1="176" x2="592" y2="176"/>{plot.points.map(point=><circle key={point.key} cx={point.x} cy={point.y} r="3.5"><title>{point.value} {choice.unit} · {formatPointTime(point.time)}</title></circle>)}<text x="48" y="201">起始</text><text x="563" y="201">结束</text></svg>
    </figure>:<p className="small">本次没有可按当前单位绘制的有效量测。</p>}
    {plot.omissions.length>0&&<ul className="small aux-trend-omissions">{plot.omissions.map(item=><li key={item.reason}>{item.reason}：{item.count}条未绘制，原值保留在表中。</li>)}</ul>}
    {choice.role.types.includes('counter')&&<p className="small muted">计数显示原值；不推算复位、回绕或累计增量。</p>}
    {!!series.samples.length&&<details><summary>查看{choice.label}原始记录（{series.samples.length}条）</summary><div className="aux-trend-table"><table><thead><tr>{['原值 / 类型','品质 / 原始位','源时间','接收时间','原修订 / 输入来源','会话 / 流 / 序号'].map(label=><th key={label}>{label}</th>)}</tr></thead><tbody>{series.samples.map(sample=>{
      const point=sample.point,reason=trendSampleReason(sample,choice,revisionId,metadata),unitKnown=!reason||reason==='品质异常，仅保留原值';
      return <tr key={historySampleKey(sample)}><td><strong>{valueLabel(point.value)}</strong><small>{kindLabel(point.value.kind)} · {unitKnown?choice.unit||'无量纲':'单位待核对'}</small>{reason&&<small>{reason}</small>}</td><td>{qualityLabel(point.quality)}<small>{point.quality.raw?`${point.quality.raw.protocol} / ${point.quality.raw.bits}`:'原始品质位未提供'}</small></td><td>{formatPointTime(point.sourceTime)}<small>{exactPointTime(point.sourceTime)}</small></td><td>{formatPointTime(point.receivedTime)}<small>{exactPointTime(point.receivedTime)}</small></td><td>{sample.configRevision}<small>{sample.nodeId} / {point.channelId} / {point.bindingId} / 代次 {point.sourceGeneration}</small></td><td>{sample.instanceId}<small>{sample.streamId} / epoch {sample.sessionEpoch} / 序号 {sample.sequence}</small></td></tr>;
    })}</tbody></table></div></details>}
  </section>;
}
export function EquipmentTrends({device,projectId,revisionId,preview=false,onSessionExpired}){
  const choices=useMemo(()=>equipmentTrendChoices(device),[device]),[selected,setSelected]=useState(()=>choices.slice(0,4).map(choice=>choice.slotId));
  const [from,setFrom]=useState(()=>inputDate(Date.now()-3600000)),[through,setThrough]=useState(()=>inputDate()),[result,setResult]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState('选择量测角色与时间窗查询原始历史。');
  const client=useMemo(()=>createDataClient({projectId,purpose:'history'}),[projectId]),serial=useRef(0),pending=useRef(null),lastQuery=useRef(null),callbacks=useRef({onSessionExpired});callbacks.current={onSessionExpired};
  const configKey=JSON.stringify([projectId,revisionId,device.equipmentId,device.auxiliaryMonitoring,device.slots,device.pointBindings]);
  const queryKey=JSON.stringify([configKey,selected,from,through]),shown=result?.queryKey===queryKey?result:null;
  function clear(message){serial.current++;pending.current?.abort();pending.current=null;lastQuery.current=null;setResult(null);setBusy(false);setMessage(message);}
  async function query(verify=false){
    if(preview||!selected.length||globalThis.document.hidden||verify&&(!lastQuery.current||pending.current))return;
    let range;try{range=verify?lastQuery.current:historyRange(from,through);}catch(error){clear(error.message);return;}
    pending.current?.abort();const controller=new AbortController(),n=++serial.current;pending.current=controller;
    const timer=setTimeout(()=>controller.abort(),30000);setBusy(true);if(!verify)setResult(null);setMessage(verify?'正在复核本次量测授权…':'正在读取量测历史…');
    try{
      const body=await loadEquipmentTrends(client,{projectId,revisionId,choices:choices.filter(choice=>selected.includes(choice.slotId)),range},controller.signal);
      if(n!==serial.current)return;lastQuery.current=range;setResult({...body,queryKey});setMessage(`本次共${body.series.reduce((sum,series)=>sum+series.samples.length,0)}条原始记录${body.series.some(series=>series.truncated)?'；部分量测已截断，请缩小时间窗':'；按已保存历史返回，缺记录时段不作推断'}。`);
    }catch(error){if(n!==serial.current)return;lastQuery.current=null;setResult(null);setMessage(controller.signal.aborted?'查询已中止或超时，请重新读取。':error.message||'量测历史暂不可用。');if(error.status===401)callbacks.current.onSessionExpired?.();}
    finally{clearTimeout(timer);if(n===serial.current){pending.current=null;setBusy(false);}}
  }
  const recheck=useRef(null);recheck.current=()=>void query(true);
  useEffect(()=>{clear('选择量测角色与时间窗查询原始历史。');setSelected(choices.slice(0,4).map(choice=>choice.slotId));return()=>{serial.current++;pending.current?.abort();lastQuery.current=null;};},[configKey,preview]);
  useEffect(()=>{const hide=()=>{if(globalThis.document.hidden)clear('页面已隐藏，旧结果已清除，请重新查询。');};globalThis.document.addEventListener('visibilitychange',hide);const timer=setInterval(()=>recheck.current?.(),15000);return()=>{clearInterval(timer);globalThis.document.removeEventListener('visibilitychange',hide);};},[]);
  return <section className="aux-equipment-trends" aria-label="设备专业量测趋势"><h3>专业量测趋势</h3><p className="small muted">同设备最多4个角色，去重点共100条预算，按点均分。按接收时间显示原始散点，各图单位与纵轴独立；不连线推测缺测，也不生成诊断结论。</p>
    {preview?<p>草稿预览不查询运行历史。</p>:!choices.length?<p>尚无有效的数值角色绑定。</p>:<><form onSubmit={event=>{event.preventDefault();void query();}}>
      <fieldset><legend>选择量测角色（最多4项）</legend>{choices.map(choice=><label className="aux-trend-choice" key={choice.slotId}><input type="checkbox" checked={selected.includes(choice.slotId)} disabled={!selected.includes(choice.slotId)&&selected.length>=4} onChange={event=>{clear('角色已改变，请重新查询。');setSelected(previous=>event.target.checked?[...previous,choice.slotId]:previous.filter(id=>id!==choice.slotId));}}/>{choice.label} · {choice.unit||'无量纲'}<small>{choice.pointId}</small></label>)}</fieldset>
      <label>起始时间<input type="datetime-local" step="1" required aria-label="量测起始时间" value={from} onChange={event=>{clear('时间窗已改变，请重新查询。');setFrom(event.target.value);}}/></label>
      <label>结束时间<input type="datetime-local" step="1" required aria-label="量测结束时间" value={through} onChange={event=>{clear('时间窗已改变，请重新查询。');setThrough(event.target.value);}}/></label>
      <button type="submit" className="button" disabled={busy||!selected.length}>查询量测趋势</button>
    </form><p role="status" className="small">{message}</p>{shown&&choices.filter(choice=>selected.includes(choice.slotId)).map(choice=><RoleTrend key={choice.slotId} choice={choice} series={shown.series.find(series=>series.pointId===choice.pointId)} metadata={shown.metadata.find(point=>point.pointId===choice.pointId)} revisionId={revisionId} range={shown.range}/>)}</>}
  </section>;
}
