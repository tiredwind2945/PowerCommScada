import React, {useEffect, useRef, useState} from 'react';
import {prepareQuickForwarding, saveQuickForwarding} from './quick-forward-generation.mjs';
import './quick-forward-setup.css';

export function QuickPatrolForward({context, disabled, onPendingChange, onSaved, onForwarding, onPublish, initialSettings, initialDirty = false, onDraftResolved}) {
  const [prepared,setPrepared]=useState(null), [indexes,setIndexes]=useState([]), [start,setStart]=useState(''), [confirmed,setConfirmed]=useState(false);
  const [settings,setSettings]=useState(()=>initialSettings || {remoteAddress:'',remotePort:9300,stationId:0});
  const [busy,setBusy]=useState(false), [message,setMessage]=useState(''), [error,setError]=useState(false), [saved,setSaved]=useState(false), [dirty,setDirty]=useState(initialDirty);
  const current=useRef(true);useEffect(()=>{current.current=true;return()=>{current.current=false;};},[]);
  useEffect(()=>{onPendingChange?.(busy || dirty || (!!prepared && !saved));},[busy,prepared,saved,dirty,onPendingChange]);
  useEffect(()=>()=>onPendingChange?.(false),[onPendingChange]);
  const patch=next=>{setSettings({...settings,...next});setConfirmed(false);setDirty(true);};
  async function prepare(){setBusy(true);setError(false);setMessage('正在读取采集点…');try{const result=await prepareQuickForwarding(context);if(!current.current)return;if(result.status==='existing'){setMessage('已有转发配置，快捷配置不会覆盖；请进入转发配置核对。');return;}setPrepared(result);setIndexes(result.points.map(()=>''));setSaved(false);setMessage('请逐点核对接收端监控索引。');}catch(e){setError(true);setMessage(e.message);}finally{setBusy(false);}}
  async function save(){if(!confirmed)return;setBusy(true);setError(false);try{const result=await saveQuickForwarding(context,prepared,settings,indexes.map(x=>x===''?NaN:Number(x)));if(!current.current)return;setDirty(false);setSaved(true);onDraftResolved?.();setMessage(`已保存 ${result.count} 个点位映射到草稿；请检查并发布，再核对节点实际运行状态。`);onSaved?.(result.receipt);}catch(e){setError(true);setMessage(e.message);}finally{setBusy(false);}}
  const discard=()=>{setPrepared(null);setConfirmed(false);setDirty(false);setSettings({remoteAddress:'',remotePort:9300,stationId:0});onDraftResolved?.();setStart('');setMessage('已放弃未保存的转发输入。');};
  return <section className="quick-patrol" aria-label="接收端转发配置">
    <div className="quick-forward-heading"><div><span className="quick-forward-step">02 / 转发</span><h2>接收端 UDP 点值转发</h2></div><p>设置接收地址，并核对点位索引。</p></div>
    <div className="quick-patrol-fields ps-grid">
      <label>接收端 IP<input value={settings.remoteAddress} disabled={disabled||busy||saved} onChange={e=>patch({remoteAddress:e.target.value})}/></label>
      <label>UDP 接收端口<input type="number" min="1" max="65535" value={settings.remotePort} disabled={disabled||busy||saved} onChange={e=>patch({remotePort:e.target.value===''?'':Number(e.target.value)})}/></label>
      <label>报文站号<input type="number" min="0" max="65535" value={settings.stationId} disabled={disabled||busy||saved} onChange={e=>patch({stationId:e.target.value===''?'':Number(e.target.value)})}/></label>
    </div>
    {!prepared&&!saved&&<button className="ps-primary" type="button" disabled={disabled||busy} onClick={()=>void prepare()}>读取采集点并配置索引</button>}
    {prepared&&!saved&&<div className="quick-patrol-mapping">
      <div className="quick-patrol-mapping-heading"><div><h3>核对点位索引</h3><p>接收端监控索引不等同于 IEC 104 地址，请与接收端资料逐点核对。</p></div><span>{prepared.points.length} 个点位</span></div>
      <details className="quick-patrol-fill"><summary>批量填充连续索引</summary><div><label>连续索引起点（可选）<input type="number" min="0" max="65535" value={start} disabled={disabled||busy} onChange={e=>setStart(e.target.value)}/></label><button type="button" disabled={disabled||busy||start===''||!Number.isInteger(Number(start))||Number(start)<0||Number(start)+indexes.length-1>65535} onClick={()=>{setIndexes(indexes.map((_,i)=>String(Number(start)+i)));setConfirmed(false);}}>按下方顺序填充索引</button></div><small>列表按逻辑点 ID 排序；连续填充后仍须逐点核对。</small></details>
      <div className="ps-map-table"><table><thead><tr><th>点名 / 逻辑点 ID</th><th>采集 IOA</th><th>接收端监控索引</th></tr></thead><tbody>{prepared.points.map((point,i)=><tr key={point.id}><td>{point.name} · {point.id}</td><td>{point.inputs.find(input=>input.enabled)?.ioa}</td><td><input aria-label={`${point.name}接收端监控索引`} type="number" min="0" max="65535" value={indexes[i]} disabled={disabled||busy} onChange={e=>{setIndexes(indexes.map((v,j)=>j===i?e.target.value:v));setConfirmed(false);}}/></td></tr>)}</tbody></table></div>
      <label className="quick-patrol-confirm"><input type="checkbox" checked={confirmed} disabled={disabled||busy} onChange={e=>setConfirmed(e.target.checked)}/> <span>我已核对站号、每个接收端监控索引及下方报文限制</span></label>
      <div className="quick-patrol-actions"><button className="ps-primary" type="button" disabled={disabled||busy||!confirmed} onClick={()=>void save()}>保存转发草稿</button><button type="button" disabled={busy} onClick={discard}>放弃此次转发输入</button></div>
    </div>}
    {message&&<p className={`quick-patrol-message${error?' is-error':''}`} role={error?'alert':'status'}>{message}</p>}
    {saved&&<button className="ps-primary" type="button" disabled={disabled||busy} onClick={onPublish}>检查并发布</button>}
    <details className="quick-forward-more"><summary>报文说明与更多操作</summary><p>采用 EV8000 参考格式，对端兼容性需实际验证。报文不包含完整质量，异常质量、无效时标或无法表达的数值不会发送；模拟量按六位小数舍入。缺少源时标时使用发送时刻（Asia/Shanghai）；UDP 无接收确认。</p>
      {dirty&&!prepared&&!saved&&<button type="button" disabled={busy} onClick={discard}>放弃此次转发输入</button>}
      <button type="button" disabled={disabled||busy||dirty||!!prepared&&!saved} onClick={onForwarding}>进入详细转发配置</button>
    </details>
  </section>;
}
