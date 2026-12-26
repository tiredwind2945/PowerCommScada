import {CalculatedValue} from '../calculations/CalculatedValue.jsx';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createEquipmentScopeClient} from './scope-client.mjs';
import {equipmentLocation} from './model.mjs';
import {createDataClient} from '../data/client.mjs';
import {EquipmentProjectPicker} from './EquipmentUI.jsx';
import './equipment.css';
export function EquipmentRuntime({context}){
  const [projectId,setProjectId]=useState(context.projectId || ''),[projectName,setProjectName]=useState(context.projectName || ''),[projects,setProjects]=useState(null),[projectBusy,setProjectBusy]=useState(false),[projectAfter,setProjectAfter]=useState(''),[projectTrail,setProjectTrail]=useState([]);
  const [page,setPage]=useState(null),[selection,setSelection]=useState(''),[query,setQuery]=useState(''),[refresh,setRefresh]=useState(0),[busy,setBusy]=useState(false),[message,setMessage]=useState(context.business==='central'?'':'选择工程后浏览已发布设备。'),[foreground,setForeground]=useState(!globalThis.document?.hidden);
  const callbacks=useRef(context);callbacks.current=context;
  const client=useMemo(()=>createEquipmentScopeClient({...context,projectId}),[projectId]);
  const projectClient=useMemo(()=>createDataClient({purpose:'equipment'}),[]);
  useEffect(()=>{setProjectId(context.projectId || '');setProjectName(context.projectName || '');},[context.projectId,context.projectName]);
  const visible=context.visible && foreground;
  useEffect(()=>{const change=()=>{setForeground(!globalThis.document.hidden);setPage(null);setSelection('');};globalThis.document.addEventListener('visibilitychange',change);return()=>globalThis.document.removeEventListener('visibilitychange',change);},[]);
  useEffect(()=>{
    setProjects(null);if(!visible)return;let stopped=false;const controller=new AbortController();setProjectBusy(true);
    void projectClient.projects({afterProjectId:projectAfter,limit:32},controller.signal).then(body=>{if(stopped)return;setProjects(body);}).catch(error=>{if(stopped)return;setPage(null);setSelection('');setMessage(error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}).finally(()=>{if(!stopped)setProjectBusy(false);});
    return()=>{stopped=true;controller.abort();};
  },[projectClient,visible,projectAfter,refresh]);
  useEffect(()=>{
    setPage(null);setSelection('');if(!visible || !projectId)return;
    let stopped=false,inflight=false;const controller=new AbortController();
    async function load(){if(stopped || inflight)return;inflight=true;setBusy(true);try{const body=await client.runtimePublished(controller.signal);if(stopped)return;setPage(body);setMessage(context.business==='central'?'':'目录来自已发布工程；点击点位后读取当前获授权的真实状态、质量和时间。');}catch(error){if(!stopped){setPage(null);setSelection('');setMessage(error.status===403?'当前设备授权已变化，请重新读取目录。':error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{inflight=false;if(!stopped)setBusy(false);}}
    void load();const timer=setInterval(()=>void load(),15000);return()=>{stopped=true;clearInterval(timer);controller.abort();};
  },[client,visible,refresh,context.refreshVersion]);
  const directory=visible?page?.directory:null;
  const selected=directory?.equipment.find(item=>item.equipmentId===selection);
  const results=directory?.equipment.filter(item=>`${item.name} ${item.category} ${item.code} ${equipmentLocation(directory,item)}`.toLowerCase().includes(query.toLowerCase())) || [];
  function open(pointId,history=false){callbacks.current.onOpenPoint?.({projectId,pointId,history});}
  function chooseProject(project){setProjectId(project.projectId);setProjectName(project.name);setPage(null);setSelection('');callbacks.current.onProjectChanged?.(project.projectId);}
  const picker=<EquipmentProjectPicker projects={visible?projects:null} projectId={visible?projectId:''}
    projectName={visible?projectName:''} busy={projectBusy} visible={visible} after={projectAfter} trail={projectTrail}
    onChoose={chooseProject} onPrevious={()=>{setProjectAfter(projectTrail.at(-1));setProjectTrail(values=>values.slice(0,-1));}}
    onNext={()=>{setProjectTrail(values=>[...values,projectAfter]);setProjectAfter(projects.nextAfterProjectId);}}/>;
  const refreshButton=<button type="button" disabled={!visible||!projectId||busy} onClick={()=>setRefresh(value=>value+1)}>重新读取</button>;
  return <section className="pc-equipment-panel pc-module-page" aria-label="已发布设备目录">
    {context.business==='central'?<header className="pc-equipment-runtime-toolbar pc-module-header">
      <h2 className="pc-equipment-page-name">设备目录</h2>{picker}{refreshButton}
    </header>:<header className="pc-module-header"><div><h2>设备目录</h2><p>按业务位置查找设备，运行配置来自工程生效版本。</p></div>{refreshButton}</header>}
    <div className="pc-module-body pc-module-body--inset">
    {context.business!=='central'&&picker}{message&&<p role="status">{message}</p>}
    {directory && <><label className="pc-equipment-search">查找设备<input aria-label="按名称位置类别查找设备" value={query} maxLength="128" onChange={event=>setQuery(event.target.value)} placeholder="名称、位置、类别或编码"/></label><div className="pc-equipment-layout"><aside aria-label="已发布站点设备"><p>{directory.stations.length} 个站点 · {results.length} 台匹配设备</p>{directory.stations.map(station=><div className="pc-equipment-station" key={station.stationId}><strong>{station.name}</strong>{results.filter(item=>item.stationId===station.stationId).map(item=><button type="button" className={selection===item.equipmentId?'is-selected':''} key={item.equipmentId} onClick={()=>setSelection(item.equipmentId)}><span>{item.name}</span><small>{equipmentLocation(directory,item)} · {item.configurationStatus==='ready'?'已组态':'待组态'}</small></button>)}</div>)}{!results.length && <p>没有匹配的设备。</p>}</aside><div className="pc-equipment-details">{selected?<><h3>{selected.name}</h3><p>{equipmentLocation(directory,selected)} · {selected.category} · {selected.configurationStatus==='ready'?'已组态':'待组态'}</p>{selected.description && <p>{selected.description}</p>}<h4>静态属性</h4><dl className="pc-equipment-attributes">{selected.attributeDefinitions.map(definition=>{const value=selected.attributeValues.find(item=>item.attributeId===definition.attributeId);return <React.Fragment key={definition.attributeId}><dt>{definition.name}</dt><dd>{!value?'未填写':definition.type==='bool'?value.value?'真':'假':definition.type==='enum'?definition.enumOptions.find(option=>option.key===value.value)?.label || value.value:String(value.value)}{definition.unit && ` ${definition.unit}`}</dd></React.Fragment>;})}</dl><h4>设备点位</h4><p className="pc-equipment-muted">静态属性不表示实时状态。每个点的版本、失联与质量分别在实时点表核验。</p>{selected.slots.map(slot=>{const binding=selected.pointBindings.find(item=>item.slotId===slot.slotId);return <div className="pc-equipment-card" key={slot.slotId}><strong>{slot.name}</strong><p>{binding?`逻辑点 ${binding.pointId}`:'尚未绑定'}{slot.unit && ` · ${slot.unit}`}</p>{binding&&page?.calculatedPoints?.includes(binding.pointId)&&<CalculatedValue projectId={projectId} activeRevisionId={page.revisionId} pointId={binding.pointId} visible={visible} onSessionExpired={context.onSessionExpired}/>}{binding && <div className="pc-equipment-actions"><button type="button" disabled={!context.onOpenPoint} onClick={()=>open(binding.pointId)}>查看实时值与质量</button><button type="button" disabled={!context.onOpenPoint} onClick={()=>open(binding.pointId,true)}>查看历史</button></div>}</div>;})}<details><summary>设备稳定身份</summary><code>{selected.equipmentId}</code><p>已发布配置版本不证明所有输入节点当前已同步。</p></details></>:<p className="pc-equipment-muted">选择设备查看属性及点位入口。</p>}</div></div></>}
    </div>
  </section>;
}
