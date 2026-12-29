import React,{useEffect,useState} from 'react';
import {fileReviewSignature,reviewDraft,unitSuggestions,validateFileReviews,previewReviewAddress} from './point-file-review.mjs';
import './point-file-review.css';

function sampleColumn(sheet,explicit,pattern){
 if(Number.isInteger(explicit))return explicit;
 return sheet.headers.find(h=>pattern.test(h.name.trim()))?.index??-1;
}

export function PointFileReview({file,evidence=[],disabled=false,onCheck,onApply,onDirty,readOnly=false}){
 const current=evidence.filter(e=>e.fileId===file.fileId&&e.sourceSha256===file.sha256&&e.sourceSettingsSignature===fileReviewSignature(file)&&e.review);
 const initial=reviewDraft(file,current);
 const [draft,setDraft]=useState(initial),[error,setError]=useState(''),[selected,setSelected]=useState('');
 const dirty=JSON.stringify(initial)!==JSON.stringify(draft);
 useEffect(()=>{setDraft(initial);setError('');},[JSON.stringify(current),fileReviewSignature(file)]);
 useEffect(()=>onDirty(dirty),[dirty,onDirty]);
 const change=(index,patch)=>{setDraft(rows=>rows.map((r,i)=>i===index?{...r,...patch}:r));setError('');};
 const apply=event=>{
   event.preventDefault();
   if(disabled||readOnly||!dirty)return;
   const issue=validateFileReviews(draft,current);
   if(issue){setError(issue);return;}
   onApply([...(file.sheetReviews||[]).filter(r=>!current.some(e=>e.sheetName===r.sheetName)),...draft.filter(r=>r.units.length||r.address)]);
 };
 const sheet=current.find(s=>s.sheetName===selected)||current[0],index=current.indexOf(sheet),row=draft[index];
 if(!sheet||!row)return <div><p>检查当前点表后，可以按工作表核对缺失单位和采集地址。</p>
   <button type="button" className="eg-button" disabled={disabled} onClick={onCheck}>检查点表</button></div>;
 const pointNumber=sampleColumn(sheet,file.mapping?.sourcePointId,/^(点号|点序号|序号|编号|源点编码|点编号|id|no\.?)$/i);
 const pointName=sampleColumn(sheet,file.mapping?.name,/(点名|名称|信号名|描述|name)/i);
 return <form className="point-file-review" id="pf-review" onSubmit={apply} onKeyDown={e=>{if(e.key==='Enter'&&e.target.tagName==='INPUT')e.preventDefault();}}>
  <div className="pf-tools">
    <label>工作表<select aria-label="核对工作表" value={sheet.sheetName} onChange={e=>setSelected(e.target.value)}>
      {current.map(s=><option key={s.sheetName} value={s.sheetName}>{s.sheetName||'当前表'}</option>)}
    </select></label>
    <span>共 {sheet.review.rowCount} 点 · 地址样例 {sheet.sampleRows.length} 行</span>
    {!readOnly&&<button className="eg-button" type="button" disabled={disabled||!dirty} onClick={()=>{setDraft(initial);setError('');}}>撤销本次填写</button>}
    {!readOnly&&!!file.sheetReviews?.length&&<button className="eg-button" type="button" disabled={disabled} onClick={()=>{setDraft(reviewDraft({...file,sheetReviews:[]},current));setError('');}}>清除核对设置</button>}
  </div>
  {error&&<p role="alert">{error}</p>}
  <fieldset key={sheet.sheetName} disabled={disabled||readOnly}>
   <div className="pfr-address">
    <label>地址来源<select aria-label={`${sheet.sheetName} 地址来源`} value={row.address?.mode||'default'} onChange={e=>change(index,{address:e.target.value==='default'?undefined:e.target.value==='column'?{mode:'column',column:-1,offset:0}:{mode:'sequence',start:0}})}><option value="default">保持原有规则</option><option value="column">原表地址列 ＋ 偏移量</option><option value="sequence">按有效数据行顺序编号</option></select></label>
    {row.address?.mode==='column'&&<div className="pfr-address"><label>地址列<select aria-label={`${sheet.sheetName} 地址列`} value={row.address.column} onChange={e=>change(index,{address:{...row.address,column:Number(e.target.value)}})}><option value="-1">请选择</option>{sheet.headers.map(h=><option value={h.index} key={h.index}>{h.name}</option>)}</select></label><label>偏移量<input aria-label={`${sheet.sheetName} 地址偏移量`} type="number" step="1" min="-16777215" max="16777215" value={row.address.offset} onChange={e=>change(index,{address:{...row.address,offset:e.target.value===''?'':Number(e.target.value)}})}/></label></div>}
    {row.address?.mode==='sequence'&&<label>起始地址<input aria-label={`${sheet.sheetName} 起始地址`} type="number" min="0" max="16777215" step="1" value={row.address.start} onChange={e=>change(index,{address:{...row.address,start:e.target.value===''?'':Number(e.target.value)}})}/></label>}
   </div>
    <p>下表为地址样例，应用后会按工作表规则检查完整点表。</p>
    <div className="pfr-table"><table className="pfr-samples"><thead><tr><th>原表行</th><th>点号</th><th>名称</th><th>上次地址</th><th>本次规则样例</th></tr></thead>
      <tbody>{sheet.sampleRows.map(sample=><tr key={sample.row}>
        <td>{sample.row}</td><td>{sample.cells[pointNumber]||'—'}</td><td>{sample.cells[pointName]||'—'}</td>
        <td>{sample.plannedIoa??'无效'}</td><td>{row.address?.mode==='sequence'?'应用后核对行序':!row.address&&initial[index].address?'应用后核对':previewReviewAddress(sample,row.address)??'待核对'}</td>
      </tr>)}</tbody>
    </table></div>
    <h3>缺失单位</h3>
    {sheet.review.units.some(g=>g.missing>0)?<><p>仅补充原表和点名中缺失的单位，保留已有单位和人工修改，数值和倍率不变。</p><div className="pfr-table"><table><thead><tr><th>测点用途</th><th>缺单位 / 总数</th><th>补充单位</th><th>原表样例</th></tr></thead><tbody>{sheet.review.units.filter(g=>g.missing>0).map(group=><tr key={group.signalId}><th>{group.label}</th><td>{group.missing} / {group.count}</td><td><input aria-label={`${sheet.sheetName} ${group.label} 单位`} list={`${file.fileId}-${index}-${group.signalId}-units`} maxLength={64} value={row.units.find(u=>u.signalId===group.signalId)?.unit||''} placeholder="未确认" onChange={e=>change(index,{units:[...row.units.filter(u=>u.signalId!==group.signalId),...(e.target.value?[{signalId:group.signalId,unit:e.target.value}]:[])]})}/><datalist id={`${file.fileId}-${index}-${group.signalId}-units`}>{(unitSuggestions[group.signalId]||[]).map(unit=><option key={unit} value={unit}/>)}</datalist></td><td>{group.examples.map(e=><div key={e.row}>第 {e.row} 行：{e.name}</div>)}</td></tr>)}</tbody></table></div></>:<p>本表没有需要补充单位的已识别模拟量。</p>}
  </fieldset>
 </form>;
}
