import {maximumAlarmRules} from '../alarms/capacity.mjs';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {templatePolicyRoles,readTemplatePolicySource,templatePolicyScope,templatePolicyClients,canonical} from './template-policy-source.mjs';
import {newTemplateAlarm,chooseTemplateAlarmKind,previewTemplateAlarm,previewTemplateHistory,templateAlarmKinds,editableTemplateAlarm,assertTemplatePolicyPreview,TemplatePolicyPreviewMillis} from './template-policy-model.mjs';
import {readTemplatePolicyPending,clearTemplatePolicyPending} from './template-policy-pending.mjs';
import {saveTemplatePolicy,inspectTemplatePolicyPending} from './template-policy-save.mjs';
import {readTemplatePolicyReuseSource,reusableTemplateAlarms,previewTemplatePolicyReuse,saveTemplatePolicyReuse} from './template-policy-reuse.mjs';
import {conditionNames,severityNames,numericKind} from '../alarms/model.mjs';
import {TemplatePolicyDistribution} from './TemplatePolicyDistribution.jsx';
import {HistorySummary,PolicySummary} from './TemplatePolicySummary.jsx';
import {defaultHistoryPolicy} from '../../shared/point-ui/model.mjs';
const number=value=>value===''||String(value).trim()===''?NaN:Number(value);
const historyForm=policy=>({...structuredClone(policy||defaultHistoryPolicy()),inputSource:policy?.inputSource||'realtime',periodicMillis:policy?.periodicMillis??'',maximumGapMillis:policy?.maximumGapMillis??''});
export function TemplatePolicyEditor({device,directory,context,revisionRowVersion,editable,onPendingChange,onSaved,onDenied}){
 const [roleId,setRoleId]=useState(''),[snapshot,setSnapshot]=useState(null),[form,setForm]=useState(null),[mode,setMode]=useState('alarm');
 const [enabled,setEnabled]=useState(true),[historyAction,setHistoryAction]=useState('edit');
 const [plan,setPlan]=useState(null),[confirmed,setConfirmed]=useState(false),[busy,setBusy]=useState(false),[message,setMessage]=useState('');
 const [pending,setPending]=useState(()=>readTemplatePolicyPending(context)),[inspected,setInspected]=useState(null);
 const [reuseDeviceId,setReuseDeviceId]=useState(''),[reuseSource,setReuseSource]=useState(null),[reuseRuleId,setReuseRuleId]=useState(''),[reuseTargetId,setReuseTargetId]=useState(''),[reuseReview,setReuseReview]=useState(null),[distributing,setDistributing]=useState(false);
 const scope=templatePolicyScope(context),deviceKey=canonical(device),clients=useMemo(()=>templatePolicyClients(context),[context.projectId,context.revisionId,context.csrfToken]);
 const current=useRef({}),serial=useRef(0),controller=useRef(null);current.current={context,editable,onPendingChange,onSaved,onDenied,scope};
 const roles=templatePolicyRoles(device,directory),dirty=!!form||!!pending||busy||!!reuseSource||distributing;
 const usable=snapshot?.scope===scope&&snapshot.revisionRowVersion===revisionRowVersion;
 const canEdit=editable&&context.visible&&context.editable&&!busy&&!pending&&!distributing;
 useEffect(()=>{onPendingChange?.(dirty);return()=>onPendingChange?.(false);},[dirty,onPendingChange]);
 useEffect(()=>{
  serial.current++;controller.current?.abort();setSnapshot(null);setForm(null);setPlan(null);setConfirmed(false);setBusy(false);setInspected(null);
  setPending(readTemplatePolicyPending(context));setMessage('');
  setDistributing(false);setReuseDeviceId('');setReuseSource(null);setReuseRuleId('');setReuseTargetId('');setReuseReview(null);
 },[scope,revisionRowVersion,deviceKey]);
 useEffect(()=>()=>{serial.current++;controller.current?.abort();},[]);
 useEffect(()=>{if(!plan)return;const timer=setTimeout(()=>{setPlan(null);setConfirmed(false);setMessage('策略预览已过期，请重新预览并核对。');},TemplatePolicyPreviewMillis);return()=>clearTimeout(timer);},[plan]);
 useEffect(()=>{if(context.editable&&context.visible&&editable)return;serial.current++;controller.current?.abort();setBusy(false);setSnapshot(null);setForm(null);setPlan(null);setConfirmed(false);setReuseSource(null);setReuseReview(null);setDistributing(false);},[context.editable,context.visible,editable]);
 useEffect(()=>{if(!dirty)return;const warn=e=>{e.preventDefault();e.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty]);
 function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
 function failure(error){setPlan(null);setReuseReview(null);setConfirmed(false);setMessage(error.message);if([401,403].includes(error.status)){setSnapshot(null);setForm(null);setReuseSource(null);setDistributing(false);current.current.onDenied?.(error);}}
 async function load(){const n=begin();setSnapshot(null);setPlan(null);setForm(null);try{
  const result=await readTemplatePolicySource(context,device,roleId,revisionRowVersion,controller.current.signal,clients);
  if(n===serial.current){setSnapshot(result);setMessage('当前可见策略已读取；未选中的策略保持。');}
 }catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
 function chooseAlarm(value){
  if(!canEdit||!usable)return;
  setPlan(null);setConfirmed(false);setMode('alarm');
  const existing=snapshot.rules.find(r=>r.rule.ruleId===value);
  setForm(existing?{...structuredClone(existing.rule),schemaVersion:3,severity:existing.rule.severity||'',guidance:existing.rule.guidance||''}:newTemplateAlarm(snapshot,'tpl-alarm-'+crypto.randomUUID()));setEnabled(existing?.enabled??true);
 }
 function useSuggestion(kind){
  if(!canEdit||!usable)return;const hint=snapshot.role.suggestion?.[kind];if(!hint)return;
  setPlan(null);setConfirmed(false);setMode(kind);
  if(kind==='alarm'){setForm({...newTemplateAlarm(snapshot,'tpl-alarm-'+crypto.randomUUID()),...structuredClone(hint)});setEnabled(false);}
  else {setHistoryAction('edit');setForm(historyForm(hint));}
  setMessage('已将固定模板建议载入本地表单；原策略保持，请预览并逐条确认。新告警默认停用。');
 }
 function editHistory(){
  if(!canEdit||!usable)return;setMode('history');setHistoryAction('edit');setForm(historyForm(snapshot.point.historyPolicy));setPlan(null);setConfirmed(false);
 }
 async function loadReuse(){if(!canEdit||!usable||!reuseDeviceId)return;const n=begin();setPlan(null);setReuseReview(null);setReuseSource(null);setReuseRuleId('');setReuseTargetId('');setConfirmed(false);
  try{const source=await readTemplatePolicyReuseSource(context,snapshot,reuseDeviceId,controller.current.signal,clients);if(n===serial.current){setReuseSource(source);setMessage('来源策略已读取；请明确选择本次复用项，原目标策略默认保持。');}}
  catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
 }
 function previewReuse(kind){if(!canEdit||!usable||!reuseSource)return;try{
  const review=previewTemplatePolicyReuse(reuseSource,snapshot,{mode:kind,sourceRuleId:reuseRuleId,targetRuleId:reuseTargetId,newRuleId:'tpl-alarm-'+crypto.randomUUID()},context);
  setReuseReview(review);setPlan(review.plan);setConfirmed(false);setMessage('请核对来源策略、目标差异及极性转换；本次仅保存目标这一条策略。');
 }catch(error){failure(error);}}
 function patch(key,value){setForm(old=>({...old,[key]:value}));setPlan(null);setConfirmed(false);}
 function preview(){try{
  const value=mode==='alarm'?previewTemplateAlarm(snapshot,form,enabled,context):previewTemplateHistory(snapshot,historyAction==='disable'?null:
   {...form,periodicMillis:form.periodicMillis===''?null:number(form.periodicMillis),maximumGapMillis:form.maximumGapMillis===''?null:number(form.maximumGapMillis),floatDeadband:number(form.floatDeadband)},context);
  setPlan(value);setConfirmed(false);setMessage('请逐项核对原策略与候选；本次只保存这一条策略。');
 }catch(error){failure(error);}}
 async function save(){if(!canEdit||!confirmed||!plan)return;
  try{assertTemplatePolicyPreview(plan,snapshot,context);}catch(error){failure(error);return;}
  const n=begin();
  try{const options={signal:controller.current.signal,clients,onPending:value=>{if(n===serial.current)setPending(value);}};
   const receipt=await (reuseReview?saveTemplatePolicyReuse(reuseReview,reuseSource,snapshot,context,options):saveTemplatePolicy(plan,snapshot,context,options));
   if(n===serial.current){setForm(null);setPlan(null);setConfirmed(false);setSnapshot(null);setReuseSource(null);setReuseReview(null);setMessage('策略草稿已保存，发布后生效。');current.current.onSaved?.(receipt);}
  }catch(error){if(n===serial.current){if(error.pending)setPending(error.pending);failure(error);}}
  finally{if(n===serial.current)setBusy(false);}
 }
 async function verify(){
  if(!pending||busy)return;const n=begin(),reference=pending;setInspected(null);
  try{const result=await inspectTemplatePolicyPending(reference,context,{signal:controller.current.signal,clients});
   if(n!==serial.current)return;setInspected(result);
   if(result.status==='confirmed'){clearTemplatePolicyPending(context,reference);setPending(null);setForm(null);setPlan(null);setReuseSource(null);setReuseReview(null);setMessage('已核验目标策略和精确新版本。');current.current.onSaved?.({mode:reference.mode,targetId:reference.targetId,revisionRowVersion:result.revisionRowVersion});}
   else setMessage(result.status==='advanced'?'当前修订已更新，原请求不能再按旧版本提交；可核对现状后接受当前草稿。':'尚未取得原保存的确定结果，请继续核验；不会自动重发。');
  }catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
 }
 function acceptCurrent(){
  if(!pending||busy||inspected?.status!=='advanced')return;
  clearTemplatePolicyPending(context,pending);setPending(null);setForm(null);setPlan(null);setSnapshot(null);setInspected(null);setReuseSource(null);setReuseReview(null);
  setMessage('已接受当前草稿，未将原请求宣称为保存成功。');current.current.onSaved?.({mode:'refresh',revisionRowVersion:inspected.revisionRowVersion});
 }
 const label=key=>mode==='alarm'?({booleanValue:'触发原值',threshold:'阈值',hysteresis:'回差',activationDelayMillis:'发生延时（毫秒）',recoveryDelayMillis:'恢复延时（毫秒）'}[key]||key):key;
 if(!device.cardTemplate&&!device.projectTemplate&&!pending)return null;
 return <section aria-label="模板角色策略" className="pc-equipment-card pc-template-policies"><h4>{device.name||device.equipmentId} · 模板角色的告警与历史策略</h4>
  <p>按已保存角色和真实来源核对，逐条保存草稿后另行发布。当前入口支持IEC104；已有其他策略保持。</p>
  {!editable&&<p>请先处理设备目录的未保存改动或版本冲突。</p>}
  {pending?<div role="status"><p>策略保存结果待核验：{pending.mode==='alarm'?'告警':'历史'} · {pending.targetId}。原目标仅查询，不重发。</p>
   <button type="button" disabled={busy||!context.visible} onClick={()=>void verify()}>核对策略保存结果</button>
   {inspected?.status==='advanced'&&<><pre>{JSON.stringify(inspected.target,null,2)}</pre><button type="button" disabled={busy||!context.visible} onClick={acceptCurrent}>接受当前草稿并结束核对</button></>}
  </div>:<><label>策略角色<select aria-label="策略角色" value={roleId} disabled={!canEdit||!!form||!!reuseSource} onChange={e=>{setRoleId(e.target.value);setSnapshot(null);setPlan(null);}}>
   <option value="">选择已保存模板角色</option>{roles.map(role=><option key={role.roleId} value={role.roleId}>{role.name} · {role.pointId||'未绑定'}</option>)}
  </select></label><button type="button" disabled={!canEdit||!roleId||!!form||!!reuseSource} onClick={()=>void load()}>读取角色策略</button>
  {usable&&<><p>槽 {snapshot.role.slotId} · 逻辑点 {snapshot.point.id} · {snapshot.point.type} / {snapshot.point.unit||'无单位'}{typeof snapshot.role.activeValue==='boolean'&&` · 模板有效原值 ${snapshot.role.activeValue}`}</p>
   <p>来源 {snapshot.source.nodeId} / {snapshot.source.channelId} / {snapshot.source.bindingId} · 草稿版本 {snapshot.revisionRowVersion}</p>
   <ul>{snapshot.rules.map(record=><li key={record.rule.ruleId}>{record.rule.ruleId} · {conditionNames[record.rule.kind]} · {record.enabled?'启用':'停用'}<button type="button" disabled={!canEdit||!!form||!!reuseSource||!editableTemplateAlarm(snapshot,record)} onClick={()=>chooseAlarm(record.rule.ruleId)}>编辑此告警策略</button></li>)}</ul>
   <div><b>当前历史策略</b><HistorySummary policy={snapshot.point.historyPolicy}/></div>
   {snapshot.role.suggestion&&<div aria-label="固定模板策略建议"><p>建议来自设备锁定版本，阈值与极性须按实际点确认；不自动覆盖已有策略。</p>{snapshot.role.suggestion.alarm&&<button type="button" disabled={!canEdit||!!form||!!reuseSource} onClick={()=>useSuggestion('alarm')}>载入模板普通告警建议</button>}{snapshot.role.suggestion.history&&<button type="button" disabled={!canEdit||!!form||!!reuseSource} onClick={()=>useSuggestion('history')}>载入模板历史建议</button>}</div>}
   <button type="button" disabled={!canEdit||!!form||!!reuseSource||snapshot.allRuleCount>=maximumAlarmRules} onClick={()=>chooseAlarm('')}>新建角色告警</button>
   <button type="button" disabled={!canEdit||!!form||!!reuseSource} onClick={editHistory}>编辑角色历史策略</button>
   <button type="button" disabled={!canEdit||!!form||!!reuseSource||!snapshot.peers?.length} onClick={()=>setDistributing(true)}>批量分发当前角色策略</button>
   {distributing&&<TemplatePolicyDistribution source={snapshot} context={context} editable={editable} onClose={()=>setDistributing(false)} onDenied={failure} onSaved={receipt=>{setDistributing(false);setSnapshot(null);current.current.onSaved?.(receipt);}}/>}
   {!distributing&&!form&&!!snapshot.peers?.length&&<section aria-label="同模板角色策略复用"><h5>从同模板设备复用</h5><p>仅选择同版本、同角色的已保存策略；逐条核对目标差异后保存。</p>
    <label>来源设备<select aria-label="策略复用来源设备" value={reuseDeviceId} disabled={!canEdit||!!reuseSource} onChange={e=>{setReuseDeviceId(e.target.value);setPlan(null);setReuseReview(null);setConfirmed(false);}}><option value="">明确选择来源设备</option>{snapshot.peers.map(p=><option key={p.equipmentId} value={p.equipmentId}>{p.name} · {p.equipmentId}</option>)}</select></label>
    <button type="button" disabled={!canEdit||!reuseDeviceId||!!reuseSource} onClick={()=>void loadReuse()}>读取复用来源策略</button>
    {reuseSource&&<><p>来源 {reuseSource.device.name} / {reuseSource.role.name} · 点 {reuseSource.point.id} · 目标 {snapshot.device.name} / {snapshot.role.name}</p>
     <label>来源告警<select aria-label="策略复用来源告警" value={reuseRuleId} disabled={!canEdit} onChange={e=>{setReuseRuleId(e.target.value);setPlan(null);setReuseReview(null);setConfirmed(false);}}><option value="">明确选择一条普通告警</option>{reusableTemplateAlarms(reuseSource).map(r=><option key={r.rule.ruleId} value={r.rule.ruleId}>{r.rule.ruleId} · {conditionNames[r.rule.kind]} · {severityNames[r.rule.severity]}</option>)}</select></label>
     <label>目标告警处理<select aria-label="策略复用目标告警" value={reuseTargetId} disabled={!canEdit} onChange={e=>{setReuseTargetId(e.target.value);setPlan(null);setReuseReview(null);setConfirmed(false);}}><option value="">新建独立目标规则，保留原规则</option>{snapshot.rules.filter(r=>editableTemplateAlarm(snapshot,r)).map(r=><option key={r.rule.ruleId} value={r.rule.ruleId}>明确替换 {r.rule.ruleId}</option>)}</select></label>
     <button type="button" disabled={!canEdit||!reuseRuleId} onClick={()=>previewReuse('alarm')}>预览复用这条告警</button>
     <div><b>来源历史策略</b><HistorySummary policy={reuseSource.point.historyPolicy}/></div>
     <button type="button" disabled={!canEdit||!reuseSource.point.historyPolicy} onClick={()=>previewReuse('history')}>预览复用历史策略</button>
     <button type="button" disabled={!canEdit} onClick={()=>{setReuseSource(null);setPlan(null);setReuseReview(null);setConfirmed(false);}}>取消策略复用</button>
    </>}
   </section>}
  </>}
  {form&&usable&&<div aria-label="策略编辑"><h5>{mode==='alarm'?'告警策略':'历史策略'}</h5>
   {mode==='alarm'?<><p>规则ID {form.ruleId}；同点其他规则保持原值。</p>
    <label>告警条件<select aria-label="模板告警条件" disabled={!canEdit} value={form.kind} onChange={e=>{setForm(chooseTemplateAlarmKind(form,e.target.value));setPlan(null);setConfirmed(false);}}><option value="">明确选择条件</option>{templateAlarmKinds(snapshot).map(kind=><option value={kind} key={kind}>{conditionNames[kind]}</option>)}</select></label>
    {form.kind==='booleanEquals'&&<label>触发原值<select aria-label="模板告警触发原值" disabled={!canEdit} value={String(form.booleanValue)} onChange={e=>patch('booleanValue',e.target.value===''?'':e.target.value==='true')}><option value="">核对模板极性</option><option value="true">true（1）</option><option value="false">false（0）</option></select></label>}
    {form.kind==='doublePointEquals'&&<label>双点状态<select disabled={!canEdit} value={form.doublePointValue} onChange={e=>patch('doublePointValue',e.target.value)}><option value="">明确选择状态</option><option value="off">off</option><option value="on">on</option></select></label>}
    <label>告警等级<select aria-label="模板告警等级" disabled={!canEdit} value={form.severity} onChange={e=>patch('severity',e.target.value)}><option value="">明确选择等级</option>{Object.entries(severityNames).map(([value,name])=><option key={value} value={value}>{name}</option>)}</select></label>
    <label>处置提示<textarea aria-label="模板告警处置提示" disabled={!canEdit} maxLength="1024" value={form.guidance} onChange={e=>patch('guidance',e.target.value)}/></label>
    {[...(numericKind(form.kind)?['threshold','hysteresis']:[]),'activationDelayMillis','recoveryDelayMillis'].map(key=><label key={key}>{label(key)}<input aria-label={label(key)} type="number" disabled={!canEdit} value={Number.isNaN(form[key])?'':form[key]} onChange={e=>patch(key,number(e.target.value))}/></label>)}
    <label><input type="checkbox" disabled={!canEdit} checked={enabled} onChange={e=>{setEnabled(e.target.checked);setPlan(null);setConfirmed(false);}}/>启用此告警规则</label>
   </>:<><label>历史配置<select aria-label="模板历史配置" disabled={!canEdit} value={historyAction} onChange={e=>{setHistoryAction(e.target.value);setPlan(null);setConfirmed(false);}}><option value="edit">配置或修改</option><option value="disable">明确移除历史策略</option></select></label>
    {historyAction==='edit'&&<><label><input type="checkbox" disabled={!canEdit} checked={form.onValueChange} onChange={e=>patch('onValueChange',e.target.checked)}/>值变化时记录</label><label><input type="checkbox" disabled={!canEdit} checked={form.onQualityChange} onChange={e=>patch('onQualityChange',e.target.checked)}/>品质变化时记录</label>
     <label>历史输入来源<select aria-label="历史输入来源" disabled={!canEdit} value={form.inputSource} onChange={e=>patch('inputSource',e.target.value)}><option value="realtime">实时增量</option><option value="events">持久事件</option></select></label>
     {[['periodicMillis','历史周期（毫秒）'],['maximumGapMillis','历史最长间隔（毫秒）'],['floatDeadband','历史浮点死区']].map(([key,name])=><label key={key}>{name}<input aria-label={name} type="number" disabled={!canEdit} value={form[key]} onChange={e=>patch(key,e.target.value)}/></label>)}
     <small>周期及最长间隔仅在新观测到达时判定；不会补造离线样本。整数样本保持精确比较。</small>
    </>}
   </>}
   <button type="button" disabled={!canEdit} onClick={preview}>预览本条策略变更</button>
   <button type="button" disabled={!canEdit} onClick={()=>{setForm(null);setPlan(null);setConfirmed(false);}}>取消策略编辑</button>
  </div>}
  {plan&&<section aria-label="策略固定预览"><h5>本条策略固定预览</h5><p>{plan.targetId} · 修订版本 {plan.revisionRowVersion}。预览有效120秒，重新读取或授权上下文变化后失效。</p>
   {reuseReview&&<div aria-label="策略复用来源证明"><p>复用来源：{reuseReview.origin.name} · {reuseReview.origin.templateId} v{reuseReview.origin.templateVersion} / {reuseReview.origin.roleId} · {reuseReview.origin.pointId} / {reuseReview.origin.policyId}</p>
    {plan.mode==='alarm'?<PolicySummary mode="alarm" value={reuseReview.origin.policy}/>:<HistorySummary policy={reuseReview.origin.policy}/>}
    {plan.mode==='alarm'&&plan.after.rule.kind==='booleanEquals'&&<p>有效原值：来源 {String(reuseReview.origin.sourceActiveValue)} → 目标 {String(reuseReview.origin.targetActiveValue)}。{reuseReview.origin.polarityChanged?'已按目标角色极性转换，请逐项确认。':'源与目标极性一致。'}</p>}
   </div>}
   <div className="pc-template-policy-diff"><div><b>原策略</b><PolicySummary mode={plan.mode} value={plan.before}/></div><div><b>候选策略</b><PolicySummary mode={plan.mode} value={plan.after}/></div></div>
   <details><summary>查看稳定身份与原始配置差异</summary><div className="pc-template-policy-diff"><pre>{JSON.stringify(plan.before,null,2)}</pre><pre>{JSON.stringify(plan.after,null,2)}</pre></div></details>
   <label><input type="checkbox" checked={confirmed} disabled={!canEdit} onChange={e=>setConfirmed(e.target.checked)}/>已核对来源、角色极性、参数及本次仅保存一条策略</label>
   <button type="button" disabled={!canEdit||!confirmed} onClick={()=>void save()}>确认保存本条策略草稿</button>
  </section>}
 </>}
 {message&&<p role="status">{message}</p>}
 </section>;
}
