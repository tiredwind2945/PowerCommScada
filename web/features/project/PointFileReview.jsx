import React,{useEffect,useState} from 'react';
import {fileReviewSignature,reviewDraft,unitSuggestions,validateFileReviews,previewReviewAddress} from './point-file-review.mjs';
import './point-file-review.css';

export function PointFileReview({file,evidence=[],disabled=false,onCheck,onApply}){
 const current=evidence.filter(e=>e.fileId===file.fileId&&e.sourceSha256===file.sha256&&e.sourceSettingsSignature===fileReviewSignature(file)&&e.review);
 const signature=JSON.stringify(current),[draft,setDraft]=useState([]),[error,setError]=useState('');
 useEffect(()=>{setDraft(reviewDraft(file,current));setError('');},[signature,fileReviewSignature(file)]);
 const change=(index,patch)=>{setDraft(rows=>rows.map((r,i)=>i===index?{...r,...patch}:r));setError('');};
 const apply=()=>{const issue=validateFileReviews(draft,current);if(issue){setError(issue);return;}onApply([...(file.sheetReviews||[]).filter(r=>!current.some(e=>e.sheetName===r.sheetName)),...draft.filter(r=>r.units.length||r.address)]);};
 return <details className="point-file-review"><summary>单位与地址批量核对</summary>
  {!!file.sheetReviews?.length&&<button type="button" disabled={disabled} onClick={()=>onApply([])}>清除批量核对设置</button>}
  {!current.length?<div><p>检查当前点表后，按工作表核对缺失单位和采集地址。</p><button type="button" disabled={disabled} onClick={onCheck}>检查点表</button></div>:<>
   <p>仅补充原表及点名中缺失的单位，保留已有单位与人工修改；数值和倍率不变。地址规则按工作表应用，完整冲突检查由服务端执行。</p>
   {current.map((sheet,index)=>{const row=draft[index];if(!row)return null;return <fieldset key={sheet.sheetName} disabled={disabled}><legend>{sheet.sheetName||'当前表'} · {sheet.review.rowCount} 点</legend>
    <label>地址来源<select aria-label={`${sheet.sheetName} 地址来源`} value={row.address?.mode||'default'} onChange={e=>change(index,{address:e.target.value==='default'?undefined:e.target.value==='column'?{mode:'column',column:-1,offset:0}:{mode:'sequence',start:0}})}><option value="default">保持原有规则</option><option value="column">原表地址列 ＋ 偏移量</option><option value="sequence">按有效数据行顺序编号</option></select></label>
    {row.address?.mode==='column'&&<div className="pfr-address"><label>地址列<select aria-label={`${sheet.sheetName} 地址列`} value={row.address.column} onChange={e=>change(index,{address:{...row.address,column:Number(e.target.value)}})}><option value="-1">请选择</option>{sheet.headers.map(h=><option value={h.index} key={h.index}>{h.name}</option>)}</select></label><label>偏移量<input aria-label={`${sheet.sheetName} 地址偏移量`} type="number" step="1" min="-16777215" max="16777215" value={row.address.offset} onChange={e=>change(index,{address:{...row.address,offset:e.target.value===''?'':Number(e.target.value)}})}/></label></div>}
    {row.address?.mode==='sequence'&&<label>起始地址<input aria-label={`${sheet.sheetName} 起始地址`} type="number" min="0" max="16777215" step="1" value={row.address.start} onChange={e=>change(index,{address:{...row.address,start:e.target.value===''?'':Number(e.target.value)}})}/></label>}
    <div className="pfr-table"><table><thead><tr><th>原表行</th><th>原始内容</th><th>上次检查地址</th><th>本次规则样例</th></tr></thead><tbody>{sheet.sampleRows.map(sample=><tr key={sample.row}><td>{sample.row}</td><td>{sample.cells.join(' / ')}</td><td>{sample.plannedIoa??'无效'}</td><td>{row.address?.mode==='sequence'?'应用后检查完整行序':previewReviewAddress(sample,row.address)??'待核对'}</td></tr>)}</tbody></table></div>
    {sheet.review.units.some(g=>g.missing>0)?<div className="pfr-table"><table><thead><tr><th>测点用途</th><th>缺单位 / 总数</th><th>补充单位</th><th>原表样例</th></tr></thead><tbody>{sheet.review.units.filter(g=>g.missing>0).map(group=><tr key={group.signalId}><th>{group.label}</th><td>{group.missing} / {group.count}</td><td><input aria-label={`${sheet.sheetName} ${group.label} 单位`} list={`${file.fileId}-${index}-${group.signalId}-units`} maxLength={64} value={row.units.find(u=>u.signalId===group.signalId)?.unit||''} placeholder="未确认" onChange={e=>change(index,{units:[...row.units.filter(u=>u.signalId!==group.signalId),...(e.target.value?[{signalId:group.signalId,unit:e.target.value}]:[])]})}/><datalist id={`${file.fileId}-${index}-${group.signalId}-units`}>{(unitSuggestions[group.signalId]||[]).map(unit=><option key={unit} value={unit}/>)}</datalist></td><td>{group.examples.map(e=><div key={e.row}>第 {e.row} 行：{e.name}</div>)}</td></tr>)}</tbody></table></div>:<p>本表没有待补充单位的已识别模拟量。</p>}
   </fieldset>;})}
   {error&&<p role="alert">{error}</p>}<div className="pfr-actions"><button type="button" disabled={disabled} onClick={()=>{setDraft(reviewDraft(file,current));setError('');}}>撤销本次填写</button><button type="button" disabled={disabled||!draft.length} onClick={apply}>应用核对并重新检查</button></div>
  </>}
 </details>;
}
