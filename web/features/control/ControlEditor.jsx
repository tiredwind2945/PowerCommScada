import {ProtocolEditor} from './ProtocolEditor.jsx';
import {FeedbackEditor} from './FeedbackEditor.jsx';
import {PermissiveEditor} from './PermissiveEditor.jsx';
import {ControlDevicePicker} from './ControlDevicePicker.jsx';
import {SceneEditor} from './SceneEditor.jsx';
import {validateScenes} from './model.mjs';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createControlClient} from './client.mjs';
import {actionLabels,parameterLabels,createTarget,validateTarget,uncertainError} from './model.mjs';
import {readPendingTargetSave,persistPendingTargetSave,clearPendingTargetSave} from './pending.mjs';
import './control.css';

export function ControlEditor({context}){
  const [scenes,setScenes]=useState([]);
  const [page,setPage]=useState(null),[targets,setTargets]=useState(null),[baseline,setBaseline]=useState(''),[selection,setSelection]=useState('');
  const [busy,setBusy]=useState(false),[blocked,setBlocked]=useState(false),[unknown,setUnknown]=useState(()=>readPendingTargetSave(context)),[message,setMessage]=useState('选择工程草稿后配置控制目标。');
  const callbacks=useRef(context),serial=useRef(0),controller=useRef(null),currentScope=useRef(JSON.stringify([context.projectId,context.revisionId,context.actorUserId]));callbacks.current=context;
  const client=useMemo(()=>createControlClient(context),[context.projectId,context.revisionId,context.csrfToken]);
  const dirty=!!targets && JSON.stringify({targets,scenes})!==baseline, editable=!!context.editable && !context.preview && !busy && !blocked && !unknown;
  const selected=targets?.find(target=>target.targetId===selection);
  useEffect(()=>{callbacks.current.onPendingChange?.(dirty || !!unknown);},[dirty,unknown]);
  useEffect(()=>()=>{serial.current++;controller.current?.abort();callbacks.current.onPendingChange?.(false);},[]);
  useEffect(()=>{
    const scope=JSON.stringify([context.projectId,context.revisionId,context.actorUserId]);
    if(currentScope.current!==scope){serial.current++;controller.current?.abort();currentScope.current=scope;setPage(null);setTargets(null);setScenes([]);setBaseline('');setSelection('');setBusy(false);setBlocked(false);setUnknown(readPendingTargetSave(context));setMessage('选择工程草稿后配置控制目标。');}
  },[context.projectId,context.revisionId,context.actorUserId]);
  useEffect(()=>{
    if(!context.visible){serial.current++;controller.current?.abort();setBusy(false);return;}
    if(context.projectId && context.revisionId && !dirty && !unknown && !context.preview)void load();
  },[client,context.visible,context.refreshVersion]);
  useEffect(()=>{if(!dirty && !unknown)return;const warn=event=>{event.preventDefault();event.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[dirty,unknown]);
  function begin(){controller.current?.abort();controller.current=new AbortController();setBusy(true);return ++serial.current;}
  function failure(error){if(error.status===401)callbacks.current.onSessionExpired?.();if(error.status===403){setPage(null);setTargets(null);setScenes([]);setBaseline('');setSelection('');}if(error.status===409)setBlocked(true);setMessage(error.message || '请求未完成，请重新核验。');}
  function install(body){setPage(body);setTargets(body.targets);setScenes(body.scenes||[]);setBaseline(JSON.stringify({targets:body.targets,scenes:body.scenes||[]}));setBlocked(false);setSelection(current=>body.targets.some(item=>item.targetId===current)?current:body.targets[0]?.targetId || '');}
  async function load(){if(!context.visible || context.preview || busy || unknown)return;const n=begin();try{const body=await client.draft(controller.current.signal);if(n===serial.current){install(body);setMessage('保存只修改草稿，控制目标经工程检查与发布后进入运行版本。');}}catch(error){if(n===serial.current)failure(error);}finally{if(n===serial.current)setBusy(false);}}
  function patch(values){if(!editable || !selected)return;setTargets(items=>items.map(item=>item.targetId===selection?Object.fromEntries(Object.entries({...item,...values}).filter(([,value])=>value!==undefined)):item));}
  function add(){if(!editable || !page || targets.length>=64)return;const target=createTarget(context.revisionId);setTargets(items=>[...items,target]);setSelection(target.targetId);setMessage('新目标默认停用，并要求另一身份审批；填写稳定点位及绑定引用后保存。');}
  async function save(){
    if(!editable || !page || !dirty)return;const errors=targets.flatMap(validateTarget);if(!validateScenes(scenes,targets))errors.push('场景配置无效：核对名称、设备目标、固定参数与重复绑定；启用场景要求所有设备目标启用。');if(errors.length){setMessage(errors[0]);return;}
    const operationId=crypto.randomUUID();if(!persistPendingTargetSave(context,operationId)){setUnknown(readPendingTargetSave(context));setMessage('无法保留原保存操作 ID，请核对浏览器会话存储。');return;}
    const n=begin();setUnknown({projectId:context.projectId,revisionId:context.revisionId,actorUserId:context.actorUserId,operationId});
    try{const body=await client.save({...page,targets,scenes},page.rowVersion,page.revisionRowVersion,operationId,controller.current.signal);if(n===serial.current){clearPendingTargetSave(context,operationId);setUnknown(null);install(body);callbacks.current.onChanged?.(context.revisionId);setMessage('控制目标草稿已保存，发布后才参与运行。');}}
    catch(error){if(!uncertainError(error)){clearPendingTargetSave(context,operationId);if(n===serial.current){setUnknown(null);failure(error);}}else if(n===serial.current)setMessage('保存受理结果未知，请查询原保存操作；核验前不能再次保存。');}
    finally{if(n===serial.current)setBusy(false);}
  }
  async function verify(){if(busy || !unknown || context.preview)return;const pending=unknown,n=begin();try{const saved=await client.savedOperation(pending.operationId,controller.current.signal);if(n!==serial.current)return;clearPendingTargetSave(context,pending.operationId);setUnknown(null);install(saved);callbacks.current.onChanged?.(context.revisionId);try{const latest=await client.draft(controller.current.signal);if(n===serial.current){install(latest);setMessage('原保存已确认，已读取当前草稿版本。');}}catch(error){if(n===serial.current){setBlocked(true);setMessage('原保存已确认，当前草稿读取失败；重新读取后继续编辑。');if(error.status===401)callbacks.current.onSessionExpired?.();}}}catch(error){if(n===serial.current){if(error.status===404)setMessage('尚无原保存操作的提交证据，结果仍待核验，请稍后查询。');else failure(error);}}finally{if(n===serial.current)setBusy(false);}}
  const input=(key,label,readOnly=false)=><label key={key}><span>{label}</span><input value={selected[key]} maxLength="64" disabled={!editable} readOnly={readOnly} onChange={event=>patch({[key]:event.target.value})}/></label>;
  return <section className="pc-control-panel" aria-label="控制目标草稿"><div className="pc-control-heading"><div><h2>控制目标</h2><p>登记允许的目标、动作、参数范围与审批策略。</p></div><div className="pc-control-actions"><button type="button" disabled={busy || dirty || !!unknown || !context.revisionId || context.preview} onClick={()=>void load()}>读取草稿</button><button type="button" disabled={!editable || !page || targets?.length>=64} onClick={add}>新增目标</button><button type="button" className="pc-control-primary" disabled={!editable || !dirty} onClick={()=>void save()}>保存目标草稿</button></div></div>
    <div className="pc-control-notice"><strong>控制默认关闭</strong><p>草稿保存、导入、预览与发布配置均不产生控制命令。协议目标还需中心和节点显式启用，并通过当前授权与运行条件检查。</p></div><p role="status" className={blocked || unknown?'pc-control-error':''}>{message}</p>
    {page && <div className="pc-control-meta"><span>草稿 {page.revisionId}</span><span>修订版本 {page.revisionRowVersion}</span><span>目标集版本 {page.rowVersion}</span><span>{targets.length} / 64 个目标{dirty?' · 有未保存改动':''}</span></div>}
    {unknown && <div className="pc-control-unknown" role="status"><strong>目标保存待查证</strong><p>按原操作 ID 查询提交证据，核验前暂停保存。</p><code>{unknown.operationId}</code><button type="button" disabled={busy || context.preview} onClick={()=>void verify()}>查询原保存操作</button></div>}
    {targets && <div className="pc-control-layout"><aside className="pc-control-target-list" aria-label="草稿控制目标">{targets.map(target=><button type="button" key={target.targetId} data-target-id={target.targetId} aria-pressed={target.targetId===selection} disabled={busy} onClick={()=>setSelection(target.targetId)}><strong>{actionLabels[target.action]} · {target.equipmentId || target.pointId || '待配置目标'}</strong><span hidden>{target.targetId}</span><small>{target.enabled?'发布后允许申请':'已停用'} · {target.approvalRequired?'双人审批':'直接授权'}</small></button>)}{!targets.length && <p className="pc-control-muted">尚无控制目标，新增目标后填写配置。</p>}</aside><div>{selected && <><h3>{actionLabels[selected.action]}目标</h3><ControlDevicePicker context={context} revisionRowVersion={page.revisionRowVersion} selected={selected} onSelect={patch} editable={editable}/><PermissiveEditor target={selected} editable={editable} onChange={patch}/><FeedbackEditor target={selected} editable={editable} onChange={patch}/><ProtocolEditor target={selected} editable={editable} onChange={patch}/><div className="pc-control-fields">{input('equipmentId','设备 ID（可选）')}{input('nodeId','负责节点 ID')}{input('pointId','逻辑点 ID')}{input('targetBindingId','目标绑定 ID')}{input('sourceGeneration','来源代次')}
      <label><span>允许动作</span><select value={selected.action} disabled={!editable} onChange={event=>patch({action:event.target.value,parameterType:event.target.value==='setpoint'?'int64':'none',minimum:event.target.value==='setpoint'?'0':'',maximum:event.target.value==='setpoint'?'100':''})}>{Object.entries(actionLabels).map(([key,label])=><option value={key} key={key}>{label}</option>)}</select></label><label><span>参数类型</span><select value={selected.parameterType} disabled={!editable || selected.action!=='setpoint'} onChange={event=>patch({parameterType:event.target.value,minimum:event.target.value==='boolean'?'':'0',maximum:event.target.value==='boolean'?'':'100'})}>{Object.entries(parameterLabels).filter(([key])=>selected.action==='setpoint'?key!=='none':key==='none').map(([key,label])=><option value={key} key={key}>{label}</option>)}</select></label>
      {['int64','decimal'].includes(selected.parameterType) && <>{input('minimum','参数最小值')}{input('maximum','参数最大值')}</>}<label className="pc-control-check"><input type="checkbox" checked={selected.approvalRequired} disabled={!editable} onChange={event=>patch({approvalRequired:event.target.checked})}/><span>要求另一身份审批</span></label><label className="pc-control-check"><input type="checkbox" checked={selected.enabled} disabled={!editable} onChange={event=>patch({enabled:event.target.checked})}/><span>工程发布后启用此目标</span></label></div>
      <details className="pc-control-advanced"><summary>高级目标身份</summary><div className="pc-control-fields">{input('targetId','目标 ID',true)}{input('configRevision','绑定的草稿修订',true)}</div></details>
      <div className="pc-control-actions"><button type="button" disabled={!editable} onClick={()=>{setTargets(items=>items.filter(item=>item.targetId!==selection));setSelection('');}}>从草稿移除目标</button><button type="button" disabled={busy || !!unknown || !dirty} onClick={()=>{setTargets(JSON.parse(baseline).targets);setScenes(JSON.parse(baseline).scenes);setBlocked(false);setSelection('');setMessage('未保存改动已取消。');}}>取消未保存改动</button></div></>}</div></div>}
    {targets&&<SceneEditor scenes={scenes} targets={targets} onChange={setScenes} editable={editable}/>}
  </section>;
}
