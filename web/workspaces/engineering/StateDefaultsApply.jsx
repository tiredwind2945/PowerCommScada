import React,{useState,useRef,useEffect} from 'react';
import {createScadaPointClient} from '../../features/points/scada-client.mjs';
import {validStateSemantics} from '../../shared/point-ui/model.mjs';
import {stateCategoryLabel} from './StateDefaultsPage.jsx';
import {rememberPendingWrite,clearPendingWrite,readPendingWrite,migrateLegacyPending,withPendingWriteLock,stateMappingDigest,unknownWriteStatus} from './../../features/project/pending-write.mjs';

const sameInputs=(a,b)=>Array.isArray(a)&&Array.isArray(b)&&a.length===b.length&&JSON.stringify(a.map(({bindingId,channelId,ioa,typeId,enabled})=>({bindingId,channelId,ioa,typeId,enabled})).sort((x,y)=>x.bindingId.localeCompare(y.bindingId)))===JSON.stringify(b.map(({bindingId,channelId,ioa,typeId,enabled})=>({bindingId,channelId,ioa,typeId,enabled})).sort((x,y)=>x.bindingId.localeCompare(y.bindingId)));
export const isUnknownWrite=unknownWriteStatus;
const mappingOf=c=>({schemaVersion:1,origin:'default',category:c.category,ruleVersion:c.ruleVersion,falseText:c.falseText,trueText:c.trueText});
export function candidateMatchesPoint(candidate,point) {
 const p=candidate?.plannedPoint,c=candidate?.stateDefaultCandidate;
 return !!c&&c.origin==='default'&&validStateSemantics(mappingOf(c))&&!!p&&p.type==='single_point'&&point?.type==='single_point'&&candidate.pointId===point.id&&p.name===point.name&&point.stateSemantics===null&&sameInputs(p.iec104Inputs,point.inputs);
}
export function StateDefaultsApply({context,setupClient,revisionId,revisionRowVersion,setupRowVersion,disabled,onPending,onChanged,recoveryVersion}) {
 const storageKey=`state-defaults-unknown:${context.actorUserId||''}:${context.projectId}:${revisionId}`;
 const [rows,setRows]=useState(null),[selected,setSelected]=useState([]),[busy,setBusy]=useState(false),[unknown,setUnknown]=useState(()=>{try{return readPendingWrite(storageKey);}catch{return {corrupt:true};}}),[message,setMessage]=useState(''),[page,setPage]=useState(0);
 const serial=useRef(0),snapshot=useRef(null),pointClient=useRef(null);
 if(!pointClient.current)pointClient.current=createScadaPointClient(context);
 const pending=(selected.length>0||busy||!!unknown); const notify=(value)=>onPending?.(value);
 useEffect(()=>{onPending?.(pending);},[pending,onPending]);
 useEffect(()=>{try{setUnknown(readPendingWrite(storageKey));}catch{setUnknown({corrupt:true});}},[storageKey,recoveryVersion]);
 useEffect(()=>{let live=true;void withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,()=>migrateLegacyPending(storageKey,async old=>old.stateSemantics?{pointId:old.pointId,oldVersion:old.oldVersion,stateDigest:await stateMappingDigest(old.stateSemantics),saved:old.saved}:old)).then(value=>{if(live&&value)setUnknown(value);}).catch(()=>{});return()=>{live=false;};},[storageKey]);
 useEffect(()=>{const listener=event=>{if(event.key!==storageKey)return;try{setUnknown(readPendingWrite(storageKey));}catch{setUnknown({corrupt:true});}};window.addEventListener('storage',listener);return()=>window.removeEventListener('storage',listener);},[storageKey]);
 async function preview(){if(disabled||busy||unknown)return;setBusy(true);notify(true);setMessage('正在检查已保存的工程和点表…');const n=++serial.current;
  try{const fields={revisionId,expectedRevisionRowVersion:revisionRowVersion,expectedSetupRowVersion:setupRowVersion};const plan=await setupClient.plan(fields);if(n!==serial.current)return;if(!plan.ready)throw Error('工程检查未通过，请先返回工程配置处理检查项。');
   const counts=new Map();for(const c of plan.candidates)counts.set(c.pointId,(counts.get(c.pointId)||0)+1);
   const candidates=new Map(plan.candidates.filter(c=>counts.get(c.pointId)===1&&c.stateDefaultCandidate&&c.plannedPoint).map(c=>[c.pointId,c]));
   const matched=[];let afterPointId='',pages=0;
   do{const result=await pointClient.current.list(revisionId,{afterPointId});if(n!==serial.current)return;if(result.revisionRowVersion!==revisionRowVersion)throw Error('草稿版本已变化，请重新读取后预览。');for(const point of result.points){const c=candidates.get(point.id);if(c&&candidateMatchesPoint(c,point))matched.push({point,candidate:c});}afterPointId=result.nextAfterPointId||'';if(++pages>40)throw Error('点表超出预览范围，请分批核对。');}while(afterPointId);
   snapshot.current={revisionRowVersion,setupRowVersion};setRows(matched);setSelected([]);setPage(0);setMessage(`可预览 ${matched.length} 个当前未配置点。仅列出计划与草稿点名、类型和完整输入绑定一致的点；请逐项核对。`);
  }catch(error){if(n===serial.current){setRows(null);setMessage(error.message||'预览失败，请重新读取。');if(error.status===401)context.onSessionExpired?.();}}
  finally{if(n===serial.current){setBusy(false);notify(false);}}
 }
 async function apply(){if(disabled||busy||unknown||!selected.length||!snapshot.current||snapshot.current.revisionRowVersion!==revisionRowVersion||snapshot.current.setupRowVersion!==setupRowVersion)return;setBusy(true);notify(true);let version=revisionRowVersion,saved=0,unresolved=false;const targets=rows.filter(row=>selected.includes(row.point.id));
  try{await withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,async()=>{if(readPendingWrite(storageKey)||readPendingWrite(`state-defaults-save:${context.actorUserId||''}:${context.projectId}:${revisionId}`))throw Error('已有待核查写入，请先核查原操作。');for(const row of targets){const fresh=await pointClient.current.get(revisionId,row.point.id);if(fresh.rowVersion!==row.point.rowVersion||!candidateMatchesPoint(row.candidate,fresh))throw Error(`“${row.point.name}”已变化或已配置，请重新预览。`);
    const stateSemantics=mappingOf(row.candidate.stateDefaultCandidate);
    const pendingWrite={pointId:fresh.id,oldVersion:fresh.rowVersion,stateDigest:await stateMappingDigest(stateSemantics),saved};
    rememberPendingWrite(storageKey,pendingWrite);setUnknown(pendingWrite);
    try{await pointClient.current.save(revisionId,version,{...fresh,stateSemantics},true);}catch(error){if(isUnknownWrite(error)){unresolved=true;throw Error(`“${fresh.name}”保存结果未知，必须按原点核查；不会重发。`);}try{clearPendingWrite(storageKey,pendingWrite);setUnknown(null);}catch{unresolved=true;throw Error('待核查记录无法清除，请检查浏览器存储。');}throw error;}
    saved++;try{clearPendingWrite(storageKey,pendingWrite);setUnknown(null);}catch{unresolved=true;throw Error('点位已保存，但待核查记录无法清除，请先核查原点。');}const latest=await pointClient.current.list(revisionId,{});if(BigInt(latest.revisionRowVersion)!==BigInt(version)+1n)throw Error('草稿版本发生其他变更，请重新读取。');version=latest.revisionRowVersion;
   }});
   setRows(null);setSelected([]);snapshot.current=null;setMessage(`已保存 ${saved} 个点的默认预设到草稿，仍须发布；请现场核对。`);await onChanged?.();
  }catch(error){setRows(null);setSelected([]);snapshot.current=null;setMessage(`已确认保存 ${saved}/${targets.length} 个点，已停止。${error.message||'请重新读取核对。'}`);await onChanged?.();if(error.status===401)context.onSessionExpired?.();}
  finally{setBusy(false);if(!unresolved)notify(false);}
 }
 async function reconcile(){if(!unknown||busy)return;setBusy(true);notify(true);try{await withPendingWriteLock(`state-defaults:${context.projectId}:${revisionId}`,async()=>{const expected=readPendingWrite(storageKey);if(!expected||JSON.stringify(expected)!==JSON.stringify(unknown)||unknown.corrupt)throw Error('待核查记录已变化或无法读取，请重新核对。');const p=await pointClient.current.get(revisionId,unknown.pointId);const x=p.stateSemantics;const matches=x&&(unknown.stateDigest?await stateMappingDigest(x)===unknown.stateDigest:unknown.stateSemantics&&['schemaVersion','falseText','trueText','origin','ruleVersion','category'].every(key=>x[key]===unknown.stateSemantics[key]));if(BigInt(p.rowVersion)!==BigInt(unknown.oldVersion)+1n||!matches)throw Error('尚不能确认原点的保存结果；不会重发，请稍后再次核查。');clearPendingWrite(storageKey,unknown);setUnknown(null);});setMessage('已读回原点的目标设置和更新版本；原批次已停止，请重新预览其他点。');await onChanged?.();notify(false);}catch(error){setMessage(error.message||'核查失败，结果仍未知。');}finally{setBusy(false);}}
 function choose(id,checked){const next=checked?[...selected,id]:selected.filter(x=>x!==id);setSelected(next);notify(next.length>0);}
 return <section className="ps-card" aria-label="已有点状态预设"><h2>已有点预览与应用</h2><p>仅预览当前为空且名称、类型及输入绑定与检查计划一致的单点；空值也可能是人工清空，请逐项排除不应填写的点。保存后仍需发布。</p><button type="button" disabled={disabled||busy||!!unknown||selected.length>0} onClick={()=>void preview()}>检查并预览已有点</button>{message&&<p role="status">{message}</p>}{unknown&&<button type="button" disabled={busy} onClick={()=>void reconcile()}>按原点核查未知结果</button>}{rows&&<><div className="ps-map-table state-defaults-candidates"><table><thead><tr><th>选择</th><th>点名</th><th>默认类别</th><th>0 / 1 预设</th><th>依据</th></tr></thead><tbody>{rows.slice(page*25,page*25+25).map(({point,candidate})=><tr key={point.id}><td><input type="checkbox" aria-label={`选择${point.name}`} checked={selected.includes(point.id)} disabled={busy} onChange={e=>choose(point.id,e.target.checked)}/></td><td>{point.name}</td><td>{stateCategoryLabel(candidate.stateDefaultCandidate.category)}</td><td>{candidate.stateDefaultCandidate.falseText} / {candidate.stateDefaultCandidate.trueText}</td><td>{candidate.stateDefaultCandidate.evidence?.join('、')||'—'}</td></tr>)}</tbody></table></div><div className="ps-semantic-pagination"><span>{rows.length} 条 · {page+1} / {Math.max(1,Math.ceil(rows.length/25))} 页 · 已选 {selected.length}</span><button type="button" disabled={!page||busy} onClick={()=>setPage(page-1)}>上一页</button><button type="button" disabled={(page+1)*25>=rows.length||busy} onClick={()=>setPage(page+1)}>下一页</button><button type="button" disabled={busy||!rows.length} onClick={()=>{setSelected(rows.map(row=>row.point.id));notify(true);}}>选择全部候选</button><button type="button" disabled={busy||!selected.length} onClick={()=>void apply()}>应用选中点的预设</button><button type="button" disabled={busy} onClick={()=>{setRows(null);setSelected([]);snapshot.current=null;notify(false);}}>取消预览</button></div></>}</section>;
}
