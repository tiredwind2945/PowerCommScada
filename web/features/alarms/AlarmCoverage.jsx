import {TablePagination} from '../../shared/ui/TablePagination.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createEquipmentClient} from '../equipment/client.mjs';
import {createAlarmClient} from './client.mjs';
import {recommendationStatus} from './recommendations.mjs';
import {alarmConditionSummary} from './summary.mjs';
import {conditionNames,severityLabel} from './model.mjs';
import {coverageLabels,loadAlarmCoverage,filterCoverage} from './coverage.mjs';
export function AlarmCoverage({context,revisionRowVersion,locked,onSelect,onCreate,canCreate}){
  const [rows,setRows]=useState(null),[busy,setBusy]=useState(false),[message,setMessage]=useState(''),[query,setQuery]=useState(''),[status,setStatus]=useState('all'),[offset,setOffset]=useState(0);
  const serial=useRef(0),controller=useRef(null),callbacks=useRef(context);callbacks.current=context;
  const clients=useMemo(()=>({equipment:createEquipmentClient(context),alarm:createAlarmClient(context)}),[context.projectId,context.revisionId,context.csrfToken]);
  useEffect(()=>{serial.current++;controller.current?.abort();setRows(null);setBusy(false);setMessage('点击检查读取当前获授权的草稿配置。');setOffset(0);return()=>{serial.current++;controller.current?.abort();};},[clients,revisionRowVersion,context.visible,context.refreshVersion,locked]);
  async function check(){
    controller.current?.abort();controller.current=new AbortController();const n=++serial.current;setRows(null);setBusy(true);setOffset(0);setMessage('正在核对设备目录与规则版本…');
    try{const result=await loadAlarmCoverage(clients.equipment,clients.alarm,revisionRowVersion,controller.current.signal);if(n!==serial.current)return;setRows(result);setMessage('检查完成，仅反映当前可见的草稿配置。');}
    catch(error){if(n!==serial.current)return;if(error.status===401)callbacks.current.onSessionExpired?.();setMessage(error.message||'检查失败，请重新读取。');}
    finally{if(n===serial.current)setBusy(false);}
  }
  const filtered=useMemo(()=>filterCoverage(rows||[],query,status),[rows,query,status]);
  return <section className="pc-alarm-coverage" aria-label="设备告警覆盖检查"><h3>设备告警覆盖检查</h3>
    <p>按设备槽位关联逻辑点与规则。未见规则可能与授权范围有关；已见启用规则也不代表绑定有效、告警条件完整或已经发布。控制槽位不一定需要告警，请逐项确认。</p>
    <button type="button" disabled={busy||locked||!revisionRowVersion||!context.visible} onClick={()=>void check()}>检查设备告警覆盖</button><p role="status">{message}</p>
    {rows && <><div className="pc-alarm-query"><label>搜索设备、槽位或点 ID<input value={query} onChange={e=>{setQuery(e.target.value);setOffset(0);}}/></label><label>配置状态<select value={status} onChange={e=>{setStatus(e.target.value);setOffset(0);}}><option value="all">全部</option><option value="suggestedMissing">建议条件尚未见启用</option>{Object.entries(coverageLabels).map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label></div>
      <p>共 {rows.length} 个设备槽位检查项，筛选后 {filtered.length} 项。未绑定项须在设备目录中配置；规则在下方新建或编辑。</p>
      <div className="pc-alarm-table"><table><thead><tr>{['设备','槽位 / 逻辑点','配置状态','角色条件建议','可见规则 / 条件'].map(label=><th key={label}>{label}</th>)}</tr></thead><tbody>{filtered.slice(offset,offset+50).map(row=><tr key={`${row.equipmentId}:${row.slotId}`}><td>{row.equipmentName}<small>{row.equipmentId}</small></td><td>{row.slotName||'—'}<small>{row.pointId||'未绑定'}</small></td><td>{coverageLabels[row.status]}</td><td><small>{row.recommendations.note}</small>{row.recommendations.items.map(item=><div key={item.kind}>{conditionNames[item.kind]}：{recommendationStatus[item.status]}{item.status!=='visible' && <button type="button" disabled={locked||busy||!canCreate||!row.pointId} onClick={()=>onCreate(row,item.kind)}>补配{conditionNames[item.kind]}</button>}</div>)}</td><td>{row.rules.length?row.rules.map(record=><button type="button" key={record.rule.ruleId} disabled={locked} onClick={()=>onSelect(record)}>{severityLabel(record.rule)} · {record.rule.ruleId} · {conditionNames[record.rule.kind]} · {record.enabled?'启用':'停用'}<small>{alarmConditionSummary(record.rule)}</small><small className="pc-alarm-guidance">{record.rule.guidance}</small></button>):'—'}<button type="button" disabled={locked||busy||!canCreate||!row.pointId} onClick={()=>onCreate(row)}>为此槽位新建规则</button></td></tr>)}</tbody></table></div>
      <TablePagination label="告警覆盖检查分页" itemLabel="项" pageNumber={Math.floor(offset/50)+1} pageSize={50} totalCount={filtered.length} totalPages={Math.max(1,Math.ceil(filtered.length/50))} onPage={page=>setOffset(((page==='last'?Math.max(1,Math.ceil(filtered.length/50)):page)-1)*50)}/></>}
  </section>;
}
