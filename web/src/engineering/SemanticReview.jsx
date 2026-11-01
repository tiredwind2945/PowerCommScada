import React, {useState} from 'react';

const fieldLabels={station:'站点',project:'工程',deviceIdentity:'设备编号',deviceConcept:'设备类型',attribute:'信号属性',phase:'相别',side:'侧别',purpose:'用途',signalRole:'信号角色',valueType:'值类型',unit:'单位',polarity:'极性',stateMapping:'状态映射',referenceDirection:'参考方向',numericMapping:'数值映射'};
const valueLabels={'ground-switch':'接地刀闸',breaker:'断路器','open-position':'分位','close-position':'合位',command:'命令',feedback:'反馈',state:'状态量',measurement:'量测'};
const statusLabels={pending:'待核对',confirmed:'来源已确认',conflict:'来源冲突'};
const unitSources={source:'点表提供',name_explicit:'点名明确标注',manual:'保留人工设置',none:'未指定'};
const pageSize=25;
const lookup=(dictionary,key)=>Object.hasOwn(dictionary,key)?dictionary[key]:key;

function FieldEvidence({field}) {
 const evidence=Array.isArray(field.evidence)?field.evidence:[];
 return <div><strong>{lookup(fieldLabels,field.field)}</strong>：{field.confirmation==='conflict'?'多个来源冲突':lookup(valueLabels,field.value)||'—'} <small>（{lookup(statusLabels,field.confirmation)||'状态未知'}）</small>{evidence.length>0&&<details open={field.confirmation==='conflict'||undefined}><summary>查看依据</summary>{evidence.map((item,index)=><p key={index}>{item.source?.startsWith('name:')?`点名命中「${item.source.slice(5)}」`:item.source||'来源未记录'}{item.value?` · 来源值 ${lookup(valueLabels,item.value)}`:''}{item.scope?` · 范围 ${item.scope}`:''}{item.version?` · 版本 ${item.version}`:''}</p>)}{field.evidenceTruncated&&<p>依据过多，仅显示前 16 项，请核对原始资料。</p>}</details>}</div>;
}

// Results are read-only evidence from the server, never a value mapping or an edit.
export function SemanticReview({candidates=[],stale=false}) {
 const [filter,setFilter]=useState('all'),[page,setPage]=useState(0);
 const hasSemantic=candidates.some(point=>Array.isArray(point.semanticMatch?.fields));
 const matched=candidates.filter(point=>point.semanticMatch?.fields?.length).length;
 const rows=candidates.filter(point=>filter==='all'||filter==='semantic'&&point.semanticMatch?.fields?.length||filter==='unit'&&point.type==='analog'&&!point.unit);
 const pageCount=Math.max(1,Math.ceil(rows.length/pageSize)),current=Math.min(page,pageCount-1);
 return <details className="ps-card"><summary>点名语义与单位核对</summary>
  <p>点名语义是检查建议，不能确定遥信 0 / 1 的现场含义，也不会修改点位或运行值。单位候选需要人工核对；已填写单位以点位设置为准，不自动换算数值。{stale?'资料已修改，以下为上次检查结果，请重新检查。':''}</p>
  {hasSemantic?<p>本次语义检查：{matched} / {candidates.length} 个点有字段结果。未命中不代表点位有误。</p>:<p>本次检查未返回语义匹配结果；请重新检查以获取结果。</p>}
  <label>查看范围 <select aria-label="筛选点名语义与单位" value={filter} onChange={event=>{setFilter(event.target.value);setPage(0);}}><option value="all">全部点位</option><option value="semantic">有语义字段结果</option><option value="unit">遥测单位未填写</option></select></label>
  <div className="ps-map-table"><table><thead><tr><th>点名</th><th>点名语义及依据</th><th>单位</th><th>单位候选（待核对）</th></tr></thead><tbody>{rows.slice(current*pageSize,(current+1)*pageSize).map((point,index)=><tr key={`${point.pointId||point.name}-${index}`}><td>{point.name}</td><td>{Array.isArray(point.semanticMatch?.fields)?point.semanticMatch.fields.length?point.semanticMatch.fields.map((field,i)=><FieldEvidence key={`${field.field}-${i}`} field={field}/>):'未匹配到语义字段':'未返回检查结果'}</td><td>{point.unit||'—'}<small> {Object.hasOwn(unitSources,point.unitRecognition)?unitSources[point.unitRecognition]:'来源未记录'}</small></td><td>{point.unitCandidates?.join(' / ')||'—'}</td></tr>)}</tbody></table>{!rows.length&&<p>当前范围没有点位。</p>}</div>
  <div className="ps-semantic-pagination"><span>{rows.length} 条 · {current+1} / {pageCount} 页</span><button type="button" disabled={!current} onClick={()=>setPage(current-1)}>上一页</button><button type="button" disabled={current+1>=pageCount} onClick={()=>setPage(current+1)}>下一页</button></div>
 </details>;
}
