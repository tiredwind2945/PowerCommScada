import React,{useEffect,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {Lightbulb,Lightning,Plus} from '@phosphor-icons/react';
import {ControlEditor} from '../../control/ControlEditor.jsx';
import {createEquipmentClient} from '../../equipment/client.mjs';
import {publishedLightingScenes} from '../../control/intent.mjs';
import {actionLabels,initialParameter} from '../../control/model.mjs';
import '../../control/lighting-scene-editor.css';

// The copied prototype's lighting rows edit the shared control scene model.
// Saving, CAS, original-operation recovery and publication remain in ControlEditor.
export function AuxiliaryControlEditor({context}){
 const lighting=context.controlSection==='lighting';
 const navigation=<div className="pc-tabs" role="tablist" aria-label="控制配置内容">{[['actions','动作与联动',Lightning],['lighting','照明场景',Lightbulb]].map(([id,label,Icon])=><button key={id} type="button" className="pc-tab" role="tab" aria-selected={lighting===(id==='lighting')} disabled={!!context.controlSectionLocked} onClick={()=>context.onControlSectionChanged?.(id)}><Icon aria-hidden="true"/>{label}</button>)}</div>;
 return <ControlEditor context={context} sceneOnly={lighting} navigation={navigation} SceneEditorComponent={lighting?LightingSceneEditor:undefined}/>;
}

export function LightingSceneEditor({context,revisionRowVersion,scenes,targets,onChange,editable,toolbar}){
 const [directory,setDirectory]=useState(null),[message,setMessage]=useState(''),[refresh,setRefresh]=useState(0),[selected,setSelected]=useState('');
 const serial=useRef(0);
 useEffect(()=>{
  const n=++serial.current,abort=new AbortController();setDirectory(null);
  if(!context.visible||context.preview)return()=>abort.abort();
  setMessage('正在读取同版本照明设备目录…');
  void createEquipmentClient(context).draft(abort.signal).then(body=>{
   if(n!==serial.current)return;
   if(body.revisionRowVersion!==revisionRowVersion)throw new Error('设备与控制草稿版本不一致，请重新读取控制草稿。');
   setDirectory(body.directory);setMessage('');
  }).catch(error=>{if(n!==serial.current)return;setMessage(error.message||'照明目录读取失败。');if(error.status===401)context.onSessionExpired?.();});
  return()=>{serial.current++;abort.abort();};
 },[context.projectId,context.revisionId,context.visible,context.preview,revisionRowVersion,refresh]);
 const lights=(directory?.equipment||[]).filter(device=>device.cardTemplate?.templateId==='light');
 const lightingScenes=publishedLightingScenes({targetSet:{targets,scenes}},lights.map(device=>device.equipmentId));
 // A newly created, empty scene is editable, but cannot be saved until it has an action.
 const draft=scenes.find(scene=>scene.sceneId===selected),scene=lightingScenes.find(scene=>scene.sceneId===selected)||(!draft?.trigger&&draft?.steps.length===0?draft:null);
 const patch=change=>onChange(scenes.map(item=>item.sceneId===scene.sceneId?{...item,...change}:item));
 function choose(device,target){
  if(!editable||!scene)return;
  const other=scene.steps.filter(step=>targets.find(item=>item.targetId===step.targetId)?.equipmentId!==device.equipmentId);
  patch({steps:target?[...other,{targetId:target.targetId,parameter:initialParameter(target)}]:other});
 }
 function add(){const scene={sceneId:`light-${crypto.randomUUID().slice(0,8)}`,name:'新照明场景',enabled:false,steps:[]};onChange([...scenes,scene]);setSelected(scene.sceneId);}
 const actions=<><button type="button" className="pc-control" disabled={!context.visible||context.preview} onClick={()=>setRefresh(value=>value+1)}>刷新照明目录</button><button type="button" className="pc-control pc-control-primary" disabled={!editable||!directory||!lights.length||scenes.length>=16} onClick={add}><Plus size={16} aria-hidden="true"/>新增照明场景</button></>;
 return <section className="cfg-lighting-editor pc-lighting-scene-editor" aria-label="照明场景草稿">
  {toolbar?createPortal(actions,toolbar):<div className="pc-control-actions">{actions}</div>}
  {message&&<p role="status">{message}</p>}{directory&&!lights.length&&<p>当前草稿没有照明回路，请先配置照明设备及其控制目标。</p>}
  <div className="cfg-field cfg-light-scene-picker"><label>选择场景<select value={scene?.sceneId||''} onChange={event=>setSelected(event.target.value)}><option value="">请选择照明场景</option>{lightingScenes.map(item=><option value={item.sceneId} key={item.sceneId}>{item.name} · {item.enabled?'启用':'停用'}</option>)}{scene&&!lightingScenes.includes(scene)&&<option value={scene.sceneId}>{scene.name} · 待配置</option>}</select></label></div>
  {scene&&<fieldset className="cfg-light-scene-form" disabled={!editable||!directory}><legend>{scene.name}</legend><div className="cfg-form"><div className="cfg-field is-wide"><label>场景名称<input value={scene.name} maxLength={80} onChange={event=>patch({name:event.target.value})}/></label></div><label className="cfg-check"><input type="checkbox" checked={scene.enabled} onChange={event=>patch({enabled:event.target.checked})}/>发布后允许此场景</label>
   <div className="cfg-light-scene-intro"><strong>回路动作</strong><span>同一回路不重复执行。每个动作必须选用明确的控制目标；每场景最多 8 步。</span></div>
   <div className="cfg-light-scene-targets">{lights.map(device=>{
    const candidates=targets.filter(target=>target.equipmentId===device.equipmentId&&['open','close'].includes(target.action)&&target.parameterType==='none');
    const current=scene.steps.find(step=>candidates.some(target=>target.targetId===step.targetId)),target=candidates.find(target=>target.targetId===current?.targetId);
    return <div className="cfg-light-scene-target" key={device.equipmentId}><div><strong>{device.name}</strong><small>{device.equipmentId}</small></div><div className="cfg-scene-action-group" role="group" aria-label={`${device.name}场景动作`}>{[['close','开启'],['open','关闭'],['','保持现状']].map(([action,label])=>{
     const matches=candidates.filter(target=>target.action===action),active=action?target?.action===action:!target;
     return <button type="button" key={action} aria-pressed={active} className={active?'active':''} disabled={!!action&&(matches.length!==1||scene.steps.length>=8&&!current)} title={action&&matches.length!==1?'请先配置唯一对应动作，或在下方明确选择目标':''} onClick={()=>choose(device,matches[0])}>{label}</button>;
    })}</div>{candidates.some(target=>candidates.filter(item=>item.action===target.action).length>1)&&<label>明确控制目标<select value={target?.targetId||''} onChange={event=>choose(device,candidates.find(target=>target.targetId===event.target.value))}><option value="">保持现状</option>{candidates.map(target=><option key={target.targetId} value={target.targetId}>{actionLabels[target.action]} · {target.targetId}</option>)}</select></label>}</div>;
   })}</div></div><button type="button" className="button cfg-remove" onClick={()=>{onChange(scenes.filter(item=>item.sceneId!==scene.sceneId));setSelected('');}}>移除此照明场景</button></fieldset>}
 </section>;
}
