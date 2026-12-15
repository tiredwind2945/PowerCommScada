import React,{useRef,useState} from 'react';
import {CommandPointAddressField} from '../points/CommandPointAddressField.jsx';
import {insertAfter} from '../points/insert-after.mjs';
import './local-control-routes.css';

const labels={open:'分闸',close:'合闸',setpoint:'遥调'};
const kindOf=row=>row.action==='setpoint'?'setpoint':'control';
const rowKey=row=>JSON.stringify([row.destinationId,row.action,row.ioa,row.targetId]);
export function EngineeringForwardControlMappings({destination,kind,mappings,points,editable,onChange,onSaveDraft}){
  const [targetId,setTargetId]=useState(''),[ioa,setIoa]=useState(''),[error,setError]=useState('');
  const options=points.filter(t=>t.nodeId===destination.nodeId&&kindOf(t)===kind);
  const rows=mappings.filter(row=>row.destinationId===destination.destinationId&&kindOf(row)===kind);
  const writable=editable;
  const [afterKey,setAfterKey]=useState('');
  const targetSelect=useRef(null);
  const reference=afterKey&&rows.find(row=>rowKey(row)===afterKey);
  function clearForm(){setAfterKey('');setIoa('');setTargetId('');setError('');}
  function beginInsert(row){
    clearForm();
    setAfterKey(rowKey(row));
    targetSelect.current?.focus();
  }
  function add(event){
    event.preventDefault();
    const target=options.find(t=>t.targetId===targetId),address=Number(ioa);
    if(!writable||!target||!Number.isInteger(address)||address<1||address>0xffffff){setError('请选择同节点的工程控制点并选择有效的上级命令点号。');return;}
    if(rows.some(r=>r.ioa===address&&r.action===target.action)){setError('此转发目标已存在同地址、同动作的映射。');return;}
    if(mappings.length>=256){setError('当前工程最多配置 256 条遥控遥调映射。');return;}
    if(afterKey&&!reference){setError('参考映射已变化，请重新选择后再插入。');return;}
    onChange(insertAfter(mappings,{destinationId:destination.destinationId,targetId,action:target.action,ioa:address},
      reference?row=>rowKey(row)===afterKey:undefined));
    clearForm();
  }
  return <section className="fcr-panel" aria-label="工程转发遥控遥调映射">
    <p>按转发目标配置上级命令点号与工程控制点的对应关系。仅保存工程映射，不启用上级命令转发。</p>
    <table className="eg-config-table"><thead><tr><th>上级公共地址 / 命令点号</th><th>动作</th><th>下游控制点</th><th>操作</th></tr></thead><tbody>
      {rows.map(row=><tr key={rowKey(row)} className={reference===row?'selected':undefined}><td>{destination.iec104Server.commonAddress} / {row.ioa}</td>
        <td>{labels[row.action]}</td><td>{options.find(t=>t.targetId===row.targetId)?.pointId||row.targetId}</td>
        <td><div className="ps-point-row-actions">
          <button type="button" className="ps-point-action" disabled={!writable||mappings.length>=256||!options.length}
            aria-label={`在上级点号 ${row.ioa} 后插入映射`} onClick={()=>beginInsert(row)}>插入</button>
          <button type="button" className="ps-point-action" disabled={!writable||!!afterKey} onClick={()=>onChange(mappings.filter(m=>m!==row))}>移除映射</button>
        </div></td></tr>)}
    </tbody></table>
    {!rows.length&&<p>此转发目标暂无{kind==='setpoint'?'遥调':'遥控'}映射。</p>}
    {error&&<p role="alert">{error}</p>}
    {afterKey&&<p className="pc-forwarding-muted" role="status">{reference?`插到上级点号 ${reference.ioa} 的映射后面，已有命令点号不变。`:'参考映射已变化，请重新选择。'}</p>}
    <form className="pc-control-fields" onSubmit={add}>
      <label>下游控制点<select ref={targetSelect} value={options.some(t=>t.targetId===targetId)?targetId:''} disabled={!writable} onChange={e=>{setTargetId(e.target.value);setIoa('');setError('');}}>
        <option value="">请选择同节点的控制点</option>
        {options.map(t=><option key={t.targetId} value={t.targetId}>{labels[t.action]} · {t.equipmentId} / {t.pointId} · 设备命令点号 {t.protocolControl.ioa}</option>)}
      </select></label>
      <CommandPointAddressField key={targetId} label="上级命令点号" source="上级点表" value={ioa} disabled={!writable||!targetId} onChange={setIoa}/>
      <button type="submit" disabled={!writable||!targetId||!ioa||!!afterKey&&!reference}>{afterKey?'插入映射到草稿':'添加映射到草稿'}</button>
      {afterKey&&<button type="button" onClick={clearForm}>取消插入</button>}
    </form>
    <button type="button" disabled={!onSaveDraft} onClick={onSaveDraft}>保存转发草稿</button>
  </section>;
}
