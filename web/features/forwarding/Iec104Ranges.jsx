import React from 'react';
import {newStableId} from './model.mjs';
import {rangePreview, withIec104Ranges} from './iec104-ranges.mjs';
export function Iec104Ranges({configuration, destination, points, editable, onChange}) {
  if(destination.protocol!=='iec104Server')return null;
  const all=configuration.iec104Ranges||[], ranges=all.filter(r=>r.destinationId===destination.destinationId);
  const change=(id,patch)=>onChange(withIec104Ranges(configuration,all.map(r=>r.rangeId===id?{...r,...patch}:r)));
  const preview=rangePreview(all,points,destination.destinationId);
  const add=()=>{const input=points.flatMap(p=>p.inputs||[]).find(i=>i.enabled&&[1,13,30,36].includes(i.typeId));
    onChange(withIec104Ranges(configuration,[...all,{rangeId:newStableId('range'),destinationId:destination.destinationId,sourceChannelId:input?.channelId||'',sourceTypeId:input?.typeId||1,firstInputIoa:input?.ioa||1,lastInputIoa:input?.ioa||1,firstOutputIoa:1,outputTypeId:input?.typeId||1,enabled:false}]));};
  return <div className="pc-forwarding-section"><h4>按采集地址区间转发</h4>
    <p>每条区间绑定一个采集通道。输出 IOA = 输出起始地址 + 输入 IOA − 输入起始地址。保存时核对实际点位，发布时冻结展开结果；空地址不生成点位。</p>
    <button type="button" disabled={!editable||all.length>=256} onClick={add}>新增 IEC 104 区间</button>
    {ranges.map(r=><fieldset key={r.rangeId} disabled={!editable}><legend>IEC 104 区间</legend><div className="pc-forwarding-fields">
      <label>采集通道 ID<input value={r.sourceChannelId} maxLength="64" onChange={e=>change(r.rangeId,{sourceChannelId:e.target.value})}/></label>
      <label>输入类型<select value={r.sourceTypeId} onChange={e=>change(r.rangeId,{sourceTypeId:Number(e.target.value),outputTypeId:Number(e.target.value)})}>{[1,13,30,36].map(t=><option key={t} value={t}>{t}</option>)}</select></label>
      {[['firstInputIoa','输入起始 IOA'],['lastInputIoa','输入结束 IOA'],['firstOutputIoa','输出起始 IOA']].map(([key,label])=><label key={key}>{label}<input type="number" min="1" max="16777215" value={r[key]} onChange={e=>change(r.rangeId,{[key]:Number(e.target.value)})}/></label>)}
      <label>输出类型<select value={r.outputTypeId} onChange={e=>change(r.rangeId,{outputTypeId:Number(e.target.value)})}>{([1,30].includes(r.sourceTypeId)?[1,30]:[13,36]).map(t=><option key={t} value={t}>{t}</option>)}</select></label>
      <label><input type="checkbox" checked={r.enabled} onChange={e=>change(r.rangeId,{enabled:e.target.checked})}/>启用草稿区间</label></div>
      <button type="button" onClick={()=>onChange(withIec104Ranges(configuration,all.filter(item=>item.rangeId!==r.rangeId)))}>移除区间</button></fieldset>)}
    {ranges.length>0&&<><p>当前源点页预览（最多 100 行）。使用上方源点搜索及翻页查看其他点；保存和发布核对全部来源。</p><table><thead><tr><th>源点</th><th>输入 IOA</th><th>输出 IOA</th><th>输出类型</th></tr></thead><tbody>{preview.map(row=><tr key={`${row.rangeId}:${row.pointId}`}><td>{row.name||row.pointId}</td><td>{row.inputIoa}</td><td>{row.outputIoa}</td><td>{row.outputTypeId}</td></tr>)}</tbody></table>{!preview.length&&<p>当前源点页没有匹配点。</p>}</>}
  </div>;
}
