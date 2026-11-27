import React,{useState} from 'react';
import {Dialog} from '../../../shared/ui/engineering-ui.jsx';
import {auxiliaryMatchSummary} from './point-equipment-matching.mjs';

export function EquipmentMatchDialog({review,disabled,onClose,onApply}){
 const [selected,setSelected]=useState(()=>review.candidates.filter(c=>!c.missing.length).map(c=>c.equipmentId));
 const summary=auxiliaryMatchSummary(review);
 return <Dialog title="点表到业务设备的自动匹配" wide onClose={onClose} className="ae-match-dialog" footer={<><span>应用后保存草稿，检查并启用后在监控画面生效</span><div><button onClick={onClose}>取消</button><button className="ae-primary" disabled={disabled||!selected.length} onClick={()=>onApply(selected)}>应用所选 {selected.length} 台</button></div></>}>
  <p>必需测点齐全 {summary.ready} 台，可部分匹配 {summary.partial} 台，需人工核对 {summary.unmatched} 台；保留已有专用配置 {review.preserved} 台。</p>
  <p className="ae-note">默认仅勾选必需测点齐全的设备。测点齐全不代表配置完成，基础资料与图上位置仍需核对。</p>
  <p className="ae-note">核对设备类型及测点用途。保留采集点、点号、绑定和位置；不会创建控制或告警策略。</p>
  {disabled&&<p role="alert">当前版本或编辑权限已变化，请关闭后重新核对。</p>}
  {review.candidates.map(row=><div className="ae-match-row" key={row.equipmentId}><label><input type="checkbox" checked={selected.includes(row.equipmentId)} disabled={disabled} onChange={e=>setSelected(old=>e.target.checked?[...old,row.equipmentId]:old.filter(id=>id!==row.equipmentId))}/><strong>{row.name}</strong><span>→ {row.typeName}</span></label><ul>{row.mappings.map(m=><li key={m.slotId}><span>{m.pointName}{m.reportedName&&<small>（上报名称：{m.reportedName}）</small>}</span><span>→ {m.to}</span></li>)}</ul>{row.missing.length>0&&<p className="ae-amber">仍缺必需测点：{row.missing.join('、')}。应用后保持待配置。</p>}</div>)}
  {review.unmatched.length>0&&<details><summary>需人工核对（{review.unmatched.length} 台）</summary><ul>{review.unmatched.map(row=><li key={row.equipmentId}><strong>{row.name}</strong>：{row.reason}{row.nameReview&&<div className="ae-name-review"><p>当前记录：{row.nameReview.sourcePoints.join('、')}</p><ul>{row.nameReview.candidates.map(candidate=><li key={candidate.equipmentId}><strong>{candidate.name}</strong><p className="ae-amber">{candidate.difference}</p><p>已有测点：{candidate.points.map(p=>`${p.name}（${p.unit}）`).join('、')}</p></li>)}</ul>{row.nameReview.totalCandidates>5&&<p>同编号候选共 {row.nameReview.totalCandidates} 条，仅列前 5 条，请在设备列表继续核对。</p>}<p>请核对原表或现场设备标识。此处仅提示差异，保留原设备和采集绑定。</p></div>}</li>)}</ul></details>}
 </Dialog>;
}
