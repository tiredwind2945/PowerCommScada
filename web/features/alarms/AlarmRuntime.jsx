import {ListPager,useListPage} from '../common/ListPager.jsx';
import {alarmLocationReference} from './location-reference.mjs';
import {AlarmEditor} from './AlarmEditor.jsx';
import {ObservationMonoEvidence} from './ObservationMonoEvidence.jsx';
import {CalculatedAlarmEvidence} from './CalculatedAlarmEvidence.jsx';
import {ObservationRecoveryPanel} from './ObservationRecoveryPanel.jsx';
import {channelStateNames} from './channel-evidence.mjs';
import {ChannelStateEvidence} from './ChannelStateEvidence.jsx';
import {inhibitionLabel} from './model.mjs';
import {nodeConnectionLabel} from './node-connection.mjs';
import {prepareMaintenance,maintainSequentially,maintenanceReleaseCandidates,maximumMaintenanceRules} from './batch-maintenance.mjs';
import {acknowledgementCandidates,prepareAcknowledgements,acknowledgeSequentially,maximumAcknowledgements} from './batch-acknowledgement.mjs';
import {alarmConditionSummary} from './summary.mjs';
import {alarmOccurrenceName,alarmRuleName,alarmRuleObject,alarmRuleCondition,alarmRuleHealth,RuleDetails,usePublishedRuleLabels} from './rule-presentation.jsx';
import {createCurrentReminder} from './reminder.mjs';
import React,{useEffect,useLayoutEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {MagnifyingGlass,ArrowClockwise,Bell,BellSlash,CaretDown,ClockCounterClockwise,PauseCircle,Wrench} from '@phosphor-icons/react';
import {Tooltip,IconButton} from '../../shared/ui/Tooltip.jsx';
import {createAlarmClient} from './client.mjs';
import {createDataClient} from '../data/client.mjs';
import {severityNames,severityLabel,recoveryLabel,anchorInputNames,replayConditionNames,replayComparisonNames,checkpointReplayGapNames,compatibleReplayAnchors,validId,conditionNames,filterCurrentAlarmStates,normalizeAlarmHistoryQuery} from './model.mjs';
import './alarms.css';

const time=value=>{
  if(!value || typeof value.seconds!=='string')return '未提供';
  const date=new Date(Number(value.seconds)*1000);
  const text=Number.isNaN(date.getTime())?value.seconds:date.toISOString().slice(0,19);
  return `${text}.${String(value.nanos||0).padStart(9,'0')}Z${value.trust==='untrusted'?'（不可信）':''}`;
};
const pointValue=value=>!value?'—':value.kind==='decimal'?`${value.coefficient} × 10^-${value.scale}`:value.kind==='enumeration'?value.code:String(value.value);
const quality=value=>!value?'—':`${value.validity} / ${value.freshness}${value.test?' / 测试':''}${value.substituted?' / 替代':''}${value.raw?` / ${value.raw.protocol}:${value.raw.bits}`:''}`;
const ruleCondition=rule=>['compound','crossPoint'].includes(rule.kind)?alarmConditionSummary(rule):rule.kind==='heartbeatTimeout'?`专用心跳点 ${rule.activationDelayMillis} ms 无输入超时；新心跳恢复`:`${conditionNames[rule.kind]}${rule.kind==='booleanEquals'?` = ${rule.booleanValue}`:rule.kind==='doublePointEquals'?` = ${rule.doublePointValue}`:['analogHigh','integerHigh'].includes(rule.kind)?` ≥ ${rule.threshold}`:['analogLow','integerLow'].includes(rule.kind)?` ≤ ${rule.threshold}`:''} · 回差 ${rule.hysteresis} · 激活延时 ${rule.activationDelayMillis} ms · 恢复延时 ${rule.recoveryDelayMillis} ms`;
const summaryLabel=state=>state?`${state.active?'活动':state.occurrenceId?'已恢复':'正常'} · ${state.occurrenceId?state.acknowledged?'已确认':'未确认':'无待确认记录'}${state.indeterminate?' · 判定不确定':''}`:'无法建立隔离候选';
const pendingLabel=state=>state?.pendingActive===null || !state?'无待定计时':`${state.pendingActive?'待激活':'待恢复'} · 起始时间 ${time(state.pendingSince)}`;
const utcInput=value=>new Date(value).toISOString().slice(0,23);
function inputInstant(value){
  if(typeof value!=='string' || !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}(?::\d{2}(?:\.\d{1,3})?)?$/.test(value))return null;
  const milliseconds=Date.parse(`${value}Z`);if(!Number.isFinite(milliseconds))return null;
  const seconds=Math.floor(milliseconds/1000);return {seconds:String(seconds),nanos:(milliseconds-seconds*1000)*1000000};
}
function CheckpointEvidence({checkpoint}) {
  if(!checkpoint)return <p>原边界无规则状态检查点</p>;
  const state=checkpoint.state;
  return <><p>{summaryLabel(state)}</p><small>发生 {state.occurrenceId || '—'}</small><small>确认 {state.acknowledgedBy || '—'} / {state.acknowledgementId || '—'} · {time(state.acknowledgedTime)}</small><small>{pendingLabel(state)}</small><small>同步后基线 · 冻结时同步 · {time(checkpoint.capturedTime)}</small><small>{checkpoint.checkpointId}</small><small>原来源 {state.identity.nodeId} / {state.identity.instanceId} / {state.identity.streamId} · 代次 {state.lastPoint.sourceGeneration}</small></>;
}

function CompositeEvidence({evidence}){
 if(!evidence)return null;
 return <details className="pc-alarm-composite-evidence"><summary>查看 {evidence.inputs.length} 项组合证据</summary><p>实际触发来源：{evidence.triggerRuleId}。首项真实点作为查询锚点；各项保留各自的观测时间和质量。</p><ul>{evidence.inputs.map(({rule,state})=><li key={rule.ruleId}><b>{rule.ruleId} / {rule.pointId}</b><small>{alarmConditionSummary(rule)}</small><small>{state.indeterminate||!state.synchronized?'证据不确定 / 待同步':state.pendingActive!==null?'证据仍在延时判定':state.active?'当时条件成立':'当时条件不成立'} · 原值 {pointValue(state.lastPoint?.value)} ({state.lastPoint?.value?.kind})</small><small>品质 {quality(state.lastPoint?.quality)}</small><small>源时间 {time(state.lastPoint?.sourceTime)} · 接收 {time(state.lastPoint?.receivedTime)}</small><small>来源 {state.identity?.nodeId} / {state.identity?.instanceId} / {state.identity?.streamId} · 序号 {state.lastSequence} · 代次 {state.lastPoint?.sourceGeneration}</small></li>)}</ul></details>;
}
function ConnectionProof({evidence}){
 if(!evidence?.channel)return null;const e=evidence.channel,c=e.channel;
 return <details><summary>原通道告警证据：{channelStateNames[c.state]}</summary><small>通道 {c.channelId} · 代次 {c.generation} · 序号 {e.sequence}</small><small>原采样 {time(e.sampledTime)} · 连续阶段中心起点 {time(evidence.observedTime)}</small><small>来源 {e.nodeId} / {e.instanceId} · 会话 {e.sessionEpoch} · 修订 {e.configRevision}</small></details>;
}
const connectionText=e=>e.channel?channelStateNames[e.channel.channel.state]:e.connected?'节点重新连接':'节点连接中断';
const transitionReceived=transition=>transition.calculationEvidence?.calculatedAt||(transition.composite?transition.composite.inputs.find(input=>input.rule.ruleId===transition.composite.triggerRuleId)?.state.lastPoint?.receivedTime:transition.connection?.observedTime||transition.point?.receivedTime);
const transitionLabels={activated:'发生',recovered:'恢复',acknowledged:'确认'};
function TransitionTable({rows,labels}){
  return <div className="pc-alarm-table pc-alarm-transition-table" tabIndex={0} role="region" aria-label="告警转换记录"><table>
    <thead><tr>{['告警','等级','事件','处理时间（UTC）'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
    <tbody>{rows.map(({rule,transition,ordinal})=><tr key={transition.transitionId} data-transition-id={transition.transitionId}>
      <td><strong>{alarmOccurrenceName(rule,labels)}</strong><RuleDetails rule={rule}>
        <small>发生实例 {transition.occurrenceId} · 序号 {ordinal} · 修订 {transition.configRevision}</small>
        <small>{transition.connection?connectionText(transition.connection):`值 ${pointValue(transition.calculationEvidence?.value??transition.point?.value)}`} · 质量 {quality(transition.calculationEvidence?.quality??transition.point?.quality)}</small>
        <small>源时间 {time(transition.point?.sourceTime)} · 接收 / 中心观测 {time(transitionReceived(transition))}</small>
        <small>输入 {transition.inputId||'—'} · 序号 {transition.sequence}</small>
        <small>来源 {transition.sourceKind==='calculated'?'中心计算':[transition.identity?.nodeId,transition.identity?.instanceId,transition.identity?.streamId].filter(Boolean).join(' / ')||'—'}</small>
        <small>处理时间 {time(transition.processedTime)}</small>
        <CalculatedAlarmEvidence evidence={transition.calculationEvidence}/>
        <ObservationMonoEvidence evidence={transition.observationEvidence}/>
        <ConnectionProof evidence={transition.connection}/>
        <CompositeEvidence evidence={transition.composite}/>
      </RuleDetails></td>
      <td><span className="pc-alarm-severity" data-level={rule.severity}>{severityLabel(rule)}</span></td>
      <td>{transitionLabels[transition.kind]}{transition.operatorId&&<small>{transition.operatorId}</small>}</td>
      <td>{time(transition.processedTime).slice(0,19).replace('T',' ')}</td>
    </tr>)}</tbody>
  </table></div>;
}
function AlarmSourceEvidence({record}){
  const {state}=record;
  if(!state)return null;
  const inhibition=inhibitionLabel(record);
  return <>
    {state.coverageEvidence&&<small>输入不可判定</small>}
    {inhibition&&<small>{inhibition}</small>}
    {state.shelving&&<small>{state.shelving.scope==='rule'?'规则检修':'发生搁置'} · {state.shelving.operatorId} · {state.shelving.reason} · 期限 {time(state.shelving.until)}</small>}
    <small>{nodeConnectionLabel(record.nodeConnection)}</small>
    {record.nodeConnection?.observedTime&&<small>中心观测 {time(record.nodeConnection.observedTime)}</small>}
    <ChannelStateEvidence value={record.channelState} time={time}/>
    {state.connection&&<small>{connectionText(state.connection)} · 中心观测 {time(state.connection.observedTime)}</small>}
    <ConnectionProof evidence={state.connection}/>
    <CalculatedAlarmEvidence evidence={state.calculationEvidence}/>
    <ObservationMonoEvidence evidence={state.observationEvidence}/>
    <CompositeEvidence evidence={state.composite}/>
  </>;
}
const initialFilters = {activity:'all',confirmation:'all',certainty:'all'};
const currentAlarmView = 'alarm-current-view';
const ruleStatusView = 'alarm-rule-status-view';
const historyView = 'alarm-history-view';
const alarmViews = [[currentAlarmView,'当前告警',Bell],[historyView,'历史与恢复',ClockCounterClockwise],[ruleStatusView,'规则',Wrench]];
const alarmTools = [
  ['alarm-history-root','告警历史'],
  ['alarm-recovery-root','隔离历史重建'],
  ['alarm-anchor-root','恢复边界'],
  ['alarm-observation-root','观测恢复核对'],
];
function AlarmTabs({items,value,onChange,label,className}) {
  return <div className={className} role="tablist" aria-label={label}>
    {items.map(([id,text,Icon],index)=><button key={id} type="button" role="tab" className="pc-tab" id={`${id}-tab`}
      aria-controls={id} aria-selected={value===id} tabIndex={value===id?0:-1}
      onClick={()=>onChange(id)} onKeyDown={event=>{
        const last=items.length-1;
        const next={ArrowLeft:index===0?last:index-1,ArrowRight:index===last?0:index+1,Home:0,End:last}[event.key];
        if(!Number.isInteger(next))return;
        event.preventDefault();
        onChange(items[next][0]);
        event.currentTarget.parentElement.children[next]?.focus();
      }}>{Icon&&<Icon aria-hidden="true"/>}{text}</button>)}
  </div>;
}
export function AlarmRuntime({context}) {
  const [projectId,setProjectId]=useState(context.projectId || '');
  useEffect(()=>{if(context.projectId)setProjectId(context.projectId);},[context.projectId]);
  const [monitoring,setMonitoring]=useState(false),[reminderCount,setReminderCount]=useState(0);
  const [projectCatalog,setProjectCatalog]=useState(null),[projectAfter,setProjectAfter]=useState(''),[projectLoading,setProjectLoading]=useState(false);
  const [view,setView]=useState(context.alarmViewRequest?.rules?ruleStatusView:currentAlarmView);
  const [publishedRules,setPublishedRules]=useState(null),[ruleReadError,setRuleReadError]=useState(''),[ruleReadVersion,reloadRules]=useState(0);
  const [activeTool,setActiveTool]=useState('alarm-history-root'),[toolMessages,setToolMessages]=useState({});
  const reminder=useRef(createCurrentReminder()),audio=useRef(null);
  const [shelving,setShelving]=useState(null);
  const [maintenance,setMaintenance]=useState(null),[maintenanceReport,setMaintenanceReport]=useState(null),[maintenanceRunning,setMaintenanceRunning]=useState(false);
  const [batch,setBatch]=useState(null),[batchReport,setBatchReport]=useState(null),[batchRunning,setBatchRunning]=useState(false),[batchNeedsRefresh,setBatchNeedsRefresh]=useState(false);
  const [page,setPage]=useState(null),[selected,setSelected]=useState(null),[events,setEvents]=useState(null);
  const [currentFilters,setCurrentFilters]=useState(initialFilters),[currentSearch,setCurrentSearch]=useState('');
  const [ruleEnableFilter,setRuleEnableFilter]=useState('all');
  const [historyPoint,setHistoryPoint]=useState(''),[historyFrom,setHistoryFrom]=useState(()=>utcInput(Date.now()-3600000)),[historyThrough,setHistoryThrough]=useState(()=>utcInput(Date.now()+1000));
  const [historyById,setHistoryById]=useState(false);
  const [historyBasis,setHistoryBasis]=useState('processed'),[historyRevision,setHistoryRevision]=useState(''),[historyRule,setHistoryRule]=useState(''),[historyKind,setHistoryKind]=useState('');
  const [historyPage,setHistoryPage]=useState(null),[historyQuery,setHistoryQuery]=useState(null);
  const [pointInput,setPointInput]=useState(''),[recoveryPointId,setRecoveryPointId]=useState(''),[recovery,setRecovery]=useState(null);
  const [anchorInput,setAnchorInput]=useState(''),[anchorPointId,setAnchorPointId]=useState(''),[anchors,setAnchors]=useState(null);
  const [anchorStart,setAnchorStart]=useState(null),[anchorEnd,setAnchorEnd]=useState(null),[replay,setReplay]=useState(null);
  const [busy,setBusy]=useState(false),[message,setMessage]=useState('正在核验工程状态并读取告警…');
  const batchMenu=useRef(null);
  const shelvingPanel=useRef(null),recordsPanel=useRef(null);
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null),acknowledgements=useRef(new Map());callbacks.current=context;
  const client=useMemo(()=>createAlarmClient({...context,projectId}),[projectId,context.csrfToken,context.epoch]);
  const showingRules=view===ruleStatusView;
  const configuration=context.ruleConfiguration;
  const editingRules=showingRules && !!configuration?.editor;
  const canEditRules=!!configuration && publishedRules?.canEdit===true;
  const activeRules=publishedRules?.projectId===projectId?publishedRules:null;
  const catalogRules=activeRules&&(!page||activeRules.revisionId===page.configRevision)?activeRules:null;
  const ruleLabels=usePublishedRuleLabels({projectId,revisionId:catalogRules?.revisionId||page?.configRevision,
    rules:catalogRules?.rules||page?.states,epoch:context.epoch,visible:context.visible});
  const historyPoints=useMemo(()=>[...ruleLabels.points.values()].filter(point=>point.name&&point.name!==point.pointId)
    .sort((a,b)=>a.name.localeCompare(b.name,'zh-CN')),[ruleLabels.points]);
  const namedHistoryPoint=historyPoints.some(point=>point.pointId===historyPoint);
  const statesView=showingRules?ruleStatusView:currentAlarmView;
  const inactiveStatesView=showingRules?currentAlarmView:ruleStatusView;
  const publishedStates=useMemo(()=>new Map((page?.states||[]).map(record=>[record.rule.ruleId,record])),[page]);
  const listStates=useMemo(()=>{
    const records=page?.states || [];
    if (!showingRules) return records.filter(({state})=>state.active || (state.occurrenceId && !state.acknowledged));
    if (!activeRules) return [];
    return activeRules.rules.map(entry=>({
      ...(entry.enabled && activeRules.revisionId===page?.configRevision ? publishedStates.get(entry.rule.ruleId) : null),
      ...entry,
    }));
  },[page,showingRules,activeRules,publishedStates]);
  const visibleStates=useMemo(()=>{
    const states=filterCurrentAlarmStates(listStates,currentFilters),query=currentSearch.trim().toLocaleLowerCase();
    const device=context.alarmViewRequest?.device;
    if(!showingRules && device && query && currentSearch===device.name &&
      device.projectId===projectId && device.revisionId===page?.configRevision)
      return states.filter(({rule})=>device.points.includes(rule.pointId));
    return states.filter(({rule,enabled})=>(!showingRules||ruleEnableFilter==='all'||enabled===(ruleEnableFilter==='enabled'))
      &&(!query||[rule.ruleId,rule.pointId,rule.nodeId,rule.channelId,conditionNames[rule.kind],alarmRuleName(rule,ruleLabels)]
        .some(value=>String(value||'').toLocaleLowerCase().includes(query))));
  },[listStates,currentFilters,currentSearch,showingRules,ruleEnableFilter,ruleLabels,context.alarmViewRequest,projectId,page?.configRevision]);
  const statePage=useListPage(visibleStates,JSON.stringify([projectId,page?.configRevision,view,currentFilters,currentSearch,ruleEnableFilter]));
  const batchCandidates=useMemo(()=>showingRules?[]:acknowledgementCandidates(visibleStates),[showingRules,visibleStates]);
  const maintenanceCandidates=visibleStates.filter(record=>record.state && record.rule.sourceKind!=='calculated');
  const releaseCandidates=maintenanceReleaseCandidates(maintenanceCandidates);
  const openedShelving=shelving?.record.rule.ruleId;
  const openedScope=shelving?.scope;
  const openedRecords=view===historyView&&selected;
  useEffect(()=>{if(openedShelving)shelvingPanel.current?.focus();},[openedShelving,openedScope]);
  useEffect(()=>{if(openedRecords)recordsPanel.current?.focus();},[openedRecords]);
  const anchorOptions=useMemo(()=>{
    const rows=new Map();for(const item of [anchorStart,anchorEnd,...(anchors?.anchors || [])])if(item)rows.set(item.ordinal,item);
    return [...rows.values()].sort((a,b)=>BigInt(a.ordinal)<BigInt(b.ordinal)?-1:1);
  },[anchors,anchorStart,anchorEnd]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();},[]);
  useEffect(()=>{setBatch(null);setMaintenance(null);},[view,currentFilters,currentSearch,ruleEnableFilter]);
  useLayoutEffect(()=>{
    if(context.visible)context.onAlarmRuleViewChanged?.(showingRules);
  },[context.visible,context.onAlarmRuleViewChanged,showingRules]);
  useEffect(()=>{
    if(!context.alarmViewRequest)return;
    const request=context.alarmViewRequest;
    setCurrentFilters(request.filters||initialFilters);setCurrentSearch(request.search||'');setRuleEnableFilter('all');
    setEvents(null);setSelected(null);setShelving(null);
    setView(request.rules?ruleStatusView:request.history?historyView:currentAlarmView);
  },[context.alarmViewRequest]);
  useEffect(()=>{setPublishedRules(null);setRuleReadError('');},[client]);
  useEffect(()=>{
    if (!context.visible || !showingRules || !projectId) return;
    const request=new AbortController();
    setRuleReadError('');
    void client.published(request.signal).then(result=>{
      if (!request.signal.aborted) setPublishedRules(result);
    }).catch(error=>{
      if (request.signal.aborted) return;
      setPublishedRules(null);
      if (error.status===401) callbacks.current.onSessionExpired?.();
      setRuleReadError(error.message || '无法读取已发布规则。');
    });
    return ()=>request.abort();
  },[client,context.visible,showingRules,projectId,page?.configRevision,ruleReadVersion]);
  useEffect(()=>{serial.current++;controller.current?.abort();setBatch(null);setBatchReport(null);setBatchRunning(false);setMaintenance(null);setMaintenanceReport(null);setMaintenanceRunning(false);setBatchNeedsRefresh(false);reminder.current.reset();setReminderCount(0);setMonitoring(false);setShelving(null);},[client]);
  useEffect(()=>{if(!context.visible){serial.current++;controller.current?.abort();setBusy(false);setBatch(null);setBatchReport(null);setBatchRunning(false);setMaintenance(null);setMaintenanceReport(null);setMaintenanceRunning(false);}},[context.visible]);
  useEffect(()=>{
    if (!context.visible || projectId) return;
    const request=new AbortController();setProjectLoading(true);setProjectCatalog(null);
    const catalog=createDataClient({...context,purpose:'realtime'});
    void catalog.projects({afterProjectId:projectAfter,limit:32},request.signal).then(result=>{
      if (request.signal.aborted) return;
      setProjectCatalog(result);
      if (result.projects.length===1 && !projectAfter && !result.nextAfterProjectId) {
        const id=result.projects[0].projectId;
        setProjectId(id);callbacks.current.onProjectChanged?.(id);
      }
    }).catch(error=>{
      if (request.signal.aborted) return;
      if (error.status===401) callbacks.current.onSessionExpired?.();
      setMessage(error.message||'工程目录读取失败，请重试。');
    }).finally(()=>{if(!request.signal.aborted)setProjectLoading(false);});
    return ()=>request.abort();
  },[context.visible,context.epoch,projectId,projectAfter]);
  useEffect(()=>{if(context.visible && projectId)void refresh();},[client,context.visible]);
  useEffect(()=>{if(!monitoring||!context.visible||busy||shelving||batch||batchReport||maintenance||maintenanceReport)return;const timer=setTimeout(()=>void refresh(true),5000);return ()=>clearTimeout(timer);},[monitoring,context.visible,busy,shelving,batch,batchReport,maintenance,maintenanceReport,page]);
  useEffect(()=>{if(!context.visible){reminder.current.reset();setReminderCount(0);setMonitoring(false);}},[context.visible]);
  useEffect(()=>()=>{void audio.current?.close();},[]);
  async function toggleReminder(){
    if(monitoring){setMonitoring(false);reminder.current.reset();setReminderCount(0);return;}
    try{const Audio=globalThis.AudioContext||globalThis.webkitAudioContext;if(!Audio)throw new Error('浏览器不支持声音');audio.current??=new Audio();await audio.current.resume();setMessage('');}
    catch{setMessage('声音不可用，已开启站内文字提示。');}
    if(!callbacks.current.visible)return;reminder.current.reset();setMonitoring(true);void refresh(true);
  }
  function remind(records){
    const result=reminder.current.observe(records,performance.now());setReminderCount(result.count);
    if(result.sound&&audio.current?.state==='running'){
      const oscillator=audio.current.createOscillator(),gain=audio.current.createGain(),now=audio.current.currentTime;
      oscillator.frequency.value=660;gain.gain.setValueAtTime(0.06,now);gain.gain.exponentialRampToValueAtTime(0.001,now+0.25);
      oscillator.connect(gain);gain.connect(audio.current.destination);oscillator.start(now);oscillator.stop(now+0.25);
      oscillator.onended=()=>{oscillator.disconnect();gain.disconnect();};
    }
  }
  function failure(error,report=setMessage){
    reminder.current.reset();setReminderCount(0);
    if(error.status===401)callbacks.current.onSessionExpired?.();
    if(error.status===401 || error.status===403){setMonitoring(false);setShelving(null);setPage(null);setEvents(null);setSelected(null);setHistoryPage(null);setHistoryQuery(null);setRecovery(null);setRecoveryPointId('');setAnchors(null);setAnchorPointId('');clearReplay();}
    else setPage(previous=>previous?{...previous,states:previous.states.map(record=>({...record,state:{...record.state,synchronized:false,indeterminate:true}}))}:previous);
    report(error.message || '查询失败，请重试。');
  }
  const reportTool=tool=>message=>setToolMessages(previous=>({...previous,[tool]:message}));
  function begin(){setMaintenance(null);setMaintenanceReport(null);setBatch(null);setBatchReport(null);controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
  function clearReplay(){setAnchorStart(null);setAnchorEnd(null);setReplay(null);}
  async function refresh(monitor=false){
    const n=begin();
    try{const body=await client.states(controller.current.signal);if(n!==serial.current)return;setPage(body);setBatchNeedsRefresh(false);if(monitor){remind(body.states);}else{setMessage('');}}
    catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
  }
  async function history(rule,next=false){
    if(!next){
      if(showingRules&&configuration&&!configuration.canLeave())return;
      context.onAlarmTab?.('history');setEvents(null);setSelected(rule);setShelving(null);setActiveTool('alarm-history-root');setView(historyView);
    }
    const report=reportTool('history');
    report('');
    const n=begin();
    try{const body=await client.events(rule.ruleId,next?events.nextAfterOrdinal:'0',controller.current.signal);if(n!==serial.current)return;setEvents(body);}
    catch(error){if(n===serial.current)failure(error,report);}finally{if(n===serial.current)setBusy(false);}
  }
  function editHistory(setter,value){setter(value);setHistoryPage(null);setHistoryQuery(null);}
  function toggleHistoryPointMode(){
    if(historyById&&!namedHistoryPoint)editHistory(setHistoryPoint,'');
    setHistoryById(!historyById);
  }
  async function retainedHistory(next=false){
    const report=reportTool('history');
    const selectedQuery=next?historyQuery:normalizeAlarmHistoryQuery({pointId:historyPoint,from:inputInstant(historyFrom),through:inputInstant(historyThrough),timeBasis:historyBasis,configRevision:historyRevision || null,ruleId:historyRule || null,transitionKind:historyKind || null,afterOrdinal:'0',limit:100});
    if(!projectId || !selectedQuery){report('请输入有效历史点 ID 和至多 31 天的 UTC 时间窗。');return;}
    if(next && !historyPage?.nextAfterOrdinal)return;
    const query={...selectedQuery,afterOrdinal:next?historyPage.nextAfterOrdinal:'0'};
    if(!next){setHistoryPage(null);setHistoryQuery(null);}
    const n=begin();
    try{const body=await client.history(query,controller.current.signal);if(n!==serial.current)return;setHistoryPage(body);setHistoryQuery(query);report(body.events.length?'':body.nextAfterOrdinal?'当前扫描页无匹配转换，可继续下一扫描页。':'当前扫描页无匹配的保留转换。');}
    catch(error){if(n===serial.current){setHistoryPage(null);setHistoryQuery(null);failure(error,report);}}finally{if(n===serial.current)setBusy(false);}
  }
  async function exportHistory(){
    if(!historyQuery || !historyPage)return;
    const report=reportTool('history');
    const n=begin();
    try{
      const body=await client.historySnapshotExport(historyQuery,controller.current.signal);if(n!==serial.current)return;
      const url=URL.createObjectURL(new Blob([JSON.stringify(body,null,2)+'\n'],{type:'application/json;charset=utf-8'}));
      const link=document.createElement('a');link.href=url;link.download='alarm-history-snapshot.json';
      try{document.body.append(link);link.click();}finally{link.remove();setTimeout(()=>URL.revokeObjectURL(url),1000);}
      report(`已导出查询时点的数据库快照，共 ${body.recordCount} 条保留转换。`);
    }catch(error){if(n===serial.current)failure(error,report);}finally{if(n===serial.current)setBusy(false);}
  }
  async function recovered(next=false){
    const report=reportTool('recovery');
    const pointId=next?recoveryPointId:pointInput;
    if(!projectId || !validId(pointId)){report('请输入有效的重建点 ID。');return;}
    if(next && !recovery?.nextAfterOrdinal)return;
    const after=next?recovery.nextAfterOrdinal:'0';
    if(!next){setRecovery(null);setRecoveryPointId('');}
    const n=begin();
    try{const body=await client.recovery(pointId,after,controller.current.signal);if(n!==serial.current)return;setRecoveryPointId(pointId);setRecovery(body);report(body.records.length?'':'当前页没有隔离历史记录，历史完整性仍待核对。');}
    catch(error){if(n===serial.current)failure(error,report);}finally{if(n===serial.current)setBusy(false);}
  }
  async function recoveryAnchors(next=false){
    const report=reportTool('anchors');
    const pointId=next?anchorPointId:anchorInput;
    if(!projectId || !validId(pointId)){report('请输入有效的恢复边界点 ID。');return;}
    if(next && !anchors?.nextAfterOrdinal)return;
    const after=next?anchors.nextAfterOrdinal:'0';
    if(!next){setAnchors(null);setAnchorPointId('');clearReplay();}
    const n=begin();
    try{const body=await client.anchors(pointId,after,controller.current.signal);if(n!==serial.current)return;setAnchorPointId(pointId);setAnchors(body);report(body.anchors.length?'':'当前页没有恢复边界，历史完整性仍待核对。');}
    catch(error){if(n===serial.current)failure(error,report);}finally{if(n===serial.current)setBusy(false);}
  }
  async function replayAnchors(){
    const feedback=reportTool('anchors');
    if(!anchorPointId || !compatibleReplayAnchors(anchorStart,anchorEnd)){feedback('请选择同一原修订、事件流与捕获代次的起止边界。');return;}
    const selectedStart=anchorStart,selectedEnd=anchorEnd;setReplay(null);const n=begin();
    try{
      const report=await client.checkpointReplay(anchorPointId,selectedStart.ordinal,selectedEnd.ordinal,controller.current.signal);if(n!==serial.current)return;
      if(report.start.anchorId!==selectedStart.anchor.anchorId || report.start.snapshotId!==selectedStart.anchor.snapshotId || report.end.anchorId!==selectedEnd.anchor.anchorId || report.end.snapshotId!==selectedEnd.anchor.snapshotId || report.nodeId!==selectedStart.anchor.nodeId || report.configRevision!==selectedStart.anchor.configRevision || report.eventStreamId!==selectedStart.anchor.eventStreamId || report.captureId!==selectedStart.anchor.captureId)throw new Error('隔离核对返回的原边界不匹配，请重新读取。');
      for(const result of report.rules)for(const [checkpoint,selected]of [[result.startCheckpoint,selectedStart],[result.endCheckpoint,selectedEnd]])if(checkpoint && (checkpoint.state.identity.instanceId!==selected.anchor.instanceId || checkpoint.state.identity.streamId!==selected.anchor.pointStreamId || BigInt(checkpoint.state.lastSequence)+1n!==BigInt(selected.anchor.pointNextSequence)))throw new Error('规则状态检查点与原快照来源或游标不匹配，请重新读取。');
      setReplay(report);feedback('');
    }catch(error){if(n===serial.current)failure(error,feedback);}finally{if(n===serial.current)setBusy(false);}
  }
  function acknowledgementId(record){
    const key=`${projectId}/${record.rule.configRevision}/${record.rule.ruleId}/${record.state.occurrenceId}`;
    let id=acknowledgements.current.get(key);
    if(!id){id=crypto.randomUUID();acknowledgements.current.set(key,id);}
    return id;
  }
  function closeBatchMenu(){
    if(!batchMenu.current?.open)return;
    batchMenu.current.open=false;
    batchMenu.current.querySelector('summary')?.focus();
  }
  function previewBatch(){
    if(busy||!page||batchNeedsRefresh)return;
    try{setMaintenance(null);setMaintenanceReport(null);setBatch(prepareAcknowledgements(batchCandidates,projectId,page.configRevision,acknowledgementId));setBatchReport(null);setShelving(null);}
    catch(error){setMessage(error.message);}
    closeBatchMenu();
  }
  async function confirmBatch(){
    if(busy||!batch)return;
    const selectedBatch=batch,n=begin(),signal=controller.current.signal;
    const batchController=controller.current;
    setBatchRunning(true);
    const deadline=setTimeout(()=>batchController.abort(),60000);
    try{
      const report=await acknowledgeSequentially(selectedBatch,client,signal);
      if(n!==serial.current)return;
      setPage(previous=>previous?{...previous,states:previous.states.map(item=>report.results.find(result=>result.status==='confirmed'&&result.ruleId===item.rule.ruleId)?.record||item)}:previous);
      setEvents(null);setBatchNeedsRefresh(report.results.some(item=>item.status!=='confirmed'));
      if(report.error)failure(report.error);
      // Do not retain a permission-revoked resource list on screen.
      if(![401,403].includes(report.error?.status))setBatchReport(report.results);
      setMessage(`${report.error?report.error.message+' ':''}批量确认已停止或完成：已确认 ${report.results.filter(item=>item.status==='confirmed').length} / ${report.results.length} 条。未成功项须刷新核验后重新选择，不自动重试。`);
    }finally{clearTimeout(deadline);if(n===serial.current){setBusy(false);setBatchRunning(false);}}
  }
  function previewMaintenance(release=false){
    if(busy||!page||batchNeedsRefresh)return;
    const records=release?releaseCandidates:maintenanceCandidates;
    if(!records.length||records.length>maximumMaintenanceRules)return;
    setBatch(null);setBatchReport(null);setShelving(null);setMaintenanceReport(null);
    setMaintenance({records:structuredClone(records),projectId,configRevision:page.configRevision,duration:release?'0':'900',reason:'',prepared:null});
    closeBatchMenu();
  }
  function reviewMaintenance(event){
    event.preventDefault();if(busy||!maintenance)return;
    try{const prepared=prepareMaintenance(maintenance.records,maintenance.projectId,maintenance.configRevision,Number(maintenance.duration),maintenance.reason,()=>crypto.randomUUID());setMaintenance(value=>({...value,prepared}));}
    catch(error){setMessage(error.message);}
  }
  async function confirmMaintenance(){
    if(busy||!maintenance?.prepared)return;
    const selectedBatch=maintenance.prepared,n=begin(),active=controller.current;
    setMaintenanceRunning(true);
    const deadline=setTimeout(()=>active.abort(),60000);
    try{
      const report=await maintainSequentially(selectedBatch,client,active.signal);
      if(n!==serial.current)return;
      setPage(previous=>previous?{...previous,states:previous.states.map(item=>report.results.find(result=>result.status==='applied'&&result.ruleId===item.rule.ruleId)?.record||item)}:previous);
      setEvents(null);setBatchNeedsRefresh(report.results.some(item=>item.status!=='applied'));
      if(report.error)failure(report.error);
      if(![401,403].includes(report.error?.status))setMaintenanceReport(report.results);
      setMessage(`批量检修已停止或完成：已生效 ${report.results.filter(item=>item.status==='applied').length} / ${report.results.length} 条。未成功项须刷新核验，不自动重试。`);
    }finally{clearTimeout(deadline);if(n===serial.current){setBusy(false);setMaintenanceRunning(false);}}
  }
  async function acknowledge(record){
    if(busy || !record.state.occurrenceId || record.state.acknowledged)return;
    const id=acknowledgementId(record);
    const n=begin();
    try{const body=await client.acknowledge(record.rule.ruleId,record.state.occurrenceId,id,record.state.rowVersion,controller.current.signal);if(n!==serial.current)return;setPage(previous=>({...previous,states:previous.states.map(item=>item.rule.ruleId===record.rule.ruleId?body.record:item)}));setEvents(null);setMessage('告警已确认；设备是否恢复以活动状态为准。');}
    catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
  }
  function startShelving(record,scope){
    const currentScope=record.state.shelving?.scope||'occurrence';
    const releasing=record.state.shelvingActive&&currentScope===scope;
    setMaintenance(null);setBatch(null);
    setShelving({record,id:crypto.randomUUID(),reason:'',duration:releasing?'0':'900',scope});
  }
  async function saveShelving(event){
    event.preventDefault();if(!shelving||busy)return;const n=begin(),{record,id,reason,duration,scope='occurrence'}=shelving;
    try{const body=await client.shelve(record.rule.ruleId,scope==='rule'?record.rule.ruleId:record.state.occurrenceId,id,record.state.rowVersion,Number(duration),reason,controller.current.signal,scope);if(n!==serial.current)return;
      setPage(previous=>({...previous,states:previous.states.map(item=>item.rule.ruleId===record.rule.ruleId?body.record:item)}));setShelving(null);setMessage(scope==='rule'?(Number(duration)?'规则检修抑制已设置，期限内覆盖新发生；继续记录并允许确认，不补发历史联动。':'规则检修抑制已解除，不补发历史联动。'):(Number(duration)?'本次发生已搁置；告警判定、恢复和确认继续运行，新发生不继承。':'本次发生的搁置已解除。'));
    }catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}
  }
  function chooseProject(id){
    if(!validId(id) || configuration && !configuration.canLeave())return;
    setMonitoring(false);reminder.current.reset();setReminderCount(0);
    setShelving(null);setPage(null);setEvents(null);setSelected(null);setHistoryPoint('');setHistoryById(false);setHistoryPage(null);setHistoryQuery(null);setRecovery(null);setRecoveryPointId('');setAnchors(null);setAnchorPointId('');clearReplay();
    if(id===projectId)void refresh();else{setPointInput('');setAnchorInput('');acknowledgements.current.clear();setProjectId(id);callbacks.current.onProjectChanged?.(id);}
  }
  function changeView(next){
    if(next===view)return;
    if(showingRules && configuration && !configuration.canLeave())return;
    setShelving(null);setEvents(null);setSelected(null);
    context.onAlarmTab?.(next===historyView?'history':next===ruleStatusView?'rules':'current');
    setCurrentFilters(initialFilters);setCurrentSearch('');setRuleEnableFilter('all');setView(next);
  }
  const modeTabs=<AlarmTabs items={alarmViews} value={view} onChange={changeView} label="告警工作区" className="pc-tabs pc-alarm-mode-tabs"/>;
  const listReady=showingRules?!!activeRules:!!page;
  const metrics=!showingRules&&listReady&&[
    ['活动告警',listStates.filter(({state})=>state.active).length,'active','包含待同步的活动告警'],
    ['待确认',acknowledgementCandidates(listStates).length,'warning','包含活动与已恢复的未确认告警'],
    ['判定待核实',listStates.filter(({state})=>alarmRuleHealth(state)).length,'warning'],
  ];
  return <section className="pc-alarm-panel pc-alarm-runtime" aria-label="告警监视">
    {context.tabsTarget?createPortal(modeTabs,context.tabsTarget):<div className="pc-module-header pc-alarm-view-bar">{modeTabs}</div>}
    <section id={inactiveStatesView} role="tabpanel" aria-labelledby={`${inactiveStatesView}-tab`} hidden/>
    <section id={statesView} className="pc-module-body pc-alarm-view" role="tabpanel" aria-labelledby={`${statesView}-tab`} hidden={view!==statesView}>
    {!projectId && projectCatalog && !projectCatalog.projects.length && !projectCatalog.nextAfterProjectId && <div className="pc-alarm-start"><p>当前账号没有可查看的工程。</p>{context.onOpenConfiguration && <button type="button" onClick={context.onOpenConfiguration}>前往工程配置</button>}</div>}
    {!projectId&&projectCatalog?.projects.length>0&&<div className="pc-alarm-start"><label>工程<select value="" onChange={event=>chooseProject(event.target.value)}><option value="">请选择工程</option>{projectCatalog.projects.map(project=><option key={project.projectId} value={project.projectId}>{project.name}</option>)}</select></label>{projectCatalog.nextAfterProjectId&&<button type="button" disabled={projectLoading} onClick={()=>setProjectAfter(projectCatalog.nextAfterProjectId)}>更多工程</button>}</div>}
    {showingRules&&configuration?.active&&<div className="pc-alarm-list-heading">
      <span>{configuration.editor?'规则草稿':configuration.loading?'正在准备草稿':'选择草稿'}</span>
      <div className="pc-alarm-list-tools"><button className="pc-control" type="button" onClick={configuration.close}>返回已发布规则</button></div>
    </div>}
    {showingRules&&configuration?.notice&&<p role="status" className="pc-alarm-status-message">{configuration.notice}</p>}
    {showingRules&&configuration?.active&&!configuration.editor&&<div className="pc-alarm-list-tools">
      {configuration.drafts.map(draft=><button key={draft.revisionId} type="button" className="pc-control" onClick={()=>configuration.chooseDraft(draft)}>继续编辑版本 {draft.revisionNumber}</button>)}
      {configuration.moreDrafts&&<button type="button" className="pc-control" onClick={configuration.loadMoreDrafts}>更多草稿</button>}
      {!configuration.loading&&!configuration.drafts.length&&!configuration.moreDrafts&&<button type="button" className="pc-control" onClick={()=>configuration.start()}>重新准备草稿</button>}
    </div>}
    {editingRules&&<AlarmEditor key={configuration.editor.revisionId} context={{...configuration.editor, inline:true, publishedRules,
      ruleLabels, canPublish:configuration.canPublish, onPublish:configuration.publish}}/>}
    {!editingRules&&<>
    {projectId&&metrics&&<dl className="alarm-summary" aria-label="当前告警概况">
      {metrics.map(([label,count,tone,help])=><div key={label} data-tone={count?tone:undefined}><dt title={help}>{label}</dt><dd>{count}</dd></div>)}
    </dl>}
    <div className="pc-alarm-current">
      {projectId && listReady && <div id="alarm-current-filters" className={`pc-alarm-filters${showingRules?' pc-alarm-rule-filters':''}`} role="group" aria-label={showingRules?'告警规则筛选':'当前告警筛选'}>
        <label><span>搜索</span><span className="alarm-filter-search"><MagnifyingGlass size={17} aria-hidden="true"/><input aria-label={showingRules?'搜索告警规则':'搜索当前告警'} placeholder={showingRules?'监测对象或触发条件':'告警名称或监测对象'} value={currentSearch} onChange={event=>setCurrentSearch(event.target.value)}/></span></label>
        <label><span>告警等级</span><select className="pc-control" value={currentFilters.severity||'all'} onChange={event=>setCurrentFilters(value=>({...value,severity:event.target.value}))}><option value="all">全部</option><option value="unclassified">未分级</option>{Object.entries(severityNames).map(([value,label])=><option key={value} value={value}>{label}</option>)}</select></label>
        {showingRules?<label><span>启用状态</span><select className="pc-control" value={ruleEnableFilter} onChange={event=>setRuleEnableFilter(event.target.value)}><option value="all">全部</option><option value="enabled">已启用</option><option value="disabled">已停用</option></select></label>:<>
          <label><span>告警状态</span><select className="pc-control" value={currentFilters.activity} onChange={event=>setCurrentFilters(previous=>({...previous,activity:event.target.value}))}><option value="all">全部</option><option value="true">告警中</option><option value="false">已恢复待确认</option></select></label>
          <label><span>确认状态</span><select className="pc-control" value={currentFilters.confirmation} onChange={event=>setCurrentFilters(previous=>({...previous,confirmation:event.target.value}))}><option value="all">全部</option><option value="true">已确认</option><option value="false">未确认</option></select></label>
          <label><span>判定状态</span><select className="pc-control" value={currentFilters.certainty} onChange={event=>setCurrentFilters(previous=>({...previous,certainty:event.target.value}))}><option value="all">全部</option><option value="true">确定</option><option value="false">不确定 / 待同步</option></select></label>
        </>}
      </div>}
      <header className="pc-alarm-list-heading">
        <span className="pc-alarm-result-count">{listReady&&<><strong>{visibleStates.length}</strong> 条{showingRules?'规则':'告警'}</>}</span>
        <div className="pc-alarm-list-tools">
          {showingRules&&canEditRules&&!configuration.active&&<button className="pc-control pc-control--primary" type="button" onClick={()=>configuration.start()}>编辑规则</button>}
          {!showingRules&&projectId&&!context.workspaceReminder&&<><IconButton label={monitoring?'关闭站内提示':'开启站内提示'} icon={monitoring?<BellSlash size={18}/>:<Bell size={18}/>} help="每5秒刷新；连续两次有效观察后，每30秒最多提示一次当前未确认活动告警。搁置、陈旧和不确定状态不响铃，历史查询不触发提示。" aria-pressed={monitoring} disabled={busy} onClick={()=>void toggleReminder()}/>{monitoring&&<span role="status">当前提醒 {reminderCount} 条</span>}</>}
          <IconButton icon={<ArrowClockwise size={18}/>} label={showingRules?'刷新已发布规则':'刷新当前告警'} disabled={busy||!projectId} onClick={()=>{if(showingRules)reloadRules(value=>value+1);void refresh();}}/>
          {page&&(showingRules?maintenanceCandidates.length>0:batchCandidates.length>0)&&<details className="pc-alarm-batch-menu" ref={batchMenu}
            onKeyDown={event=>{if(event.key==='Escape')closeBatchMenu();}}
            onBlur={event=>{if(!event.currentTarget.contains(event.relatedTarget))event.currentTarget.open=false;}}>
            <summary className="pc-control">批量操作 <CaretDown size={14} aria-hidden="true"/></summary>
            <div className="pc-alarm-batch-options">
              {showingRules?<>
                <Tooltip placement="left" content="每批最多50条有运行状态的规则，先核对清单再提交。"><button type="button" disabled={busy||batchNeedsRefresh||maintenanceCandidates.length>maximumMaintenanceRules} onClick={()=>previewMaintenance()}>批量检修当前筛选（{maintenanceCandidates.length}）</button></Tooltip>
                <Tooltip placement="left" content="每批最多解除50条规则的检修。"><button type="button" disabled={busy||batchNeedsRefresh||!releaseCandidates.length||releaseCandidates.length>maximumMaintenanceRules} onClick={()=>previewMaintenance(true)}>批量解除检修（{releaseCandidates.length}）</button></Tooltip>
              </>:<Tooltip placement="left" content={batchNeedsRefresh?'本批存在未成功项，请先刷新状态。':'每批最多确认50条，先核对清单再提交。'}><button type="button" disabled={busy||batchNeedsRefresh||batchCandidates.length>maximumAcknowledgements} onClick={previewBatch}>批量确认当前筛选（{batchCandidates.length}）</button></Tooltip>}
            </div>
          </details>}
        </div>
      </header>
      {message && (!showingRules||page) && <p className="pc-alarm-status-message" role="status">{message}</p>}
      {showingRules && ruleReadError && <p className="pc-alarm-status-message" role="status">{ruleReadError}</p>}
      {showingRules && projectId && !listReady && !ruleReadError && <p className="pc-alarm-status-message" role="status">正在读取已发布规则…</p>}
      {projectId && listReady && <>
    {batchNeedsRefresh&&<p role="status">本批存在未成功项，请先刷新状态。</p>}
    {maintenance&&<section aria-label="批量检修清单"><h3>{maintenance.duration==='0'?'批量解除检修':'批量规则检修'} · {maintenance.records.length} 条</h3><p>修订 {maintenance.configRevision}。逐条授权、版本核验和审计，首错停止，已生效项不回滚。检修继续判定、记录和确认；会替换每条规则的原抑制设置，解除后不补发历史联动。</p>
      <ul>{maintenance.records.map(item=><li key={item.rule.ruleId}>{alarmRuleName(item.rule,ruleLabels)}{item.state.shelvingActive&&` · ${item.state.shelving.scope==='rule'?'检修中':'发生已搁置'}：${item.state.shelving.reason}`}</li>)}</ul>
      {!maintenance.prepared?<form onSubmit={reviewMaintenance}><label>批量检修期限<select value={maintenance.duration} disabled={maintenance.duration==='0'} onChange={event=>setMaintenance(value=>({...value,duration:event.target.value}))}>{maintenance.duration==='0'?<option value="0">解除</option>:<><option value="900">15分钟</option><option value="3600">1小时</option><option value="28800">8小时</option><option value="86400">24小时</option></>}</select></label><label>批量检修原因<textarea required maxLength={512} value={maintenance.reason} onChange={event=>setMaintenance(value=>({...value,reason:event.target.value}))}/></label><button disabled={!maintenance.reason.trim()}>核对检修清单</button></form>:<><p>操作原因：{maintenance.prepared.reason} · {maintenance.prepared.durationSeconds?`期限 ${maintenance.prepared.durationSeconds} 秒`:'提前解除'}</p><button type="button" disabled={busy} onClick={()=>void confirmMaintenance()}>执行检修清单</button><button type="button" disabled={busy} onClick={()=>setMaintenance(value=>({...value,prepared:null}))}>修改检修参数</button></>}
      <button type="button" disabled={busy} onClick={()=>setMaintenance(null)}>取消批量检修</button></section>}
    {maintenanceRunning&&<button type="button" onClick={()=>controller.current?.abort()}>停止后续检修</button>}
    {showingRules&&maintenanceReport&&<section aria-label="批量检修结果"><h3>批量检修结果</h3><p>结果未知项可能已提交，请刷新核验；停止不撤销已提交操作。</p><ul>{maintenanceReport.map(item=><li key={item.ruleId}>{item.ruleId}：{({applied:'已生效',rejected:'请求被拒绝',unknown:'结果未知',notSubmitted:'未提交'})[item.status]}</li>)}</ul></section>}
    {batch&&<section aria-label="批量确认清单"><h3>确认以下 {batch.items.length} 次发生</h3><p>修订 {batch.configRevision}。逐条检查权限与版本，首条失败即停止；已成功的确认不回滚。确认不表示设备已恢复。</p><ul>{batch.items.map(item=><li key={item.rule.ruleId}>{alarmOccurrenceName(item.rule,ruleLabels)} · {item.state.active?'告警中':'已恢复'}<details><summary>发生编号</summary>{item.state.occurrenceId}</details></li>)}</ul><button disabled={busy} onClick={()=>void confirmBatch()}>确认清单中的发生</button><button disabled={busy} onClick={()=>setBatch(null)}>取消批量确认</button></section>}
    {batchRunning&&<button type="button" onClick={()=>controller.current?.abort()}>停止后续确认</button>}
    {!showingRules&&batchReport&&<section aria-label="批量确认结果"><h3>批量确认结果</h3><p>结果未知项可能已由服务端提交，请刷新核验。停止和超时不撤销已提交操作。</p><ul>{batchReport.map(item=><li key={item.ruleId}>{item.ruleId} / {item.occurrenceId}：{({confirmed:'已确认',rejected:'请求被拒绝',unknown:'结果未知',notSubmitted:'未提交'})[item.status]}</li>)}</ul></section>}
    {statePage.rows.length>0 ? showingRules ? <div className="pc-alarm-table pc-alarm-current-table pc-alarm-rules-table" tabIndex={0} role="region" aria-label="已发布告警规则"><table>
      <thead><tr>{['监测对象','触发条件','告警等级','启用状态','操作'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody>{statePage.rows.map(record=>{
        const {rule,state,enabled}=record;
        const health=enabled&&alarmRuleHealth(state);
        const maintenanceActive=state?.shelvingActive&&state.shelving?.scope==='rule';
        return <tr key={rule.ruleId} data-rule-id={rule.ruleId}>
          <td><strong>{alarmRuleObject(rule,ruleLabels)}</strong><RuleDetails rule={rule}>
            {enabled&&<small>运行判定 {health||'已同步'}</small>}
            <AlarmSourceEvidence record={record}/>
            <button type="button" className="pc-control" disabled={busy} onClick={()=>void history(rule)}>查看转换记录</button>
          </RuleDetails></td>
          <td>{alarmRuleCondition(rule,ruleLabels)}</td>
          <td><span className="pc-alarm-severity" data-level={rule.severity}>{severityLabel(rule)}</span></td>
          <td>{enabled?'已启用':'已停用'}{maintenanceActive&&<small>检修中</small>}{health&&<small className="pc-alarm-row-state" data-tone="uncertain">{health}</small>}</td>
          <td><div className="pc-alarm-row-actions">
            {canEditRules&&!configuration.active&&<button className="pc-control" type="button" onClick={()=>configuration.start(rule.ruleId)}>编辑</button>}
            <IconButton label={maintenanceActive?'解除规则检修':'规则检修'} icon={<Wrench size={18}/>} disabled={busy||!state||rule.sourceKind==='calculated'} onClick={()=>startShelving(record,'rule')}/>
          </div></td>
        </tr>;
      })}</tbody>
    </table></div> : <div className="pc-alarm-table pc-alarm-current-table pc-alarm-occurrence-table" tabIndex={0} role="region" aria-label="当前告警列表"><table>
      <thead><tr>{['告警','等级','告警状态','确认状态','操作'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody id="alarm-current-state-rows">{statePage.rows.map(record=>{
        const {rule,state}=record,health=alarmRuleHealth(state);
        const location=context.onLocateAlarm && alarmLocationReference(record);
        return <tr key={rule.ruleId} data-rule-id={rule.ruleId}>
          <td><strong>{alarmOccurrenceName(rule,ruleLabels)}</strong><RuleDetails rule={rule}>
            {state.occurrenceId&&<small>发生实例 {state.occurrenceId}</small>}
            {state.acknowledgedBy&&<small>确认人 {state.acknowledgedBy} · {time(state.acknowledgedTime)}</small>}
            <AlarmSourceEvidence record={record}/>
          </RuleDetails></td>
          <td><span className="pc-alarm-severity" data-level={rule.severity}>{severityLabel(rule)}</span></td>
          <td><strong className="pc-alarm-row-state" data-tone={health?'uncertain':state.active?'active':undefined}>{state.active?'告警中':'已恢复'}</strong>
            {health&&<small>{health}</small>}{state.shelvingActive&&<small>{state.shelving?.scope==='rule'?'规则检修中':'已搁置'}</small>}</td>
          <td>{state.occurrenceId?(state.acknowledged?'已确认':'未确认'):'—'}</td>
          <td><div className="pc-alarm-row-actions">
            <Tooltip content={state.acknowledged?'本次发生已确认':!state.occurrenceId?'当前没有可确认的发生':'确认本次发生'}><button type="button" className="pc-control pc-alarm-acknowledge" disabled={busy||!state.occurrenceId||state.acknowledged} onClick={()=>void acknowledge(record)}>确认</button></Tooltip>
            <button type="button" className="pc-control" disabled={busy} onClick={()=>void history(rule)}>记录</button>
            {location&&<button type="button" className="pc-control" disabled={busy} onClick={()=>context.onLocateAlarm(location,{filters:currentFilters,search:currentSearch})}>定位</button>}
            <IconButton label="搁置 / 解除" icon={<PauseCircle size={18}/>} disabled={busy||rule.sourceKind==='calculated'||!state.occurrenceId} onClick={()=>startShelving(record,'occurrence')}/>
          </div></td>
        </tr>;
      })}</tbody>
    </table></div> : <div className="pc-alarm-empty"><Bell size={24} aria-hidden="true"/><p>{listStates.length?(showingRules?'没有符合筛选条件的规则':'没有符合筛选条件的告警'):(showingRules?'暂无可查看的规则':'暂无当前告警')}</p>{listStates.length>0&&<button className="pc-control" type="button" onClick={()=>{setCurrentSearch('');setCurrentFilters(initialFilters);setRuleEnableFilter('all');}}>清除筛选</button>}</div>}
    <ListPager value={statePage} label={showingRules?'规则状态分页':'当前告警分页'} disabled={busy}/>
    </>}
    </div>
    {projectId && <>
    {shelving&&<form className="pc-alarm-editor pc-alarm-detail-panel" ref={shelvingPanel} tabIndex={-1} aria-labelledby="alarm-shelving-heading" onSubmit={saveShelving}><h3 id="alarm-shelving-heading">{shelving.scope==='rule'?'规则检修抑制':'搁置本次发生'} · {shelving.scope==='rule'?alarmRuleName(shelving.record.rule,ruleLabels):alarmOccurrenceName(shelving.record.rule,ruleLabels)}</h3><p>{shelving.scope==='rule'?'期限内覆盖本规则的新发生，抑制站内提醒与本规则告警触发的自动联动；不停止判定、记录和确认，不影响点位直接触发场景或人工控制。要求来源同步。':'仅针对本次发生，不停止判定和记录，不自动确认；新搁置要求活动且同步。'} 同一规则只保留一个当前抑制设置，提交会替换原设置，全部操作仍留审计。到期或解除不补发历史联动。</p><label>期限<select value={shelving.duration} disabled={busy} onChange={event=>setShelving(value=>({...value,id:crypto.randomUUID(),duration:event.target.value}))}><option value="0">提前解除</option><option value="900">15 分钟</option><option value="3600">1 小时</option><option value="28800">8 小时</option><option value="86400">24 小时</option></select></label><label>操作原因<textarea required maxLength={512} value={shelving.reason} disabled={busy} onChange={event=>setShelving(value=>({...value,id:crypto.randomUUID(),reason:event.target.value}))}/></label><div className="pc-alarm-actions"><button className="pc-control pc-control--primary" disabled={busy||!shelving.reason.trim()}>提交{ shelving.scope==='rule'?'检修':'搁置' }操作</button><button className="pc-control" type="button" disabled={busy} onClick={()=>setShelving(null)}>取消</button></div></form>}
    </>}
    </>}
    </section>
    <section id={historyView} className="pc-module-body pc-alarm-view" role="tabpanel" aria-labelledby={`${historyView}-tab`} hidden={view!==historyView}>
    {projectId ? <>
    <AlarmTabs items={alarmTools} value={activeTool} onChange={setActiveTool} label="历史与恢复工具" className="pc-alarm-tool-tabs"/>
    <div id="alarm-history-root" className="pc-alarm-tool" role="tabpanel" aria-labelledby="alarm-history-root-tab" hidden={activeTool!=='alarm-history-root'}>
      {selected?<section className="pc-alarm-events" ref={recordsPanel} tabIndex={-1} aria-labelledby="alarm-events-heading">
        <header className="pc-alarm-list-heading">
          <strong id="alarm-events-heading">{alarmOccurrenceName(selected,ruleLabels)} · 当前修订的记录</strong>
          <button type="button" className="pc-control" disabled={busy} onClick={()=>{setSelected(null);setEvents(null);reportTool('history')('');}}>返回历史查询</button>
        </header>
        {toolMessages.history&&<p role="status">{toolMessages.history}</p>}
        {events?events.events.length>0?<><TransitionTable rows={events.events.map(event=>({...event,rule:selected}))} labels={ruleLabels}/>
          {events.nextAfterOrdinal&&<button className="pc-control" type="button" disabled={busy} onClick={()=>void history(selected,true)}>下一页</button>}</>:<p role="status">当前修订暂无转换记录</p>:busy&&<p role="status">正在读取转换记录…</p>}
      </section>:<>
      <form className="pc-alarm-tool-form pc-alarm-history-form" onSubmit={event=>{event.preventDefault();void retainedHistory();}}>
        <div className="pc-alarm-history-fields pc-alarm-history-query">
          <div className="pc-alarm-history-point">
            <div className="pc-alarm-history-point-heading">
              <label htmlFor="alarm-history-point">{historyById?'点位编号':'告警点位'}</label>
              <button className="pc-alarm-history-point-mode" type="button" disabled={busy} onClick={toggleHistoryPointMode}>{historyById?'按名称选择':'按编号查询'}</button>
            </div>
            {historyById
              ?<input id="alarm-history-point" value={historyPoint} maxLength="64" required disabled={busy} onChange={event=>editHistory(setHistoryPoint,event.target.value.trim())}/>
              :<select id="alarm-history-point" className="pc-control" value={historyPoint} required disabled={busy||!historyPoints.length} onChange={event=>editHistory(setHistoryPoint,event.target.value)}>
                <option value="">{historyPoints.length?'选择点位':'暂无可选点位'}</option>
                {historyPoints.map(point=><option key={point.pointId} value={point.pointId}>{point.name}</option>)}
              </select>}
          </div>
          <label><span>开始时间（UTC）</span><input aria-label="历史开始时间（UTC）" type="datetime-local" step="0.001" value={historyFrom} required disabled={busy} onChange={event=>editHistory(setHistoryFrom,event.target.value)}/></label>
          <label><span>结束时间（UTC）</span><input aria-label="历史结束时间（UTC）" type="datetime-local" step="0.001" value={historyThrough} required disabled={busy} onChange={event=>editHistory(setHistoryThrough,event.target.value)}/></label>
          <button className="pc-control pc-control--primary" type="submit" disabled={busy||!validId(historyPoint)||!historyById&&!namedHistoryPoint}><MagnifyingGlass size={16} aria-hidden="true"/>查询历史告警</button>
        </div>
        <details className="pc-alarm-history-options">
          <summary><CaretDown size={14} aria-hidden="true"/>更多筛选{(historyBasis!=='processed'||historyRevision||historyRule||historyKind)&&<span>已设置</span>}</summary>
          <div className="pc-alarm-history-filters">
            <div className="pc-alarm-history-fields">
              <label><span>转换类型</span><select aria-label="历史转换类型" value={historyKind} disabled={busy} onChange={event=>editHistory(setHistoryKind,event.target.value)}><option value="">全部</option><option value="activated">发生</option><option value="recovered">恢复</option><option value="acknowledged">确认</option></select></label>
              <label><span>时间依据</span><select aria-label="历史时间依据" value={historyBasis} disabled={busy} onChange={event=>editHistory(setHistoryBasis,event.target.value)}><option value="processed">处理时间</option><option value="received">输入接收时间</option></select></label>
              <label><span>原修订编号</span><input aria-label="历史原修订 ID" value={historyRevision} maxLength="64" disabled={busy} onChange={event=>editHistory(setHistoryRevision,event.target.value.trim())}/></label>
              <label><span>规则编号</span><input aria-label="历史规则 ID" value={historyRule} maxLength="64" disabled={busy} onChange={event=>editHistory(setHistoryRule,event.target.value.trim())}/></label>
            </div>
            {historyBasis==='received'&&<p className="pc-alarm-muted">确认记录按原告警的输入接收时间筛选，实际确认时间见「处理时间」。</p>}
          </div>
        </details>
      </form>
      <p className="pc-alarm-tool-status" role="status">{toolMessages.history}</p>
      {historyPage && <div className="pc-alarm-history-result">
        <div className="pc-alarm-tool-result-bar">
          <p className="pc-alarm-muted">{ruleLabels.points.get(historyPage.pointId)?.name||'所选点位'} · 本页 {historyPage.events.length} 条记录</p>
          <Tooltip content="导出当前条件下匹配的全部保留转换，最多 64 个扫描页或 16 MiB。"><button className="pc-control" type="button" disabled={busy || !historyQuery} onClick={()=>void exportHistory()}>导出查询（JSON）</button></Tooltip>
        </div>
        {historyPage.events.length>0&&<TransitionTable rows={historyPage.events} labels={ruleLabels}/>}
        {historyPage.nextAfterOrdinal&&<button className="pc-control" type="button" disabled={busy} onClick={()=>void retainedHistory(true)}>下一页</button>}
      </div>}
      </>}
    </div>
    <div id="alarm-recovery-root" className="pc-alarm-tool" role="tabpanel" aria-labelledby="alarm-recovery-root-tab" hidden={activeTool!=='alarm-recovery-root'} data-complete="false">
      <p className="pc-alarm-tool-note"><strong>资料不完整</strong> · 缺少初始基线或完整恢复边界。重建记录仅用于历史核对。</p>
      <form className="pc-alarm-tool-form" onSubmit={event=>{event.preventDefault();void recovered();}}>
        <label><span>重建点 ID</span><input value={pointInput} maxLength="64" required disabled={busy || !projectId} onChange={event=>setPointInput(event.target.value.trim())}/></label>
        <button className="pc-control pc-control--primary" type="submit" disabled={busy || !projectId}>查询重建记录</button>
      </form>
      <p className="pc-alarm-tool-status" role="status">{toolMessages.recovery}</p>
      {recovery && <div className="pc-alarm-tool-result"><p className="pc-alarm-muted">工程 {recovery.projectId} · 稳定逻辑点 {recoveryPointId} · 当前页 {recovery.records.length} 条隔离记录 · 资料不完整</p>
        {recovery.records.length>0&&<div className="pc-alarm-table" tabIndex={0} role="region" aria-label="隔离历史重建查询结果"><table>
          <thead><tr>{['序号','缺口 / 转换','原修订','原规则 / 版本','发生实例','值 / 类型','质量','源时间','接收 / 中心观测时间','处理时间','输入标识'].map(label=><th key={label}>{label}</th>)}</tr></thead>
          <tbody>{recovery.records.map(item=><tr key={item.record.recordId} data-record-id={item.record.recordId}>
            <td>{item.ordinal}</td><td>{recoveryLabel(item.record)}<small>{item.record.gapCode || 'transition'}</small></td><td>{item.record.configRevision}</td><td>{item.record.ruleId || '原规则缺失'}<small>{item.record.ruleVersion}</small></td><td>{item.record.occurrenceId || '—'}</td><td>{pointValue(item.record.event.value)}<small>{item.record.event.value.kind}</small></td><td>{quality(item.record.event.quality)}</td><td>{time(item.record.event.sourceTime)}</td><td>{time(item.record.event.receivedTime)}</td><td>{time(item.record.processedTime)}</td><td>{item.record.event.eventId}<small>{item.record.nodeId} / {item.record.streamId} / {item.record.sequence}</small></td>
          </tr>)}</tbody>
        </table></div>}<button className="pc-control" type="button" disabled={busy || !recovery.nextAfterOrdinal} onClick={()=>void recovered(true)}>{central?'下一页':'下一页重建记录'}</button>
      </div>}
    </div>
    <div id="alarm-anchor-root" className="pc-alarm-tool" role="tabpanel" aria-labelledby="alarm-anchor-root-tab" hidden={activeTool!=='alarm-anchor-root'} data-complete="false">
      <p className="pc-alarm-tool-note"><strong>资料不完整</strong> · 边界保存原修订的可信快照，覆盖仅限 SOE。输入留存和告警消费分别计量，缺失事件仍是缺口。</p>
      <form className="pc-alarm-tool-form" onSubmit={event=>{event.preventDefault();void recoveryAnchors();}}>
        <label><span>恢复边界点 ID</span><input value={anchorInput} maxLength="64" required disabled={busy || !projectId} onChange={event=>{setAnchorInput(event.target.value.trim());setAnchors(null);setAnchorPointId('');clearReplay();}}/></label>
        <button className="pc-control pc-control--primary" type="submit" disabled={busy || !projectId}>查询恢复边界</button>
      </form>
      <p className="pc-alarm-tool-status" role="status">{toolMessages.anchors}</p>
      {anchors && <div className="pc-alarm-tool-result"><p className="pc-alarm-muted">工程 {anchors.projectId} · 稳定逻辑点 {anchorPointId} · 当前页 {anchors.anchors.length} 条边界 · SOE 专用覆盖 · 资料不完整</p>
        {anchors.anchors.length>0&&<div className="pc-alarm-table" tabIndex={0} role="region" aria-label="恢复边界查询结果"><table>
          <thead><tr>{['序号 / 边界','原修订 / 快照','声明 SOE 范围','输入持久进度','告警消费进度','原规则指纹','值 / 类型','质量','源时间','接收时间'].map(label=><th key={label}>{label}</th>)}</tr></thead>
          <tbody>{anchors.anchors.map(item=><tr key={item.anchor.anchorId} data-anchor-id={item.anchor.anchorId}>
            <td>{item.ordinal}<small>{item.anchor.anchorId}</small></td><td>{item.anchor.configRevision}<small>{item.anchor.snapshotId} / {item.anchor.nodeId}</small></td><td>[{item.anchor.eventReplayFrom}, {item.anchor.eventNextSequence})<small>{item.anchor.eventStreamId} · soeOnly</small></td><td>{anchorInputNames[item.inputStatus]}<small>下一输入序号 {item.receivedNextSequence}</small></td><td>{BigInt(item.consumerNextSequence)>=BigInt(item.anchor.eventNextSequence)?'声明范围已消费':'声明范围尚未消费'}<small>下一消费序号 {item.consumerNextSequence}</small></td><td>{item.ruleFingerprints.length?item.ruleFingerprints.map(rule=><small key={rule.ruleId}>{rule.ruleId} / {rule.ruleVersion} / {rule.sha256}</small>):'该点无原规则'}</td><td>{pointValue(item.point.value)}<small>{item.point.value.kind}</small></td><td>{quality(item.point.quality)}</td><td>{time(item.point.sourceTime)}</td><td>{time(item.point.receivedTime)}</td>
          </tr>)}</tbody>
        </table></div>}<button className="pc-control" type="button" disabled={busy || !anchors.nextAfterOrdinal} onClick={()=>void recoveryAnchors(true)}>{central?'下一页':'下一页恢复边界'}</button>
        {anchorOptions.length>0&&<form className="pc-alarm-tool-form pc-alarm-tool-followup" onSubmit={event=>{event.preventDefault();void replayAnchors();}}>
          <label><span>起始边界</span><select aria-label="起始边界" value={anchorStart?.ordinal || ''} disabled={busy} onChange={event=>{setAnchorStart(anchorOptions.find(item=>item.ordinal===event.target.value) || null);setAnchorEnd(null);setReplay(null);}}><option value="">选择起始快照</option>{anchorOptions.map(item=><option key={item.ordinal} value={item.ordinal}>{item.ordinal} · {item.anchor.snapshotId} · {item.anchor.configRevision}</option>)}</select></label>
          <label><span>结束边界</span><select aria-label="结束边界" value={anchorEnd?.ordinal || ''} disabled={busy || !anchorStart} onChange={event=>{setAnchorEnd(anchorOptions.find(item=>item.ordinal===event.target.value) || null);setReplay(null);}}><option value="">选择结束快照</option>{anchorOptions.map(item=><option key={item.ordinal} value={item.ordinal} disabled={!compatibleReplayAnchors(anchorStart,item)}>{item.ordinal} · {item.anchor.snapshotId} · {item.anchor.configRevision}</option>)}</select></label>
          <button className="pc-control pc-control--primary" type="submit" disabled={busy || !compatibleReplayAnchors(anchorStart,anchorEnd)}>隔离核对</button>
        </form>}
      </div>}
      {replay && <div id="alarm-anchor-replay-report" className="pc-alarm-tool-result" data-complete="false" data-installable="false">
        <h3>双边界隔离核对报告</h3><p className="pc-alarm-muted">SOE 专用覆盖 · 资料不完整 · 不可安装当前状态。原修订 {replay.configRevision}，核对 [{replay.start.eventNextSequence}, {replay.end.eventNextSequence})，停止于 {replay.checkedNextSequence}，目标点输入 {replay.pointInputCount} 条；处理时间 {time(replay.processedTime)}。</p>
        <p>点证据核对：{replayComparisonNames[replay.pointComparison.comparison]}</p>
        <div className="pc-alarm-table"><table>
          <thead><tr>{['起止 / 候选证据','来源代次 / 绑定','值 / 类型','质量','源时间','接收时间'].map(label=><th key={label}>{label}</th>)}</tr></thead>
          <tbody>{[['起始快照',replay.start.point],['隔离候选',replay.pointComparison.candidate],['结束快照',replay.end.point]].map(([label,point])=><tr key={label}><td>{label}<small>{label==='起始快照'?replay.start.snapshotId:label==='结束快照'?replay.end.snapshotId:'按区间输入重算'}</small></td><td>{point?.sourceGeneration || '—'}<small>{point?.bindingId || '—'} / {point?.channelId || '—'}</small></td><td>{pointValue(point?.value)}<small>{point?.value.kind || '未确定'}</small></td><td>{quality(point?.quality)}</td><td>{time(point?.sourceTime)}</td><td>{time(point?.receivedTime)}</td></tr>)}</tbody>
        </table></div>
        <div className="pc-alarm-table"><table>
          <thead><tr>{['原规则 / 版本','原条件','基线条件','候选条件','终点条件','核对'].map(label=><th key={label}>{label}</th>)}</tr></thead>
          <tbody>{replay.rules.map(item=><tr key={item.ruleId}><td>{item.ruleId} / {item.ruleVersion}<small>{item.sha256}</small></td><td>{severityLabel(item.rule)} · {ruleCondition(item.rule)}<small className="pc-alarm-guidance">{item.rule.guidance}</small></td><td>{replayConditionNames[item.baselineCondition]}</td><td>{replayConditionNames[item.candidateCondition]}</td><td>{replayConditionNames[item.endCondition]}</td><td>{replayComparisonNames[item.comparison]}</td></tr>)}</tbody>
        </table></div>
        <h4>归档规则状态</h4><p className="pc-alarm-muted">起止检查点是同步后的精确基线，冻结时同步位不授予当前资格。计时在同步时清除并可由快照点时标重新建立，不能解释为断线前计时被保留。延时规则仍缺少持续输入覆盖。</p>
        <div className="pc-alarm-table"><table><thead><tr>{['原规则 / 版本','起始冻结状态','隔离候选摘要','终点冻结状态'].map(label=><th key={label}>{label}</th>)}</tr></thead><tbody>{replay.rules.map(item=><tr key={item.ruleId} data-checkpoint-rule-id={item.ruleId}><td>{item.ruleId} / {item.ruleVersion}</td><td><CheckpointEvidence checkpoint={item.startCheckpoint}/></td><td><p>{summaryLabel(item.candidateState)}</p>{item.candidateState && <><small>发生 {item.candidateState.occurrenceId || '—'}</small><small>确认 {item.candidateState.acknowledgedBy || '—'} / {item.candidateState.acknowledgementId || '—'} · {time(item.candidateState.acknowledgedTime)}</small><small>{pendingLabel(item.candidateState)}</small></>}</td><td><CheckpointEvidence checkpoint={item.endCheckpoint}/></td></tr>)}</tbody></table></div>
        <h4>明确缺口</h4>{replay.gaps.length?<div className="pc-alarm-table"><table><thead><tr><th>缺口</th><th>原规则</th><th>序号范围</th></tr></thead><tbody>{replay.gaps.map((gap,index)=><tr key={`${gap.code}-${gap.ruleId}-${index}`}><td>{checkpointReplayGapNames[gap.code] || gap.code}<small>{gap.code}</small></td><td>{gap.ruleId || '目标点输入证据'}</td><td>[{gap.fromSequence}, {gap.toSequence})</td></tr>)}</tbody></table></div>:<p>声明区间未发现额外缺口，仍不表示全部输入完整。</p>}
        <h4>隔离转换</h4><div className="pc-alarm-table"><table>
          <thead><tr>{['转换 / 原规则','发生身份 / 起源','输入序号 / ID','值 / 类型','质量','源时间','接收时间'].map(label=><th key={label}>{label}</th>)}</tr></thead>
          <tbody>{replay.transitions.map(item=><tr key={item.recordId} data-transition-id={item.recordId}><td>{item.transition==='activated'?'区间激活':'区间恢复'} · {item.ruleId}<small>{item.recordId}</small></td><td>{item.occurrenceId}<small>{({snapshot:'起始快照已有异常',checkpoint:'起始检查点的真实发生',event:'区间事件激活'})[item.occurrenceOrigin]}</small></td><td>{item.event.sequence}<small>{item.event.eventId}</small></td><td>{pointValue(item.event.value)}<small>{item.event.value.kind}</small></td><td>{quality(item.event.quality)}</td><td>{time(item.event.sourceTime)}</td><td>{time(item.event.receivedTime)}</td></tr>)}</tbody>
        </table></div>
      </div>}
    </div>
    <div id="alarm-observation-root" className="pc-alarm-tool" role="tabpanel" aria-labelledby="alarm-observation-root-tab" hidden={activeTool!=='alarm-observation-root'}>
      <ObservationRecoveryPanel context={context} projectId={projectId} nodes={[...new Set((page?.states||[]).map(record=>record.rule.nodeId).filter(Boolean))]}/>
    </div>
    </> : <p className="pc-alarm-tool-note">工程上下文尚未就绪，暂时无法查询。</p>}
    </section>
  </section>;
}
