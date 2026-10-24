import React,{useEffect,useRef,useState} from 'react';
import {readTemplatePolicyDistributionTargets,previewTemplatePolicyDistribution,executeTemplatePolicyDistribution,MaximumPolicyDistributionTargets} from './template-policy-distribution.mjs';
import {reusableTemplateAlarms} from './template-policy-reuse.mjs';
import {inspectTemplatePolicyPending} from './template-policy-save.mjs';
import {clearTemplatePolicyPending} from './template-policy-pending.mjs';
import {TemplatePolicyPreviewMillis} from './template-policy-model.mjs';
import {PolicySummary} from './TemplatePolicySummary.jsx';
import {conditionNames,severityNames} from '../alarms/model.mjs';
const labels={confirmed:'已保存',skipped:'保持 / 跳过',rejected:'已拒绝',unknown:'结果未知',notSubmitted:'未提交',reconciled:'已核对现状'};
export function TemplatePolicyDistribution({source,context,editable,onClose,onSaved,onDenied}){
 const [choices,setChoices]=useState([]),[mode,setMode]=useState('alarm'),[ruleId,setRuleId]=useState('');
 const [review,setReview]=useState(null),[confirmed,setConfirmed]=useState(false),[report,setReport]=useState(null),[pending,setPending]=useState(null),[inspected,setInspected]=useState(null),[message,setMessage]=useState(''),[busy,setBusy]=useState(false);
 const controller=useRef(null),alive=useRef(true),callbacks=useRef({});callbacks.current={onClose,onSaved,onDenied};
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;controller.current?.abort();};},[]);
 useEffect(()=>{if(!review||report)return;const timer=setTimeout(()=>{setReview(null);setConfirmed(false);setMessage('整批预览已过期，请重新读取。');},TemplatePolicyPreviewMillis);return()=>clearTimeout(timer);},[review,report]);
 const canEdit=editable&&context.editable&&context.visible&&!busy&&!report;
 function choose(id,checked){setReview(null);setConfirmed(false);setChoices(old=>checked?[...old,{equipmentId:id,replaceHistory:false}]:old.filter(c=>c.equipmentId!==id));}
 function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);return controller.current.signal;}
 function failure(error){setReview(null);setConfirmed(false);setMessage(error.message);if([401,403].includes(error.status))callbacks.current.onDenied?.(error);}
 async function preview(){if(!canEdit)return;const signal=begin();setReview(null);setConfirmed(false);try{
  const input=choices.map(c=>({...c,newRuleId:'tpl-alarm-'+crypto.randomUUID()}));
  const targets=await readTemplatePolicyDistributionTargets(source,input,context,{signal});
  const result=previewTemplatePolicyDistribution(source,targets,input,{mode,sourceRuleId:ruleId},context);
  if(alive.current){setReview(result);setMessage('请逐项核对整批候选；每次保存独立提交，首错停止。');}
 }catch(error){if(alive.current)failure(error);}finally{if(alive.current)setBusy(false);}}
 async function execute(){if(!canEdit||!review||!confirmed)return;const signal=begin();
  try{const result=await executeTemplatePolicyDistribution(review,context,{signal,onPending:r=>{if(alive.current)setPending(r);},onProgress:r=>{if(alive.current)setReport(r);}});
   if(alive.current){setReport(result);setPending(result.pending);setMessage(result.error?'本轮已停止；已保存项保留，后续项不会自动续跑。':'本轮已完成逐项处理。');if([401,403].includes(result.error?.status))callbacks.current.onDenied?.(result.error);}
  }catch(error){if(alive.current)failure(error);}finally{if(alive.current)setBusy(false);}
 }
 async function verify(){if(!pending||busy)return;const signal=begin();setInspected(null);try{
  const result=await inspectTemplatePolicyPending(pending,context,{signal});if(!alive.current)return;setInspected(result);
  if(result.status==='confirmed'){clearTemplatePolicyPending(context,pending);setReport(old=>({...old,pending:null,revisionRowVersion:result.revisionRowVersion,items:old.items.map(i=>i.status==='unknown'?{...i,status:'confirmed',message:'已核验精确目标版本与摘要'}:i)}));setPending(null);setMessage('原目标已确认；未提交项仍不继续，请结束后重新建立清单。');}
  else setMessage(result.status==='advanced'?'修订已推进但原目标未吻合，请核对现状后明确接受。':'原请求结果仍未确认，请继续核验；不会自动重发。');
 }catch(error){if(alive.current)failure(error);}finally{if(alive.current)setBusy(false);}}
 function accept(){if(!pending||busy||inspected?.status!=='advanced')return;clearTemplatePolicyPending(context,pending);setPending(null);setReport(old=>({...old,pending:null,revisionRowVersion:inspected.revisionRowVersion,items:old.items.map(i=>i.status==='unknown'?{...i,status:'reconciled',message:'已接受当前草稿，未记原请求成功'}:i)}));setMessage('已接受现状，未提交项需重新预览。');}
 function finish(){if(busy||pending||!report)return;callbacks.current.onSaved?.({mode:report.items.some(i=>i.status==='confirmed')?report.mode:'refresh',revisionRowVersion:report.revisionRowVersion});callbacks.current.onClose?.();}
 return <section aria-label="模板角色策略批量分发" className="pc-equipment-card pc-policy-distribution"><h5>批量分发 · {source.device.name} / {source.role.name}</h5><p>每批1～{MaximumPolicyDistributionTargets}台。各项独立保存，首错停止；已成功项保留，后续项需重新预览。</p>
 {!report&&<><label>分发策略<select aria-label="分发策略类型" value={mode} disabled={!canEdit} onChange={e=>{setMode(e.target.value);setReview(null);setConfirmed(false);}}><option value="alarm">一条普通告警</option><option value="history">历史策略</option></select></label>
 {mode==='alarm'&&<label>来源告警<select aria-label="分发来源告警" value={ruleId} disabled={!canEdit} onChange={e=>{setRuleId(e.target.value);setReview(null);setConfirmed(false);}}><option value="">明确选择来源告警</option>{reusableTemplateAlarms(source).map(r=><option key={r.rule.ruleId} value={r.rule.ruleId}>{r.rule.ruleId} · {conditionNames[r.rule.kind]} · {severityNames[r.rule.severity]}</option>)}</select></label>}
 <p>告警新建独立规则，相同策略跳过；历史默认保持目标已有策略，替换须逐项明确选择。</p>
 <fieldset disabled={!canEdit}><legend>选择目标设备（{choices.length} / {MaximumPolicyDistributionTargets}）</legend>{source.peers.map(peer=>{const choice=choices.find(c=>c.equipmentId===peer.equipmentId);return <div key={peer.equipmentId}><label><input aria-label={`分发到 ${peer.name}`} type="checkbox" checked={!!choice} disabled={!choice&&choices.length>=MaximumPolicyDistributionTargets} onChange={e=>choose(peer.equipmentId,e.target.checked)}/>{peer.name} · {peer.equipmentId}</label>{mode==='history'&&choice&&<label><input aria-label={`允许替换 ${peer.name} 的历史策略`} type="checkbox" checked={choice.replaceHistory} onChange={e=>{setChoices(old=>old.map(c=>c.equipmentId===peer.equipmentId?{...c,replaceHistory:e.target.checked}:c));setReview(null);setConfirmed(false);}}/>明确允许替换此目标已有历史策略</label>}</div>;})}</fieldset>
 <button type="button" disabled={!canEdit||!choices.length||mode==='alarm'&&!ruleId||mode==='history'&&!source.point.historyPolicy} onClick={()=>void preview()}>读取整批并预览差异</button>
 <button type="button" disabled={busy} onClick={()=>callbacks.current.onClose?.()}>取消批量分发</button>
 {review&&<section aria-label="整批策略固定预览"><h5>整批固定预览 · 草稿 {review.revisionRowVersion}</h5><p>预览有效120秒。下列新旧值及来源仅用于本次确认，不授予运行资格。</p>{review.items.map(item=><details key={item.equipmentId} open><summary>{item.name} · {item.status==='skipped'?'保持 / 跳过':'待保存'} {item.reason}</summary>{item.plan&&<><p>目标 {item.plan.targetId} · 原记录版本 {item.plan.expectedRowVersion}{item.plan.mode==='alarm'&&item.plan.after.rule.kind==='booleanEquals'&&` · 有效原值 ${item.origin.sourceActiveValue} → ${item.origin.targetActiveValue}`}</p><div className="pc-template-policy-diff"><div><b>原策略</b><PolicySummary mode={item.plan.mode} value={item.plan.before}/></div><div><b>候选策略</b><PolicySummary mode={item.plan.mode} value={item.plan.after}/></div></div><details><summary>查看稳定身份与原始差异</summary><div className="pc-template-policy-diff"><pre>{JSON.stringify(item.plan.before,null,2)}</pre><pre>{JSON.stringify(item.plan.after,null,2)}</pre></div></details></>}</details>)}
 <label><input type="checkbox" checked={confirmed} disabled={!canEdit} onChange={e=>setConfirmed(e.target.checked)}/>已核对整批差异，并知晓逐项提交、首错停止及已成功项保留</label>
 <button type="button" disabled={!canEdit||!confirmed||!review.items.some(i=>i.status==='ready')} onClick={()=>void execute()}>确认逐项保存本批草稿</button></section>}
 </>}
 {report&&<section aria-label="分发逐项结果"><h5>逐项结果</h5><table><thead><tr><th>目标设备</th><th>结果</th><th>说明</th></tr></thead><tbody>{report.items.map(i=><tr key={i.equipmentId}><td>{i.name}</td><td>{labels[i.status]}</td><td>{i.message}</td></tr>)}</tbody></table>
 {pending&&<><p>当前未知目标 {pending.targetId}，只读核验原请求。</p><button type="button" disabled={busy} onClick={()=>void verify()}>核验本条未知结果</button>{inspected?.status==='advanced'&&<><pre>{JSON.stringify(inspected.target,null,2)}</pre><button type="button" disabled={busy} onClick={accept}>接受当前目标草稿</button></>}</>}
 <button type="button" disabled={busy||!!pending} onClick={finish}>结束本轮并刷新草稿</button></section>}
 {message&&<p role="status">{message}</p>}
 </section>;
}
