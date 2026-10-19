import {NumericConditions} from './NumericConditions.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createAlarmClient} from './client.mjs';
import {createRule,conditionNames,validateRule,numericKind,severityNames,severityLabel,withSeverity,ruleSchemaVersion,withCompound} from './model.mjs';
import './alarms.css';
import {alarmConditionSummary} from './summary.mjs';
import {resolveAlarmSource,createGuidedRule,chooseGuidedKind} from './source.mjs';
import {AlarmCoverage} from './AlarmCoverage.jsx';
export function AlarmEditor({context}) {
  const [page,setPage]=useState(null),[editing,setEditing]=useState(null),[stored,setStored]=useState(''),[enabled,setEnabled]=useState(true),[rowVersion,setRowVersion]=useState('0');
  const [busy,setBusy]=useState(false),[conflict,setConflict]=useState(false),[message,setMessage]=useState('选择工程草稿后配置告警。');
  const [guided,setGuided]=useState(null),[confirmed,setConfirmed]=useState(false);
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null);callbacks.current=context;
  const client=useMemo(()=>createAlarmClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  const dirty=!!editing && JSON.stringify({rule:editing,enabled})!==stored;
  useEffect(()=>{callbacks.current.onPendingChange?.(dirty);},[dirty]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();callbacks.current.onPendingChange?.(false);},[]);
  useEffect(()=>{if(context.visible && context.projectId && context.revisionId && !dirty)void load();},[client,context.visible,context.refreshVersion]);
  useEffect(()=>{if(!dirty)return;const warn=e=>{e.preventDefault();e.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty]);
  function failure(error){if(error.status===401)callbacks.current.onSessionExpired?.();if(error.status===409)setConflict(true);setMessage(error.message || '读取失败，请重试。');}
  function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
  async function load(){const n=begin();setPage(null);setEditing(null);setGuided(null);try{const body=await client.draft(controller.current.signal);if(n!==serial.current)return;setPage(body);setEditing(null);setConflict(false);setMessage('规则保存只改变工程草稿，通过检查与发布后生效。');}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
  function select(record){if(busy || dirty)return;setGuided(null);setConfirmed(false);const next=structuredClone(record.rule);setEditing(next);setEnabled(record.enabled);setRowVersion(record.rowVersion);setStored(JSON.stringify({rule:next,enabled:record.enabled}));setConflict(false);}
  function create(){if(busy || dirty || !context.editable || !page)return;setGuided(null);setConfirmed(false);setEditing(withSeverity(createRule(context.projectId,context.revisionId),'warning'));setEnabled(true);setRowVersion('0');setStored('');setConflict(false);}
  async function createFromSlot(row,suggestedKind){
    if(busy||dirty||conflict||!context.editable||!page||page.rules.length>=256)return;
    const n=begin(),requestController=controller.current,signal=requestController.signal;
    const timer=setTimeout(()=>requestController.abort(),30000);
    setMessage('正在核对设备槽位、点位和采集通道…');
    try{const source=await resolveAlarmSource(context,row,page.revisionRowVersion,signal);if(n!==serial.current || !callbacks.current.visible || !callbacks.current.editable)return;
      if(suggestedKind==='analogHigh' && source.kinds.includes('integerHigh'))suggestedKind='integerHigh';
      if(suggestedKind==='analogLow' && source.kinds.includes('integerLow'))suggestedKind='integerLow';
      if(suggestedKind && !source.kinds.includes(suggestedKind)){setMessage('当前来源不支持此建议条件，请核对点类型。');return;}
      const next=withSeverity(createGuidedRule(context,source,`alarm-${crypto.randomUUID()}`),'warning');
      setEditing(suggestedKind==='compound'?withCompound(next,source.kinds.includes('integerHigh')):suggestedKind?chooseGuidedKind(next,suggestedKind):next);setGuided(source);setConfirmed(false);setEnabled(true);setRowVersion('0');setStored('');
      setMessage('来源已带入，请选择告警条件并核对参数；保存只修改草稿。');
    }catch(error){if(n===serial.current)failure(error);}finally{clearTimeout(timer);if(n===serial.current)setBusy(false);}
  }
  function change(key,value){
    if(busy || !context.editable || conflict)return;setConfirmed(false);
    setEditing(rule=>{
      if(key==='severity')return withSeverity(rule,value);
      if(key!=='kind')return {...rule,[key]:value};
      if(value==='compound')return withCompound(rule,!!guided?.kinds.includes('integerHigh'));
      const base={...rule};delete base.conditions;delete base.combination;
      if(value==='heartbeatTimeout')return {...withSeverity(base,base.severity||'warning'),kind:value,schemaVersion:4,threshold:0,hysteresis:0,activationDelayMillis:Math.max(100,base.activationDelayMillis||10000),recoveryDelayMillis:0};
      if(guided)return chooseGuidedKind(base,value);
      const next={...base,kind:value,...(!numericKind(value)?{threshold:0,hysteresis:0}:{})};
      next.schemaVersion=ruleSchemaVersion(next);return next;
    });
  }
  async function save(event){event.preventDefault();if(!context.editable || busy || conflict || !page)return;if(guided && (!confirmed || !guided.kinds.includes(editing.kind))){setMessage('请选择适用条件并确认来源与告警参数。');return;}const errors=validateRule(editing);if(errors.length){setMessage(errors[0]);return;}const n=begin();try{const body=await client.save(editing,enabled,rowVersion,page.revisionRowVersion,controller.current.signal);if(n!==serial.current)return;setEditing(body.record.rule);setEnabled(body.record.enabled);setRowVersion(body.record.rowVersion);setStored(JSON.stringify({rule:body.record.rule,enabled:body.record.enabled}));setPage(previous=>({...previous,revisionRowVersion:body.revisionRowVersion,rules:[...previous.rules.filter(record=>record.rule.ruleId!==body.record.rule.ruleId),body.record].sort((a,b)=>a.rule.ruleId.localeCompare(b.rule.ruleId))}));setMessage('告警草稿已保存，发布后生效。');callbacks.current.onChanged?.(context.revisionId);}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
  const disabled=busy || !context.editable || conflict;
  const text=(key,label,readOnly=false)=><label key={key}><span>{label}</span><input value={editing[key]} maxLength="64" required readOnly={readOnly} disabled={disabled} onChange={event=>change(key,event.target.value.trim())}/></label>;
  const number=(key,label)=><label key={key}><span>{label}</span><input type="number" value={editing[key]} min={key==='threshold'?undefined:0} max={key.includes('Delay')?86400000:undefined} step={key.includes('Delay')?1:'any'} required disabled={disabled} onChange={event=>change(key,event.target.value===''?'':Number(event.target.value))}/></label>;
  return <section className="pc-alarm-panel" aria-label="告警规则草稿"><div className="pc-alarm-heading"><div><h2>告警规则</h2><p>由服务端判定；激活、恢复与人工确认分别留存。</p></div><div><button type="button" disabled={busy || dirty || !context.projectId || !context.revisionId} onClick={()=>void load()}>刷新规则</button><button type="button" disabled={busy || dirty || !page || !context.editable || page.rules.length>=256} onClick={create}>新建规则</button></div></div>
    <p role="status" className={conflict?'pc-alarm-error':''}>{message}</p>{conflict && <div><p>当前修改尚未保存。可保留页面内容供核对，或放弃修改后读取最新草稿。</p><button type="button" disabled={busy} onClick={()=>void load()}>放弃未保存修改并刷新</button></div>}{page && <p className="pc-alarm-muted">草稿 {page.revisionId} · 修订版本 {page.revisionRowVersion} · {page.rules.length} 条获授权规则</p>}
    <AlarmCoverage context={context} revisionRowVersion={page?.revisionRowVersion} locked={busy || dirty || conflict} onSelect={select} onCreate={createFromSlot} canCreate={context.editable && !!page && page.rules.length<256}/>
    <div className="pc-alarm-table"><table><thead><tr>{['规则','点位 / 节点','条件','配置','操作'].map(label=><th key={label}>{label}</th>)}</tr></thead><tbody>{page?.rules.map(record=><tr key={record.rule.ruleId}><td>{record.rule.ruleId}<small>{record.rule.ruleVersion}</small></td><td>{record.rule.pointId}<small>{record.rule.nodeId}</small></td><td>{severityLabel(record.rule)} · {conditionNames[record.rule.kind]}<small>{alarmConditionSummary(record.rule)}</small><small className="pc-alarm-guidance">{record.rule.guidance}</small></td><td>{record.enabled?'启用':'停用'}</td><td><button type="button" disabled={busy || dirty} onClick={()=>select(record)}>查看 / 编辑</button></td></tr>)}</tbody></table></div>
    {editing && <form className="pc-alarm-editor" onSubmit={save}><h3>{rowVersion==='0'?'新建规则':'编辑规则'}</h3><div className="pc-alarm-fields">{text('ruleId','规则 ID',rowVersion!=='0')}{text('ruleVersion','规则版本')}<label><span>告警等级</span><select value={editing.severity||''} disabled={disabled} onChange={event=>change('severity',event.target.value)}><option value="" disabled={['heartbeatTimeout','compound'].includes(editing.kind)}>未分级（清除处置提示）</option>{Object.entries(severityNames).map(([value,label])=><option key={value} value={value}>{label}</option>)}</select></label><label><span>处置提示（纯文本，最多 1024 字符）</span><textarea value={editing.guidance||''} maxLength={1024} disabled={disabled||!editing.severity} onChange={event=>change('guidance',event.target.value)}/></label>{text('pointId','逻辑点 ID',!!guided)}{text('nodeId','负责节点 ID',!!guided)}{text('channelId','采集通道 ID',!!guided)}{text('bindingId','输入绑定 ID',!!guided)}<label><span>条件</span><select value={editing.kind} disabled={disabled} onChange={event=>change('kind',event.target.value)}>{guided && <option value="">请选择条件</option>}{Object.entries(conditionNames).filter(([kind])=>!guided || guided.kinds.includes(kind)).map(([value,label])=><option key={value} value={value}>{label}</option>)}</select></label>{editing.kind==='booleanEquals' && <label><span>告警状态</span><select value={String(editing.booleanValue)} disabled={disabled} onChange={event=>change('booleanValue',event.target.value===''?'':event.target.value==='true')}>{guided && <option value="">请选择告警状态</option>}<option value="true">合 / 真</option><option value="false">分 / 假</option></select></label>}{editing.kind==='doublePointEquals' && <label><span>告警双点状态</span><select value={editing.doublePointValue} disabled={disabled} onChange={event=>change('doublePointValue',event.target.value)}>{guided && <option value="">请选择告警状态</option>}<option value="on">合</option><option value="off">分</option></select></label>}{numericKind(editing.kind) && <>{number('threshold','阈值')}{number('hysteresis','恢复回差')}</>}{number('activationDelayMillis',editing.kind==='heartbeatTimeout'?'心跳超时（毫秒）':'激活延时（毫秒）')}{editing.kind!=='heartbeatTimeout' && number('recoveryDelayMillis','恢复延时（毫秒）')}<label className="pc-alarm-check"><input type="checkbox" checked={enabled} disabled={disabled} onChange={event=>{setEnabled(event.target.checked);setConfirmed(false);}}/><span>启用规则</span></label></div>{editing.kind==='heartbeatTimeout' && <p className="pc-alarm-muted">仅绑定已确认会周期上送的专用单点心跳，超时时间应大于上送周期。普通变位遥信不能使用；首次实时心跳前、失联或坏品质时仅显示不确定。</p>}{editing.kind==='compound' && <NumericConditions rule={editing} disabled={disabled} typeLocked={!!guided} onChange={change}/>}<p className="pc-alarm-muted">输入绑定由服务端核验。MMS须先保存当前版本的高级工件，再按其中的点位、节点、通道和绑定ID填写；支持单点、浮点和品质条件，不支持心跳。规则保存后须重新校验保存高级工件，再发布生效。</p><>{guided && <div><p>来源：{guided.label}。此辅助入口仅支持 IEC 104。整数样本保留精度；阈值使用双精度数值，超大整数阈值不保证逐整数精度。</p><label><input type="checkbox" checked={confirmed} disabled={disabled} onChange={event=>setConfirmed(event.target.checked)}/>我已核对采集来源、告警等级、处置提示、告警状态或阈值、回差及延时</label></div>}</><div className="pc-alarm-actions"><button disabled={disabled || !dirty || !!guided && !confirmed} type="submit">保存草稿</button><button disabled={busy} type="button" onClick={()=>{setEditing(null);setGuided(null);setConflict(false);}}>取消编辑</button></div></form>}
  </section>;
}
