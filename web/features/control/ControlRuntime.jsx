import {equipmentControlTargets} from './equipment-scope.mjs';
import {controlIntentTargets,intentTargetSelection} from './intent.mjs';
import {SceneRuntime} from './SceneRuntime.jsx';
import {ControlInvestigation} from './ControlInvestigation.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {ArrowClockwise,CaretDown,ClipboardText,MagnifyingGlass} from '@phosphor-icons/react';
import {createControlClient} from './client.mjs';
import {actionLabels,parameterLabels,validId,initialParameter,parameterText,validateParameterForTarget,commandActions,supportsControlMode,canRequestControl,uncertainError} from './model.mjs';
import {reasonLabels,commandStatusLabel,resultLabel,feedbackPolicyLabel,feedbackResultNotice,executionModeLabel,engineeringUnitLabel} from './presentation.mjs';
import {readPendingCommand,persistPendingCommand,clearPendingCommand} from './pending.mjs';
import {UnknownCommand,ControlConfirmation,ControlNotice} from './ControlUI.jsx';
import {valueLabel} from '../data/model.mjs';
import {qualityLabel,formatPointTime} from '../screens/presentation.mjs';
import './control.css';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {createControlRequest} from './submission.mjs';

const commandPriority={awaiting_approval:0,result_unknown:1};
const recordFilters=[['','最近记录'],['awaiting_approval','待审批'],['result_unknown','结果未知']];

export function ControlRuntime({context,linkage=false,equipmentId='',intent=null,sceneId='',sceneEquipmentIds}){
  const recordsOnly=!!context.recordsOnly;
  const standalone=!linkage&&!equipmentId;
  const title=recordsOnly?'控制记录与审批':linkage?'联动方案与执行记录':'控制与操作';
  const initialMessage=recordsOnly||context.business==='central'?'':'选择工程后核对已发布控制目标与命令。';
  const [projectId,setProjectId]=useState(context.projectId || ''),[input,setInput]=useState(context.projectId || ''),[page,setPage]=useState(null),[selected,setSelected]=useState(''),[parameter,setParameter]=useState({type:'none',value:''});
  const [sceneRefresh,setSceneRefresh]=useState(0);
  const [commandStatus,setCommandStatus]=useState('');
  const [recordsState,setRecordsState]=useState('idle');
  const recordsStateRef=useRef(recordsState);recordsStateRef.current=recordsState;
  const [commands,setCommands]=useState([]),[commandId,setCommandId]=useState(''),[active,setActive]=useState(null),[observation,setObservation]=useState(null),[observationNote,setObservationNote]=useState(''),[confirmation,setConfirmation]=useState(null);
  const [pending,setPending]=useState(()=>readPendingCommand({...context,projectId:context.projectId || ''})),[busy,setBusy]=useState(false),[message,setMessage]=useState(initialMessage),[foreground,setForeground]=useState(!globalThis.document?.hidden);
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null),busyRef=useRef(false),confirmationRef=useRef(null),activeRef=useRef(active),scopeRef=useRef(projectId),visibleRef=useRef(false);callbacks.current=context;busyRef.current=busy;confirmationRef.current=confirmation;activeRef.current=active;
  const visible=!!context.visible && foreground,preview=!!context.preview,scope={...context,projectId};visibleRef.current=visible;
  const client=useMemo(()=>createControlClient({...context,projectId}),[projectId,context.csrfToken]);
  const intentKey=JSON.stringify(intent);
  const intentRef=useRef(intent);intentRef.current=intent;
  const recordSearch=useRef(null),recordDetails=useRef(null);
  const visibleTargets=recordsOnly?[]:controlIntentTargets(equipmentControlTargets(page?.targetSet.targets,equipmentId),intent,{projectId,revisionId:context.revisionId});
  const visibleCommands=recordsOnly
    ?commands.filter(command=>!commandStatus||command.status===commandStatus)
      .sort((left,right)=>(commandPriority[left.status]??2)-(commandPriority[right.status]??2))
    :equipmentId?commands.filter(command=>command.target.equipmentId===equipmentId):commands;
  const target=visibleTargets?.find(item=>item.targetId===selected),runtime=page?.runtime.find(item=>item.targetId===selected);
  const eligible=!recordsOnly&&canRequestControl(page,target,runtime,preview);
  useEffect(()=>subscribeAuthorityInvalidation(()=>{serial.current++;controller.current?.abort();busyRef.current=false;setBusy(false);setPage(null);setCommands([]);setActive(null);setObservation(null);setConfirmation(null);setRecordsState('error');setMessage(recordsOnly?'授权范围已变化，请重新读取控制记录。':'授权范围已变化，请重新读取目标与原命令。');}),[recordsOnly]);
  useEffect(()=>{const change=()=>setForeground(!globalThis.document.hidden);globalThis.document?.addEventListener('visibilitychange',change);return()=>globalThis.document?.removeEventListener('visibilitychange',change);},[]);
  useEffect(()=>{if(typeof context.projectId==='string' && context.projectId!==scopeRef.current){setProjectId(context.projectId);setInput(context.projectId);}},[context.projectId]);
  useEffect(()=>{
    serial.current++;controller.current?.abort();scopeRef.current=projectId;busyRef.current=false;setBusy(false);setPage(null);setCommands([]);setActive(null);setCommandId('');setSelected('');setObservation(null);setConfirmation(null);setPending(readPendingCommand({...callbacks.current,projectId}));setRecordsState('idle');setMessage(initialMessage);
    if(projectId && visible && !preview)void refresh();
  },[client,context.actorUserId,equipmentId,intentKey,initialMessage]);
  useEffect(()=>{
    if(!visible){serial.current++;controller.current?.abort();setBusy(false);setPage(null);setCommands([]);setActive(null);setObservation(null);setConfirmation(null);setRecordsState('idle');return;}
    if(projectId && !preview)void refresh();
    const timer=setInterval(()=>{if(projectId && !preview && !busyRef.current && !confirmationRef.current)void refresh(true);},10000);
    return()=>clearInterval(timer);
  },[visible,client,preview,equipmentId,recordsOnly]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();},[]);
  useEffect(()=>{
    setObservation(null);setObservationNote('');if(!visible || !target || preview)return;
    let stopped=false,inflight=false;const abort=new AbortController();
    async function read(){if(stopped || inflight)return;inflight=true;try{const state=await client.latest(target,abort.signal);if(!stopped){setObservation(state);setObservationNote(state.configRevision===page.targetSet.revisionId?'':'此读值来自其他运行修订，仅供核查。');}}catch(error){if(!stopped){setObservation(null);setObservationNote(error.status===403?'当前未获此点的实时展示授权。':error.status===404?'此点尚无可信实时观测。':'实时展示暂不可用，请重新核查。');if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{inflight=false;}}
    void read();const timer=setInterval(()=>void read(),5000);return()=>{stopped=true;clearInterval(timer);abort.abort();};
  },[client,target?.targetId,page?.targetSet.revisionId,visible,preview]);
  useEffect(()=>{
    if(!active || !visible || preview)return;let count=0;
    const timer=setInterval(()=>{if(count>=60){clearInterval(timer);return;}if(busyRef.current || confirmationRef.current)return;if(['protocol_completed','feedback_verified','rejected','expired','cancelled','result_unknown'].includes(activeRef.current?.status)){clearInterval(timer);return;}count++;void lookup(active.commandId,true);},2000);
    return()=>clearInterval(timer);
  },[active?.commandId,visible,client,preview]);
  useEffect(()=>{if(recordsOnly&&active?.commandId)recordDetails.current?.focus();},[recordsOnly,active?.commandId]);
  useEffect(()=>{if(visibleRef.current&&projectId&&!preview)void refresh();},[context.refreshVersion,context.revisionId]);
  function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);busyRef.current=true;return ++serial.current;}
  function failure(error){if(error.status===401)callbacks.current.onSessionExpired?.();if(error.status===403){setPage(null);setCommands([]);setActive(null);setObservation(null);setConfirmation(null);setRecordsState('error');}setMessage(error.message || '请求未完成，请重新核验。');}
  function installCommand(command,updateSearch=true){setActive(command);if(updateSearch)setCommandId(command.commandId);setCommands(items=>[command,...items.filter(item=>item.commandId!==command.commandId)].slice(0,100));}
  async function refresh(quiet=false){
    if(!quiet)setSceneRefresh(value=>value+1);
    if(!visibleRef.current || !validId(projectId) || preview || busyRef.current)return;
    const n=begin(),{signal}=controller.current;
    try{
      const [published,list]=await Promise.all([
        client.published(signal,equipmentId,!!linkage&&!equipmentId).catch(error=>{
          if(!recordsOnly||error.status===401)throw error;
          return null;
        }),
        client.commands('',signal),
      ]);
      if(n!==serial.current)return;
      if(callbacks.current.revisionId&&published&&published.targetSet.revisionId!==callbacks.current.revisionId)throw new Error('控制目录与辅控页面运行修订不一致，请刷新工程。');
      setPage(published);setCommands(list);
      if(recordsOnly){
        if(!quiet||recordsStateRef.current==='error')setMessage('');
        setRecordsState('ready');
        return;
      }
      const requested=intentRef.current,targets=controlIntentTargets(equipmentControlTargets(published.targetSet.targets,equipmentId),requested,{projectId,revisionId:callbacks.current.revisionId});
      setSelected(previous=>intentTargetSelection(targets,previous,requested));
      if(!quiet)setMessage(requested&&!targets.length?'当前设备没有与所选操作匹配的已发布目标，请在工程配置中明确绑定并发布。':requested&&targets.length>1?'此操作有多个已发布目标，请明确选择本次目标。':published.enabled?(published.simulationOnly?'已读取当前已发布目标与命令；仅能申请模拟控制。':'协议控制已显式启用，请核对目标执行方式。'):'控制能力默认关闭，可查询已发布目标和原命令。');
    }catch(error){
      if(n===serial.current){setPage(null);setCommands([]);setActive(null);setRecordsState('error');failure(error);}
    }finally{
      if(n===serial.current){setBusy(false);busyRef.current=false;}
    }
  }
  async function lookup(id=commandId,quiet=false){if(!validId(id) || preview || !visibleRef.current || busyRef.current)return;const n=begin();try{const [command]=await client.commands(id,controller.current.signal);if(n!==serial.current)return;installCommand(command,!recordsOnly||!quiet);if(pending?.commandId===id){clearPendingCommand(scope,id);setPending(null);}if(!quiet)setMessage(recordsOnly?'已查询原命令。':'已按原命令 ID 读取持久状态；不会重发设备动作。');}catch(error){if(n===serial.current){if(error.status===404)setMessage('尚无此原命令的提交证据，受理结果仍待核验；请稍后查询。');else failure(error);}}finally{if(n===serial.current){setBusy(false);busyRef.current=false;}}}
  function chooseTarget(id){const next=visibleTargets.find(item=>item.targetId===id);if(!next)return;setSelected(id);setParameter(next?initialParameter(next):{type:'none',value:''});setConfirmation(null);}
  useEffect(()=>{if(target)setParameter(initialParameter(target));},[target?.targetId,target?.parameterType,target?.minimum,target?.maximum]);
  function prepare(){if(busy || pending || !eligible)return;const error=validateParameterForTarget(parameter,target);if(error){setMessage(error);return;}setConfirmation({action:'create',target:structuredClone(target),request:createControlRequest(projectId,page,target,runtime,parameter)});}
  function prepareAction(action,command){if(busy || pending || preview)return;const available=commandActions(command,context.actorUserId,page?.enabled&&supportsControlMode(page,command.target));if(!available[action])return;setConfirmation({action,command:structuredClone(command)});}
  async function commit(){
    if(!confirmation || busy || pending || preview || !visible)return;const saved=confirmation;
    if(saved.action==='create' && (!eligible || saved.request.configRevision!==page.targetSet.revisionId || saved.request.targetId!==selected || saved.request.sourceGeneration!==runtime.sourceGeneration || JSON.stringify(saved.target)!==JSON.stringify(target) || Date.parse(saved.request.deadline)<=Date.now())){setConfirmation(null);setMessage('目标状态、运行版本、来源代次或期限已变化，请重新核对申请。');return;}
    const id=saved.action==='create'?saved.request.commandId:saved.command.commandId;
    if(!persistPendingCommand(scope,id)){setPending(readPendingCommand(scope));setMessage('无法保留原命令 ID，请核对浏览器会话存储后继续。');return;}
    setPending({projectId,actorUserId:context.actorUserId,commandId:id});setCommandId(id);const n=begin();
    try{const command=saved.action==='create'?await client.create(saved.request,controller.current.signal):await client.action(saved.action,id,saved.command.rowVersion,controller.current.signal);if(n===serial.current){clearPendingCommand(scope,id);setPending(null);setConfirmation(null);installCommand(command);setMessage(`${commandStatusLabel(command)}。发送与结果继续按原命令核验。`);}}
    catch(error){if(!uncertainError(error)){clearPendingCommand(scope,id);if(n===serial.current){setPending(null);setConfirmation(null);failure(error);}}else if(n===serial.current){setConfirmation(null);setMessage('本次操作受理结果未知。保留原命令 ID，请查询原命令。');}}
    finally{if(n===serial.current){setBusy(false);busyRef.current=false;}}
  }
  function chooseProject(event){
    event.preventDefault();
    if(busy || pending || confirmation || preview)return;
    if(!validId(input)){setMessage('请输入有效工程 ID。');return;}
    if(recordsOnly)event.currentTarget.closest('details')?.removeAttribute('open');
    if(input===projectId)void refresh();else{setProjectId(input);callbacks.current.onProjectChanged?.(input);}
  }
  const available=commandActions(active,context.actorUserId,page?.enabled&&supportsControlMode(page,active?.target),preview),shownTarget=confirmation?.target || confirmation?.command?.target,shownParameter=confirmation?.request?.parameter || confirmation?.command?.parameter;
  const projectFormDisabled=busy||!!pending||!!confirmation||preview;
  const emptyTitle=!projectId?'请选择工程':preview?'预览中无法读取控制记录':recordsState==='idle'?'正在读取控制记录…':recordsState==='error'?'读取控制记录失败':commandStatus==='awaiting_approval'?'暂无待审批命令':commandStatus==='result_unknown'?'暂无结果未知的命令':'暂无控制记录';
  const recordsEmpty=recordsOnly&&!visibleCommands.length;
  return <section className={`pc-control-panel${standalone?' pc-module-page':''}${recordsOnly?' pc-control-records':''}`} aria-label={recordsOnly||linkage?title:'运行控制与操作'}>
    {recordsOnly?<header className="pc-control-records-header pc-module-header">
      <div>
        <div className="pc-control-records-title">
          <h2>{title}</h2>
          {recordsState==='ready'&&!page?.enabled&&<span className="pc-control-badge">{page?'审批未启用':'审批暂不可用'}</span>}
        </div>
        <p>发起设备操作请进入设备详情。</p>
      </div>
      <div className="pc-control-records-actions">
        <details className="pc-control-records-project" open={!projectId||undefined}>
          <summary>切换工程<CaretDown size={14} aria-hidden="true"/></summary>
          <form onSubmit={chooseProject}>
            <label>工程 ID<input value={input} maxLength="64" disabled={projectFormDisabled} onChange={event=>setInput(event.target.value.trim())}/></label>
            <button type="submit" disabled={projectFormDisabled||!validId(input)}>读取</button>
          </form>
        </details>
        <button type="button" disabled={busy||!projectId||preview||!!confirmation} onClick={()=>void refresh()}>
          <ArrowClockwise size={16} aria-hidden="true"/>刷新
        </button>
      </div>
    </header>:<div className={standalone?"pc-control-heading pc-module-header":"pc-control-heading"}>
        {context.business!=='central'&&<div><h2>{title}</h2><p>按已发布目标申请控制，查询命令全过程与未知结果。</p></div>}
        <button type="button" disabled={busy||!projectId||preview} onClick={()=>void refresh()}>刷新目标与命令</button>
      </div>}
    <div className={standalone?"pc-module-body pc-module-body--inset":"pc-module-content-inline"}>
    {!recordsOnly&&<>
      <ControlNotice enabled={!!page?.enabled} simulationOnly={page?.simulationOnly!==false} preview={preview}/>
      {!linkage&&!equipmentId&&<form className="pc-control-query" onSubmit={chooseProject}><label><span>工程 ID</span><input aria-label="控制工程 ID" value={input} maxLength="64" disabled={busy||!!pending||!!confirmation} onChange={event=>setInput(event.target.value.trim())}/></label><button type="submit" disabled={projectFormDisabled}>读取工程</button></form>}
      {message&&<p role="status">{message}</p>}
    </>}
    {intent&&<p className="pc-control-intent" role="status">所选操作：{intent.label||actionLabels[intent.action]||'待核对'} · {intent.equipmentId}。仅列出此设备对应的已发布动作，提交前仍需确认。</p>}
    {pending && <UnknownCommand commandId={pending.commandId} busy={busy || preview} onVerify={()=>void lookup(pending.commandId)}/>}
    {page && !linkage && !recordsOnly && <><div className="pc-control-meta"><span>{visibleTargets.length} 个获授权目标</span><span>{page.simulationOnly?'模拟执行环境':'协议控制已启用'}</span></div><div className="pc-control-layout"><aside className="pc-control-target-list" aria-label="已发布控制目标">{visibleTargets.map(item=><button type="button" key={item.targetId} data-target-id={item.targetId} aria-pressed={selected===item.targetId} disabled={busy || !!confirmation} onClick={()=>chooseTarget(item.targetId)}><strong>{actionLabels[item.action]} · {item.equipmentId || item.pointId}</strong><span hidden>{item.targetId}</span><small>{item.approvalRequired?'另一身份审批':'直接授权'} · {item.enabled?'已启用':'已停用'}</small></button>)}{!visibleTargets.length && <p className="pc-control-muted">{equipmentId?'当前设备没有获授权的已发布控制目标。':'当前版本尚无控制目标。'}</p>}</aside><div>{target && <><h3>{actionLabels[target.action]} · {target.equipmentId || target.pointId}</h3><dl className="pc-control-summary"><dt>逻辑点 / 节点</dt><dd>{target.pointId} / {target.nodeId}</dd><dt>当前执行条件</dt><dd>{runtime?.current?'服务端当前观测有效':'当前不可执行'}<small>{reasonLabels[runtime?.reasonCode] || (target.enabled?'每次提交仍由服务端重新核验':'目标已停用')}</small></dd><dt>命令方式</dt><dd>{executionModeLabel(target)}</dd><dt>反馈策略</dt><dd>{feedbackPolicyLabel(target)}<small>{feedbackResultNotice(target)}</small></dd><dt>审批策略</dt><dd>{target.approvalRequired?'必须由另一身份审批':'当前目标不要求双人审批'}</dd></dl>
      <details className="pc-control-advanced"><summary>高级绑定</summary><dl className="pc-control-summary"><dt>目标 ID</dt><dd>{target.targetId}</dd><dt>目标绑定 ID</dt><dd>{target.targetBindingId}</dd><dt>已发布修订</dt><dd>{page.targetSet.revisionId}</dd><dt>目标集版本</dt><dd>{page.targetSet.rowVersion}</dd><dt>来源代次</dt><dd>{runtime?.sourceGeneration || '待同步'}</dd><dt>执行代次</dt><dd>{runtime?.executionGeneration || '待同步'}</dd><dt>原始原因码</dt><dd>{runtime?.reasonCode || '—'}</dd></dl></details>
      <div className="pc-control-state"><span className="pc-control-muted">实时读值（独立点读取授权）</span><strong>{observation?.point?valueLabel(observation.point.value):'—'}</strong><p>{observation?.point?`${observation.availability==='current'?'当前观测':'陈旧观测'} · ${qualityLabel(observation.point.quality)}`:observation?.coverage?'缺少当前可用采集值':'尚无已授权实时展示'}</p>{observation?.point && <small>源时间 {formatPointTime(observation.point.sourceTime)}<br/>接收时间 {formatPointTime(observation.point.receivedTime)}</small>}{observationNote && <p className="pc-control-muted">{observationNote}</p>}</div>
      <div className="pc-control-fields"><label><span>参数类型</span><input readOnly value={parameterLabels[target.parameterType]}/></label>{target.parameterType==='boolean'?<label><span>设定值</span><select value={parameter.value} disabled={busy || !!pending || !!confirmation} onChange={event=>setParameter({type:'boolean',value:event.target.value})}><option value="false">false / 假</option><option value="true">true / 真</option></select></label>:target.parameterType==='enum'?<label><span>选择档位或模式</span><select value={parameter.value} disabled={!target.enabled||busy||!!pending||!!confirmation} onChange={event=>setParameter({type:'enum',value:event.target.value})}><option value="">请选择</option>{target.operation.choices.map(choice=><option key={choice.code} value={choice.code}>{choice.label}（{choice.wireValue}）</option>)}</select></label>:target.parameterType!=='none'?<label><span>设定值 · {target.minimum} ～ {target.maximum}{engineeringUnitLabel(target)&&' '+engineeringUnitLabel(target)}{target.operation?.step&&' · 步长 '+target.operation.step}</span><input value={parameter.value} maxLength="64" disabled={busy || !!pending || !!confirmation} onChange={event=>setParameter({type:target.parameterType,value:event.target.value})}/></label>:null}</div><button type="button" className="pc-control-primary" disabled={busy || !!pending || !eligible} onClick={prepare}>核对并申请{target.executionMode==='simulation'?'模拟':'协议'}{actionLabels[target.action]}</button></>}</div></div></>}
    {!recordsOnly&&!equipmentId&&<SceneRuntime context={{...context,projectId,visible,refreshVersion:JSON.stringify([context.refreshVersion,sceneRefresh])}} blocked={!!pending} onPendingChange={setPending} page={page} sceneId={sceneId} equipmentIds={sceneEquipmentIds} onCommand={installCommand}/>}
    {recordsOnly?<div className="pc-control-records-toolbar">
      <div className="pc-control-records-filters" role="group" aria-label="记录状态">
        {recordFilters.map(([id,label])=><button key={id} type="button" aria-pressed={commandStatus===id} onClick={()=>setCommandStatus(id)}>{label}</button>)}
      </div>
      <form className="pc-control-records-search" role="search" aria-label="查询控制命令" onSubmit={event=>{event.preventDefault();void lookup();}}>
        <MagnifyingGlass size={16} aria-hidden="true"/>
        <input ref={recordSearch} aria-label="命令 ID" placeholder="输入命令 ID" value={commandId} maxLength="64"
          autoComplete="off" spellCheck={false} disabled={!!confirmation} onChange={event=>setCommandId(event.target.value.trim())}/>
        <button type="submit" disabled={busy||!validId(commandId)||!projectId||preview||!!confirmation}>查询</button>
      </form>
    </div>:<form className="pc-control-query" onSubmit={event=>{event.preventDefault();void lookup();}}>
      <label><span>命令 ID</span><input aria-label="查询控制命令 ID" value={commandId} maxLength="64" disabled={busy||!!confirmation} onChange={event=>setCommandId(event.target.value.trim())}/></label>
      <button type="submit" disabled={busy||!validId(commandId)||!projectId||preview}>查询命令</button>
    </form>}
    {recordsOnly&&message&&(!recordsEmpty||recordsState!=='error')&&<p className="pc-control-records-message" role="status">{message}</p>}
    {recordsEmpty?<div className="pc-control-records-empty" role="status">
      <ClipboardText size={28} aria-hidden="true"/>
      <strong>{emptyTitle}</strong>
      {recordsState==='error'&&message&&<p>{message}</p>}
    </div>:<div className="pc-control-table"><table>
      <thead><tr>{['发起者','目标 / 动作','参数','当前阶段','更新时间','操作'].map(label=><th key={label} scope="col">{label}</th>)}</tr></thead>
      <tbody>{visibleCommands.map(command=><tr key={command.commandId} data-command-id={command.commandId} data-selected={recordsOnly&&active?.commandId===command.commandId||undefined}>
        <td>{command.actor.actorId}</td>
        <td>{command.target.equipmentId||command.target.pointId}<small>{actionLabels[command.target.action]}</small></td>
        <td>{parameterText(command.parameter)}{engineeringUnitLabel(command.target)&&' '+engineeringUnitLabel(command.target)}</td>
        <td><span className="pc-control-badge" data-state={command.status}>{commandStatusLabel(command)}</span>{command.archived&&<small>归档历史 · 无执行资格</small>}</td>
        <td><time dateTime={command.updatedAt}>{recordsOnly?command.updatedAt.replace('T',' '):command.updatedAt}</time></td>
        <td><button type="button" disabled={busy} onClick={()=>installCommand(command,!recordsOnly)}>详情</button></td>
      </tr>)}{!visibleCommands.length&&<tr><td colSpan="6" className="pc-control-muted">尚未读取获授权命令。</td></tr>}</tbody>
    </table></div>}
    {active && <div className="pc-control-state" ref={recordsOnly?recordDetails:undefined} tabIndex={recordsOnly?-1:undefined}>
      <div className={recordsOnly?'pc-control-records-detail-header':undefined}>
        <h3>原命令查证</h3>
        {recordsOnly&&<button type="button" disabled={busy||!!confirmation} onClick={()=>{setActive(null);recordSearch.current?.focus();}}>返回记录</button>}
      </div><span className="pc-control-badge" data-state={active.status}>{commandStatusLabel(active)}</span><dl className="pc-control-summary"><dt>设备 / 点位目标</dt><dd>{active.target.equipmentId || active.target.pointId}<small>{active.target.equipmentId?`逻辑点 ${active.target.pointId} · `:''}负责节点 {active.target.nodeId}</small></dd><dt>动作与参数</dt><dd>{actionLabels[active.target.action]} · {parameterText(active.parameter)}{engineeringUnitLabel(active.target)&&' '+engineeringUnitLabel(active.target)}</dd><dt>命令方式</dt><dd>{executionModeLabel(active.target)}</dd><dt>发起者 / 审批者</dt><dd>{active.actor.actorId} / {active.approver.actorId || '尚无审批'}</dd><dt>期限（UTC）</dt><dd>{active.deadline}</dd><dt>结果</dt><dd>{resultLabel(active)}</dd></dl><details className="pc-control-advanced"><summary>高级查证</summary><dl className="pc-control-summary"><dt>命令 ID</dt><dd>{active.commandId}</dd><dt>完整目标 ID</dt><dd>{active.target.targetId}</dd><dt>目标绑定 ID</dt><dd>{active.target.targetBindingId}</dd><dt>运行修订 / 来源代次</dt><dd>{active.target.configRevision} / {active.target.sourceGeneration}</dd><dt>请求内容摘要</dt><dd>{active.requestSha256}</dd><dt>状态版本 / 执行代次</dt><dd>{active.rowVersion} / {active.executionGeneration}</dd><dt>原始原因码</dt><dd>{active.reasonCode || '—'}</dd></dl></details><div className="pc-control-actions"><button type="button" disabled={busy || preview} onClick={()=>void lookup(active.commandId)}>查证原命令</button><button type="button" disabled={busy || !!pending || !available.approve} onClick={()=>prepareAction('approve',active)}>核对并审批</button><button type="button" disabled={busy || !!pending || !available.cancel} onClick={()=>prepareAction('cancel',active)}>取消未发送命令</button></div><p className="pc-control-muted">进入发送准备后只能查证。协议回执与独立反馈分开；反馈匹配不证明命令与设备动作的因果。</p></div>}
    {active&&<ControlInvestigation key={active.commandId} context={{...context,projectId,visible,refreshVersion:JSON.stringify([context.refreshVersion,sceneRefresh])}} command={active} capabilities={page?.capabilities}/>}
    {confirmation && <ControlConfirmation title={confirmation.action==='create'?(shownTarget.executionMode==='protocol'?'确认协议控制申请':'确认模拟控制申请'):confirmation.action==='approve'?'确认审批此命令':'确认取消未发送命令'} busy={busy} onClose={()=>setConfirmation(null)} onConfirm={()=>void commit()} confirmLabel={confirmation.action==='create'?'确认申请':confirmation.action==='approve'?'确认审批':'确认取消'}><p>请核对以下完整内容。确认后由服务端重新检查权限、数据质量、版本和期限。</p><dl className="pc-control-summary"><dt>工程</dt><dd>{projectId}</dd><dt>设备 / 点位目标</dt><dd>{shownTarget.equipmentId || shownTarget.pointId}<small>逻辑点 {shownTarget.pointId} · 负责节点 {shownTarget.nodeId}</small></dd><dt>动作 / 类型化参数</dt><dd>{actionLabels[shownTarget.action]} / {parameterLabels[shownParameter.type]} / {parameterText(shownParameter)}{engineeringUnitLabel(shownTarget)&&' '+engineeringUnitLabel(shownTarget)}</dd><dt>命令方式</dt><dd>{executionModeLabel(shownTarget)}</dd><dt>反馈策略</dt><dd>{feedbackPolicyLabel(shownTarget)}<small>{feedbackResultNotice(shownTarget)}</small></dd><dt>审批策略</dt><dd>{shownTarget.approvalRequired?'另一身份审批':'直接授权'}</dd><dt>已发布修订</dt><dd>{confirmation.request?.configRevision || shownTarget.configRevision}</dd><dt>来源代次</dt><dd>{confirmation.request?.sourceGeneration || shownTarget.sourceGeneration}</dd><dt>期限（UTC）</dt><dd>{confirmation.request?.deadline || confirmation.command.deadline}</dd><dt>执行环境</dt><dd>{shownTarget.executionMode==='protocol'?'IEC104 协议执行（授权和审批通过后才可发送）':'模拟执行器'}</dd>{shownTarget.protocolControl&&<><dt>命令通道 / 公共地址 / IOA</dt><dd>{shownTarget.protocolControl.channelId} / {shownTarget.protocolControl.commonAddress} / {shownTarget.protocolControl.ioa}</dd>{shownTarget.protocolControl.typeId===50?<><dt>协议命令类型</dt><dd>TI50 短浮点设定值</dd></>:<><dt>命令电平</dt><dd>{shownTarget.protocolControl.close?'1 / 合':'0 / 分'}</dd></>}</>}{confirmation.command && <><dt>发起者</dt><dd>{confirmation.command.actor.actorId}</dd></>}</dl><details className="pc-control-advanced"><summary>高级确认信息</summary><dl className="pc-control-summary"><dt>目标 ID</dt><dd>{shownTarget.targetId}</dd><dt>目标绑定 ID</dt><dd>{shownTarget.targetBindingId}</dd><dt>命令 ID</dt><dd>{confirmation.request?.commandId || confirmation.command.commandId}</dd>{confirmation.command && <><dt>原请求摘要</dt><dd>{confirmation.command.requestSha256}</dd><dt>状态版本</dt><dd>{confirmation.command.rowVersion}</dd></>}</dl></details>{confirmation.action==='approve' && <p>审批绑定原命令内容；发起者与审批者必须不同。审批后尚未发送的命令仍会重新核权。</p>}</ControlConfirmation>}
    </div>
  </section>;
}
