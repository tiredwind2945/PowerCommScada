import React,{useState} from 'react';
import {Dialog} from '../../../shared/ui/engineering-ui.jsx';
import {auxiliaryMatchSummary} from './point-equipment-matching.mjs';

export function EquipmentMatchDialog({review,continueAfterApply=false,disabled,onClose,onApply}){
 const [selected,setSelected]=useState(()=>review.candidates.filter(c=>!c.missing.length).map(c=>c.equipmentId));
 const summary=auxiliaryMatchSummary(review);
 const hasSuggestions=review.candidates.length>0;
 return <Dialog title="设备业务匹配建议" wide onClose={onClose} className="ae-match-dialog" footer={<>
  {hasSuggestions&&<span>{continueAfterApply?`已选 ${selected.length} 台，确认后保存到草稿`:'应用后保存草稿，检查并启用后在监控画面生效'}</span>}
  <div><button type="button" onClick={onClose}>{hasSuggestions?'取消':'返回'}</button>
   {hasSuggestions&&<button type="button" className="ae-primary" disabled={disabled||!selected.length} onClick={()=>onApply(selected)}>
    {continueAfterApply?'应用并进入设备位置':`应用所选 ${selected.length} 台`}
   </button>}
  </div>
 </>}>
  <p>根据设备类型和已有绑点核对业务角色。</p>
  <p>必需角色匹配齐全 {summary.ready} 台，部分匹配 {summary.partial} 台，需人工核对 {summary.unmatched} 台。{review.preserved>0&&`已有专用配置 ${review.preserved} 台。`}</p>
  {hasSuggestions&&<p className="ae-note">默认勾选必需角色匹配齐全的设备。应用后继续核对基础资料和图上位置。</p>}
  {disabled&&<p role="alert">当前版本或编辑权限已变化，请关闭后重新核对。</p>}
  {review.unmatched.length>0&&<details open={hasSuggestions?undefined:true}><summary>需人工核对（{review.unmatched.length} 台）</summary><ul>{review.unmatched.map(row=><li key={row.equipmentId}><strong>{row.name}</strong>：{row.reason}{row.nameReview&&<div className="ae-name-review"><p>当前记录：{row.nameReview.sourcePoints.join('、')}</p><ul>{row.nameReview.candidates.map(candidate=><li key={candidate.equipmentId}><strong>{candidate.name}</strong><p className="ae-amber">{candidate.difference}</p><p>已有测点：{candidate.points.map(p=>`${p.name}（${p.unit}）`).join('、')}</p></li>)}</ul>{row.nameReview.totalCandidates>5&&<p>同编号候选共 {row.nameReview.totalCandidates} 条，仅列前 5 条，请在设备列表继续核对。</p>}<p>请核对原表或现场设备标识。此处仅提示差异，保留原设备和采集绑定。</p></div>}</li>)}</ul></details>}
  {review.candidates.map(row=><div className="ae-match-row" key={row.equipmentId}><label><input type="checkbox" checked={selected.includes(row.equipmentId)} disabled={disabled} onChange={e=>setSelected(old=>e.target.checked?[...old,row.equipmentId]:old.filter(id=>id!==row.equipmentId))}/><strong>{row.name}</strong><span>→ {row.typeName}</span></label><ul>{row.mappings.map(m=><li key={m.slotId}><span>{m.pointName}{m.reportedName&&<small>（上报名称：{m.reportedName}）</small>}</span><span>→ {m.to}</span></li>)}</ul>{row.missing.length>0&&<p className="ae-amber">仍缺必需角色的测点：{row.missing.join('、')}。应用后请继续补齐。</p>}</div>)}
 </Dialog>;
}
