import {ListPager,useListPage} from '../common/ListPager.jsx';
import {maximumAlarmRules} from './capacity.mjs';
import {CalculatedAlarmSourcePicker} from './CalculatedAlarmSourcePicker.jsx';
import {createCalculatedAlarmRule,calculatedKindsFromRule} from './calculated-source.mjs';
import {CrossPointInputs} from './CrossPointInputs.jsx';
import {NumericConditions} from './NumericConditions.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ArrowClockwise,Plus} from '@phosphor-icons/react';
import {IconButton} from '../../shared/ui/Tooltip.jsx';
import {createAlarmClient} from './client.mjs';
import {createRule,conditionNames,validateRule,numericKind,severityNames,severityLabel,sameAlarmRule,withSeverity,ruleSchemaVersion,withCompound,withInhibition,withCrossPoint,withTimingPolicy,alarmTimingPolicy,sameAlarmTimingPolicy,normalizeRuleVersion,validateRuleDependencies} from './model.mjs';
import './alarms.css';
import '../common/central-engineering-list.css';
import {alarmConditionSummary} from './summary.mjs';
import {alarmRuleName,alarmRuleObject,alarmRuleCondition,RuleDetails} from './rule-presentation.jsx';
import {resolveAlarmSource,createGuidedRule,chooseGuidedKind} from './source.mjs';
import {AlarmCoverage} from './AlarmCoverage.jsx';
export function AlarmEditor({context}) {
  const [page,setPage]=useState(null),[editing,setEditing]=useState(null),[stored,setStored]=useState(''),[enabled,setEnabled]=useState(true),[rowVersion,setRowVersion]=useState('0');
  const [busy,setBusy]=useState(false),[conflict,setConflict]=useState(false),[message,setMessage]=useState('');
  const [guided,setGuided]=useState(null),[confirmed,setConfirmed]=useState(false),[search,setSearch]=useState('');
  const central=context.business==='central';
  const inline=context.inline===true;
  const searchable=central||inline;
  const requestedRule=useRef(null);
  const publishedById=useMemo(()=>new Map((context.publishedRules?.rules||[]).map(item=>[item.rule.ruleId,item])),[context.publishedRules]);
  function publishedStatus(record){
    const published=publishedById.get(record.rule.ruleId);
    if(!published)return context.publishedRules?'待发布':'已发布状态待核对';
    if(published.enabled!==record.enabled || published.rule.schemaVersion!==record.rule.schemaVersion
        || published.rule.kind!==record.rule.kind || !sameAlarmRule({...published.rule,configRevision:record.rule.configRevision},record.rule))
      return '待发布';
    return '已发布';
  }
  const filteredRules=useMemo(()=>{
    const query=search.trim().toLocaleLowerCase();
    return (page?.rules||[]).filter(({rule})=>!searchable||!query||[rule.ruleId,rule.pointId,rule.nodeId,rule.channelId,
      conditionNames[rule.kind],inline&&alarmRuleName(rule,context.ruleLabels)].some(value=>String(value||'').toLocaleLowerCase().includes(query)));
  },[page,search,searchable,inline,context.ruleLabels]);
  const rulePage=useListPage(filteredRules,`${context.projectId}/${context.revisionId}/${search}`);
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null);callbacks.current=context;
  const client=useMemo(()=>createAlarmClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  const dirty=!!editing && JSON.stringify({rule:editing,enabled})!==stored;
  useEffect(()=>{callbacks.current.onPendingChange?.(dirty);},[dirty]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();callbacks.current.onPendingChange?.(false);},[]);
  useEffect(()=>{if(context.visible && context.projectId && context.revisionId && !dirty)void load();},[client,context.visible,context.refreshVersion]);
  useEffect(()=>{if(!dirty)return;const warn=e=>{e.preventDefault();e.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty]);
  function failure(error){if(error.status===401)callbacks.current.onSessionExpired?.();if(error.status===409)setConflict(true);setMessage(error.message || '读取失败，请重试。');}
  function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
  async function load(){
    const n=begin();setPage(null);setEditing(null);setGuided(null);
    try {
      const body=await client.draft(controller.current.signal);
      if(n!==serial.current)return;
      setPage(body);setConflict(false);setMessage('');
      const initial=callbacks.current.initialRuleId;
      if(initial && initial!==requestedRule.current){
        requestedRule.current=initial;
        const record=body.rules.find(item=>item.rule.ruleId===initial);
        if(record)installRule(record);
      }
    } catch(error){if(n===serial.current)failure(error);}
    finally{if(n===serial.current)setBusy(false);}
  }
  function installRule(record){
    setGuided(null);setConfirmed(false);
    const next=structuredClone(record.rule);
    setEditing(next);setEnabled(record.enabled);setRowVersion(record.rowVersion);
    setStored(JSON.stringify({rule:next,enabled:record.enabled}));setConflict(false);
  }
  function select(record){if(!busy && !dirty)installRule(record);}
  function create(){if(busy || dirty || !context.editable || !page)return;setGuided(null);setConfirmed(false);setEditing(withSeverity(createRule(context.projectId,context.revisionId),'warning'));setEnabled(true);setRowVersion('0');setStored('');setConflict(false);}
  async function createFromSlot(row,suggestedKind){
    if(busy||dirty||conflict||!context.editable||!page||page.rules.length>=maximumAlarmRules)return;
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
  function createFromCalculation(source){if(busy||dirty||conflict||!context.editable||!page)return;const rebind=editing?.sourceKind==='calculated'&&editing.pointId===source.pointId&&rowVersion!=='0';if(!rebind&&page.rules.length>=maximumAlarmRules)return;const rule=rebind?{...editing,definitionSha256:source.definitionSha256,dependencies:[...source.dependencies],...(!source.kinds.includes(editing.kind)?{kind:'',booleanValue:'',threshold:0,hysteresis:0}:{})}:createCalculatedAlarmRule(context,source,`alarm-${crypto.randomUUID()}`);setEditing(rule);setGuided(source);setConfirmed(false);setEnabled(false);if(!rebind){setRowVersion('0');setStored('');}setMessage('已锁定计算定义与传递依赖，请明确条件并确认；本次规则默认停用，保存与发布分开。');}
  function change(key,value){
    if(busy || !context.editable || conflict)return;setConfirmed(false);
    setEditing(rule=>normalizeRuleVersion((()=>{
      if(rule.sourceKind==='calculated'&&['inputs','inhibition','activationDelayMillis','recoveryDelayMillis','nodeId','bindingId','channelId'].includes(key))return rule;
      if(rule.sourceKind==='calculated'&&key==='kind'&&!calculatedKindsFromRule({...rule,kind:rule.kind||value}).includes(value))return rule;
      if(key==='timingPolicy')return withTimingPolicy(rule,value);
      if(key==='inputs'){const next=withCrossPoint(rule,value.map(ref=>({...ref,nodeId:page.rules.find(item=>item.rule.ruleId===ref.ruleId)?.rule.nodeId||rule.nodeId})));next.combination=rule.combination;return next;}
      if(key==='inhibition')return withInhibition(rule,page.rules.find(item=>item.rule.ruleId===value)?.rule);
      if(key==='severity')return withSeverity(rule,value);
      if(key!=='kind')return {...rule,[key]:value};
      if(value==='crossPoint')return withCrossPoint(rule,[]);
      if(value==='compound')return withCompound(rule,!!guided?.kinds.includes('integerHigh'));
      const base={...rule};delete base.conditions;delete base.combination;delete base.inputs;if(['heartbeatTimeout','nodeConnectionLost','channelConnectionLost'].includes(value))delete base.inhibition;
      if(['heartbeatTimeout','nodeConnectionLost','channelConnectionLost'].includes(value))return {...withSeverity(base,base.severity||'warning'),kind:value,schemaVersion:value==='channelConnectionLost'?9:value==='nodeConnectionLost'?6:4,threshold:0,hysteresis:0,activationDelayMillis:Math.max(100,base.activationDelayMillis||10000),recoveryDelayMillis:0};
      if(guided)return chooseGuidedKind(base,value);
      const next={...base,kind:value,...(!numericKind(value)?{threshold:0,hysteresis:0}:{})};
      next.schemaVersion=ruleSchemaVersion(next);return next;
    })()));
  }
  async function save(event){event.preventDefault();if(!context.editable || busy || conflict || !page)return;if(guided && (!confirmed || !guided.kinds.includes(editing.kind))){setMessage('请选择适用条件并确认来源与告警参数。');return;}const errors=[...validateRule(editing),...validateRuleDependencies(editing,page.rules)];if(errors.length){setMessage(errors[0]);return;}const n=begin();try{const body=await client.save(editing,enabled,rowVersion,page.revisionRowVersion,controller.current.signal);if(n!==serial.current)return;setEditing(body.record.rule);setEnabled(body.record.enabled);setRowVersion(body.record.rowVersion);setStored(JSON.stringify({rule:body.record.rule,enabled:body.record.enabled}));setPage(previous=>({...previous,revisionRowVersion:body.revisionRowVersion,rules:[...previous.rules.filter(record=>record.rule.ruleId!==body.record.rule.ruleId),body.record].sort((a,b)=>a.rule.ruleId.localeCompare(b.rule.ruleId))}));setMessage('告警草稿已保存，发布后生效。');callbacks.current.onChanged?.(context.revisionId);}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
  const disabled=busy || !context.editable || conflict;
  const inhibitionSources=editing?(page?.rules||[]).filter(item=>item.enabled&&item.rule.ruleId!==editing.ruleId&&item.rule.nodeId===editing.nodeId&&sameAlarmTimingPolicy(editing,item.rule)&&!item.rule.inhibition&&!['heartbeatTimeout','nodeConnectionLost','channelConnectionLost','crossPoint'].includes(item.rule.kind)):[];
  const text=(key,label,readOnly=false)=><label key={key}><span>{label}</span><input value={editing[key]} maxLength="64" required readOnly={readOnly} disabled={disabled} onChange={event=>change(key,event.target.value.trim())}/></label>;
  const number=(key,label)=><label key={key}><span>{label}</span><input type="number" value={editing[key]} min={key==='threshold'?undefined:0} max={key.includes('Delay')?86400000:undefined} step={key.includes('Delay')?1:'any'} required disabled={disabled} onChange={event=>change(key,event.target.value===''?'':Number(event.target.value))}/></label>;
  return <section className={`pc-alarm-panel pc-module-page${central?' pc-engineering-alarm':''}`} aria-label="告警规则草稿">
    <header className="pc-module-header pc-module-header--sticky">
      {!inline&&<h2>告警规则</h2>}
      <div className="pc-module-header-actions" role="group" aria-label="告警规则操作">
        {searchable&&<input type="search" className="pc-control pc-module-search" aria-label="搜索告警规则" placeholder="搜索规则或点位" value={search} onChange={event=>setSearch(event.target.value)}/>}
        <IconButton label="刷新规则" icon={<ArrowClockwise size={18} aria-hidden="true"/>} help={dirty?'请先保存或取消当前编辑':'刷新已保存的告警规则'} disabled={busy||dirty||!context.projectId||!context.revisionId} onClick={()=>void load()}/>
        <button className="pc-control pc-control--primary" type="button" disabled={busy||dirty||!page||!context.editable||page.rules.length>=maximumAlarmRules} onClick={create}><Plus size={16} aria-hidden="true"/>新建规则</button>
        {inline&&<button className="pc-control" type="button" disabled={!page||busy||dirty||conflict||!context.canPublish} onClick={context.onPublish}>发布配置</button>}
      </div>
    </header>
    <div className="pc-module-body pc-module-body--inset">
    {message&&<p role="status" className={conflict?'pc-alarm-error':''}>{message}</p>}
    {conflict&&<div><p>当前修改尚未保存。可保留页面内容供核对，或放弃修改后读取最新草稿。</p><button type="button" disabled={busy} onClick={()=>void load()}>放弃未保存修改并刷新</button></div>}
    <div className={`pc-alarm-table central-engineering-table${inline?' pc-alarm-rules-table pc-alarm-draft-table':''}`}><table>
      <thead><tr>{(inline?['监测对象','触发条件','告警等级','草稿状态','发布状态','操作']:['规则','点位 / 节点','条件','状态','操作']).map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody>{rulePage.rows.map(record=>{
        const {rule}=record;
        const timing=rule.timingPolicy==='observationMonoV1'?'节点原始观测计时':'原计时策略';
        const inhibition=rule.inhibition&&<small>条件抑制：{rule.inhibition.ruleId} / {rule.inhibition.pointId}</small>;
        return <tr key={rule.ruleId}>
          {inline?<>
            <td><strong>{alarmRuleObject(rule,context.ruleLabels)}</strong><RuleDetails rule={rule}><small>{timing}</small>{inhibition}</RuleDetails></td>
            <td>{alarmRuleCondition(rule,context.ruleLabels)}</td>
            <td><span className="pc-alarm-severity" data-level={rule.severity}>{severityLabel(rule)}</span></td>
          </>:<>
            <td>{rule.ruleId}<small>{rule.ruleVersion}</small></td>
            <td>{rule.pointId}<small>{rule.sourceKind==='calculated'?'中心计算':rule.nodeId}</small></td>
            <td>{severityLabel(rule)} · {conditionNames[rule.kind]}<small>{timing} · {alarmConditionSummary(rule)}</small>{inhibition}<small className="pc-alarm-guidance">{rule.guidance}</small></td>
          </>}
          <td>{record.enabled?'启用':'停用'}</td>
          {inline&&<td>{publishedStatus(record)}</td>}
          <td><button type="button" disabled={busy||dirty} onClick={()=>select(record)}>查看 / 编辑</button></td>
        </tr>;
      })}</tbody>
    </table>{searchable&&page&&!filteredRules.length&&<p className="central-engineering-empty">{page.rules.length?'没有匹配的规则':'暂无告警规则'}</p>}</div>
    <ListPager value={rulePage} label="告警规则分页" disabled={busy||dirty}/>
    <details className="central-engineering-extra"><summary>设备告警覆盖与计算规则</summary><CalculatedAlarmSourcePicker context={context} version={page?.revisionRowVersion} locked={busy||dirty||conflict||!context.editable||!page||page.rules.length>=maximumAlarmRules} onSelect={createFromCalculation} onError={failure} currentPointId={editing?.sourceKind==='calculated'?editing.pointId:''}/><AlarmCoverage context={context} revisionRowVersion={page?.revisionRowVersion} locked={busy||dirty||conflict} onSelect={select} onCreate={createFromSlot} canCreate={context.editable&&!!page&&page.rules.length<maximumAlarmRules}/></details>
    {editing && <form className="pc-alarm-editor" onSubmit={save}><h3>{rowVersion==='0'?'新建规则':'编辑规则'}</h3><div className="pc-alarm-fields">{text('ruleId','规则 ID',rowVersion!=='0')}{text('ruleVersion','规则版本')}{editing.sourceKind!=='calculated'&&<label><span>计时策略</span><select aria-label="告警计时策略" value={alarmTimingPolicy(editing)} disabled={disabled} onChange={event=>change('timingPolicy',event.target.value)}><option value="centerSteadyV1" disabled={editing.timingPolicy==='observationMonoV1'&&editing.kind==='crossPoint'&&!!(editing.activationDelayMillis||editing.recoveryDelayMillis)}>原策略（中心运行计时）</option><option value="observationMonoV1">节点原始观测单调计时</option></select></label>}<label><span>告警等级</span><select value={editing.severity||''} disabled={disabled} onChange={event=>change('severity',event.target.value)}><option value="" disabled={editing.sourceKind==='calculated'||editing.timingPolicy==='observationMonoV1'||!!editing.inhibition||['heartbeatTimeout','compound','nodeConnectionLost','crossPoint'].includes(editing.kind)}>未分级（清除处置提示）</option>{Object.entries(severityNames).map(([value,label])=><option key={value} value={value}>{label}</option>)}</select></label><label><span>处置提示（纯文本，最多 1024 字符）</span><textarea value={editing.guidance||''} maxLength={1024} disabled={disabled||!editing.severity} onChange={event=>change('guidance',event.target.value)}/></label>{text('pointId',editing.kind==='crossPoint'?'查询锚点 ID':'逻辑点 ID',!!guided||editing.sourceKind==='calculated'||editing.kind==='crossPoint')}{editing.sourceKind!=='calculated'&&<>{text('nodeId','负责节点 ID',!!guided||editing.kind==='crossPoint'&&!!editing.inputs.length)}{text('channelId','采集通道 ID',!!guided||editing.kind==='crossPoint')}{text('bindingId','输入绑定 ID',!!guided||editing.kind==='crossPoint')}</>}<label><span>条件</span><select value={editing.kind} disabled={disabled} onChange={event=>change('kind',event.target.value)}>{guided && <option value="">请选择条件</option>}{Object.entries(conditionNames).filter(([kind])=>guided?guided.kinds.includes(kind):editing.sourceKind==='calculated'?calculatedKindsFromRule(editing).includes(kind):true).map(([value,label])=><option key={value} value={value}>{label}</option>)}</select></label>{editing.kind==='booleanEquals' && <label><span>告警状态</span><select value={String(editing.booleanValue)} disabled={disabled} onChange={event=>change('booleanValue',event.target.value===''?'':event.target.value==='true')}>{guided && <option value="">请选择告警状态</option>}<option value="true">合 / 真</option><option value="false">分 / 假</option></select></label>}{editing.kind==='doublePointEquals' && <label><span>告警双点状态</span><select value={editing.doublePointValue} disabled={disabled} onChange={event=>change('doublePointValue',event.target.value)}>{guided && <option value="">请选择告警状态</option>}<option value="on">合</option><option value="off">分</option></select></label>}{numericKind(editing.kind) && <>{number('threshold','阈值')}{number('hysteresis','恢复回差')}</>}{editing.sourceKind!=='calculated'&&(editing.kind!=='crossPoint'||editing.timingPolicy==='observationMonoV1')&&number('activationDelayMillis',editing.kind==='heartbeatTimeout'?'心跳超时（毫秒）':'激活延时（毫秒）')}{editing.sourceKind!=='calculated'&&!['heartbeatTimeout','nodeConnectionLost','channelConnectionLost'].includes(editing.kind)&&(editing.kind!=='crossPoint'||editing.timingPolicy==='observationMonoV1') && number('recoveryDelayMillis','恢复延时（毫秒）')}{editing.sourceKind!=='calculated'&&!['heartbeatTimeout','nodeConnectionLost','channelConnectionLost','crossPoint'].includes(editing.kind)&&<label className="pc-alarm-inhibition"><span>自动抑制条件规则</span><select aria-label="自动抑制条件规则" value={editing.inhibition?.ruleId||''} disabled={disabled} onChange={event=>change('inhibition',event.target.value)}><option value="">不配置</option>{editing.inhibition&&!inhibitionSources.some(item=>item.rule.ruleId===editing.inhibition.ruleId)&&<option value={editing.inhibition.ruleId}>{editing.inhibition.ruleId}（来源待核对）</option>}{inhibitionSources.map(item=><option key={item.rule.ruleId} value={item.rule.ruleId}>{item.rule.ruleId} / {item.rule.pointId}</option>)}</select><small>条件活动时抑制提醒和本规则告警触发的自动动作；缺失、坏质量或延时待决时阻断。判定、历史与确认继续保留，解除不补发旧动作。</small></label>}<label className="pc-alarm-check"><input type="checkbox" checked={enabled} disabled={disabled} onChange={event=>{setEnabled(event.target.checked);setConfirmed(false);}}/><span>启用规则</span></label></div>{editing.timingPolicy==='observationMonoV1'&&<p className="pc-alarm-muted">显式使用节点原始观测的单调时间；缺少完整同代次观测、边界或原检查点时保持不确定。组合与抑制依赖须同节点、同策略。保存只改变草稿，不重放通知或动作。</p>}{editing.kind==='heartbeatTimeout' && <p className="pc-alarm-muted">仅绑定已确认会周期上送的专用单点心跳，超时时间应大于上送周期。普通变位遥信不能使用；首次实时心跳前、失联或坏品质时仅显示不确定。</p>}{editing.kind==='channelConnectionLost'&&<p className="pc-alarm-muted">监视该采集通道的可信周期观测。同一会话、通道代次内先就绪再明确断开才启动延时；管理停止、证据过期或节点失联均转未知并取消计时。已有发生和确认保留，仅新鲜运行就绪观测可恢复；不触发设备动作，也不保证捕获采样间的短暂断开。</p>}{editing.kind==='nodeConnectionLost'&&editing.timingPolicy==='observationMonoV1'&&<p className="pc-alarm-muted">中心认证连接状态没有节点侧原始观测证据时，此规则保持不确定；不补造中心停机或离线故障。</p>}{editing.kind==='nodeConnectionLost'&&editing.timingPolicy!=='observationMonoV1' && <p className="pc-alarm-muted">监视负责节点的认证连接，点位仅用于授权范围。仅本进程已连接后的传输中断、会话超时或校验拒绝启动延时；管理切换、首次未连接与重启缺口不推算故障。新认证连接可恢复，确认独立保存；不触发设备动作。</p>}{editing.kind==='crossPoint'&&<CrossPointInputs rule={editing} records={page.rules} disabled={disabled} onChange={change}/>} {editing.kind==='compound' && <NumericConditions rule={editing} disabled={disabled} typeLocked={!!guided} onChange={change}/>}{editing.sourceKind!=='calculated'&&<p className="pc-alarm-muted">输入绑定由服务端核验。MMS须先保存当前版本的高级工件，再按其中的点位、节点、通道和绑定ID填写；支持单点、浮点、整数和品质条件，不支持心跳。规则保存后须重新校验保存高级工件，再发布生效。</p>}<>{guided && <div><p>来源：{guided.label}。{guided.calculated?'固定计算定义，传递依赖 '+guided.dependencies.length+' 点；无采集绑定与延时。':'此辅助入口使用 IEC 104。'}{guided.kinds.includes('integerHigh')?'整数样本保留精度；阈值使用双精度数值，超大整数阈值不保证逐整数精度。':''}</p><label><input type="checkbox" checked={confirmed} disabled={disabled} onChange={event=>setConfirmed(event.target.checked)}/>我已核对来源、固定定义或绑定、告警等级、处置提示、告警状态或阈值与回差</label></div>}</>{editing.sourceKind==='calculated'&&<p>计算定义摘要：<code>{editing.definitionSha256}</code> · 依赖：{editing.dependencies.join('、')}。定义变化须重新选择并核验，不自动更新。</p>}<div className="pc-alarm-actions"><button disabled={disabled || !dirty || !!guided && !confirmed} type="submit">保存草稿</button><button disabled={busy} type="button" onClick={()=>{setEditing(null);setGuided(null);setConflict(false);}}>取消编辑</button></div></form>}
    </div>
  </section>;
}
