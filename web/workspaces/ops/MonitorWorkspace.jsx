import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createEquipmentScopeClient} from '../../features/equipment/scope-client.mjs';
import {EquipmentProjectPicker} from '../../features/equipment/EquipmentUI.jsx';
import {createDataClient} from '../../features/data/client.mjs';
import {ScreenRuntime} from '../../features/screens/ScreenRuntime.jsx';
import {AuxiliaryRuntime} from '../../features/auxiliary/AuxiliaryRuntime.jsx';
import '../../features/auxiliary/auxiliary.css';
export function MonitorWorkspace({context}){
  const central=context.business==='central';
  const [projectId,setProjectId]=useState(context.projectId||''),[name,setName]=useState(''),[projects,setProjects]=useState(null),[after,setAfter]=useState(''),[trail,setTrail]=useState([]),[projectBusy,setProjectBusy]=useState(false);
  const [profile,setProfile]=useState(null),[choice,setChoice]=useState(''),[refresh,setRefresh]=useState(0),[message,setMessage]=useState(''),[foreground,setForeground]=useState(!globalThis.document?.hidden);
  const callbacks=useRef(context),projectRef=useRef(projectId),profileRef=useRef(profile),messageRef=useRef(message);callbacks.current=context;projectRef.current=projectId;profileRef.current=profile;messageRef.current=message;
  const visible=context.visible&&foreground,projectClient=useMemo(()=>createDataClient({purpose:'equipment'}),[]),client=useMemo(()=>createEquipmentScopeClient({projectId}),[projectId]);
  useEffect(()=>{if(context.projectId!==undefined)setProjectId(context.projectId);},[context.projectId]);
  useEffect(()=>{setProfile(null);setChoice('');setMessage('');},[projectId]);
  useEffect(()=>{const change=()=>{setForeground(!globalThis.document.hidden);setProfile(null);};globalThis.document?.addEventListener('visibilitychange',change);return()=>globalThis.document?.removeEventListener('visibilitychange',change);},[]);
  useEffect(()=>{
    setProjects(null);if(!visible)return;let stopped=false;const controller=new AbortController();setProjectBusy(true);
    void projectClient.projects({afterProjectId:after,limit:32},controller.signal).then(result=>{if(stopped)return;setProjects(result);if(!projectRef.current&&!callbacks.current.projectId&&result.projects.length===1&&!result.nextAfterProjectId&&!after){setProjectId(result.projects[0].projectId);setName(result.projects[0].name);callbacks.current.onProjectChanged?.(result.projects[0].projectId);}else if(!projectRef.current&&!callbacks.current.projectId&&context.embeddedShell){setMessage(result.projects.length||result.nextAfterProjectId?'当前无法确定唯一工程，请联系管理员核查工程配置。':'当前没有可用工程，请在配置与维护中建立工程。');}}).catch(error=>{if(!stopped){setMessage(error.status===403?'无权读取当前工程目录，请联系管理员。':error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}}).finally(()=>{if(!stopped)setProjectBusy(false);});
    return()=>{stopped=true;controller.abort();};
  },[projectClient,visible,after,refresh]);
  useEffect(()=>{
    // A same-project refresh must not remount the native page and lose its
    // module/location selection. Project/visibility changes and read failures
    // still clear the profile; all refresh requests keep their authorization.
    if(!visible||!projectId||central){setProfile(null);return;}let stopped=false,inflight=false;const controller=new AbortController();
    async function load(){if(stopped||inflight)return;inflight=true;try{const result=await client.runtimePublished(controller.signal);if(stopped)return;const previous=profileRef.current;
      // Do not enqueue a functional updater capturing an unchanged directory:
      // eager state bailouts can retain those large responses until a render.
      if(!(previous?.projectId===result.projectId&&previous?.revisionId===result.revisionId&&previous?.rowVersion===result.rowVersion&&previous?.scopeGraphVersion===result.scopeGraphVersion&&previous?.projectScheme===result.projectScheme)){profileRef.current=result;setProfile(result);}
      if(messageRef.current){messageRef.current='';setMessage('');}}
      catch(error){if(!stopped){setProfile(null);setMessage(error.status===403?'当前无权读取设备业务页面，可使用获授权的图元画面。':error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{inflight=false;}}
    void load();const timer=setInterval(()=>void load(),15000);return()=>{stopped=true;clearInterval(timer);controller.abort();};
  },[client,visible,refresh,context.refreshVersion,central]);
  function choose(project){setProjectId(project.projectId);setName(project.name);setProfile(null);setChoice('');callbacks.current.onProjectChanged?.(project.projectId);}
  const page=visible&&profile?.projectId===projectId?profile:null,mode=choice||(page?.projectScheme==='auxiliary'?'business':'graphic');
  const projectName=projects?.projects.find(project=>project.projectId===projectId)?.name||name;
  const reload=()=>setRefresh(value=>value+1);
  if(!visible||(typeof context.projectId==='string'&&context.projectId!==projectId))return null;
  if(central){
    if(projectId)return <section className="central-diagram-runtime" aria-label="接线图"><ScreenRuntime key={projectId} context={{...context,visible,projectId,projectName,autoSelectFirst:true,onProjectChanged:id=>{if(id!==projectId)choose({projectId:id,name:''});}}}/></section>;
    if(projectBusy||(!projects&&!message))return <section className="central-diagram-empty" role="status">正在读取当前工程…</section>;
    if(!projects)return <section className="central-diagram-empty"><p role="alert">{message||'工程目录暂不可用。'}</p><button type="button" onClick={reload}>重新读取</button></section>;
    if(projects.projects.length||projects.nextAfterProjectId)return <section className="central-diagram-empty"><h2>选择工程查看接线图</h2><EquipmentProjectPicker projects={projects} projectId={projectId} projectName={projectName} busy={projectBusy} visible={visible} after={after} trail={trail} onChoose={choose} onPrevious={()=>{setAfter(trail.at(-1));setTrail(value=>value.slice(0,-1));}} onNext={()=>{setTrail(value=>[...value,after]);setAfter(projects.nextAfterProjectId);}}/></section>;
    return <section className="central-diagram-empty"><h2>暂无可查看的画面</h2><p>先配置接线图并随工程发布，发布后即可在这里查看。</p>{context.onOpenScreenConfiguration&&<button type="button" onClick={context.onOpenScreenConfiguration}>前往接线图配置</button>}</section>;
  }
  const picker=<div className="aux-monitor-picker">{!context.embeddedShell&&<EquipmentProjectPicker projects={projects} projectId={projectId} projectName={projectName} busy={projectBusy} visible={visible} after={after} trail={trail} onChoose={choose} onPrevious={()=>{setAfter(trail.at(-1));setTrail(value=>value.slice(0,-1));}} onNext={()=>{setTrail(value=>[...value,after]);setAfter(projects.nextAfterProjectId);}}/>}<div className="aux-monitor-switch" role="group" aria-label="画面方式"><button type="button" disabled={!page} aria-pressed={mode==='business'} onClick={()=>setChoice('business')}>设备业务页面</button><button type="button" aria-pressed={mode==='graphic'} onClick={()=>setChoice('graphic')}>图元画面{page?.projectScheme==='auxiliary'?'（备选）':''}</button><button type="button" disabled={projectBusy} onClick={reload}>重新读取</button></div></div>;
  const toolbar=picker;
  return <section className="aux-monitor" aria-label="工程监控画面">{!(page&&mode==='business')&&picker}
    {message&&(!projectId||mode==='business')&&<p role="status">{message}</p>}
    {page&&mode==='business'?<AuxiliaryRuntime toolbar={toolbar} key={projectId} page={page} projectName={projectName} context={{...context,visible,refreshVersion:refresh,onOpenGraphic:()=>setChoice('graphic'),onDirectoryInvalid:error=>{setProfile(null);setMessage(error.message);}}} onRefresh={reload}/>:mode==='graphic'&&projectId?<ScreenRuntime key={projectId} context={{...context,visible,projectId,projectName,autoSelectFirst:context.autoSelectFirst===true,onProjectChanged:id=>{if(id!==projectId)choose({projectId:id,name:''});}}}/>:!message&&<p role="status">{projectId?'正在读取已发布工程…':projectBusy?'正在读取当前工程…':'当前没有可用工程。'}</p>}
  </section>;
}
