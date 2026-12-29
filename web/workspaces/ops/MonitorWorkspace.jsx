import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createEquipmentScopeClient} from '../../features/equipment/scope-client.mjs';
import {EquipmentProjectPicker} from '../../features/equipment/EquipmentUI.jsx';
import {createDataClient} from '../../features/data/client.mjs';
import {ScreenRuntime} from '../../features/screens/ScreenRuntime.jsx';
import {AuxiliaryRuntime} from '../../features/auxiliary/AuxiliaryRuntime.jsx';
import '../../features/auxiliary/auxiliary.css';
export function MonitorWorkspace({context}){
  const central=context.business==='central',auxiliary=context.business==='auxiliary';
  const [projectId,setProjectId]=useState(context.projectId||''),[name,setName]=useState(''),[projects,setProjects]=useState(null),[after,setAfter]=useState(''),[trail,setTrail]=useState([]),[projectBusy,setProjectBusy]=useState(false);
  const [profile,setProfile]=useState(null),[refresh,setRefresh]=useState(0),[message,setMessage]=useState(''),[foreground,setForeground]=useState(!globalThis.document?.hidden);
  const callbacks=useRef(context),projectRef=useRef(projectId),profileRef=useRef(profile),messageRef=useRef(message);callbacks.current=context;projectRef.current=projectId;profileRef.current=profile;messageRef.current=message;
  const workspaceVisible=context.visible&&(central||auxiliary),visible=workspaceVisible&&foreground;
  const embeddedAuxiliary=auxiliary&&context.embeddedShell;
  const projectClient=useMemo(()=>createDataClient({purpose:'equipment'}),[]),client=useMemo(()=>createEquipmentScopeClient({projectId}),[projectId]);
  function clearProfile(){profileRef.current=null;setProfile(null);}
  useEffect(()=>{if(context.projectId!==undefined)setProjectId(context.projectId);},[context.projectId]);
  useEffect(()=>{clearProfile();setMessage('');},[projectId,context.actorUserId,context.epoch]);
  useEffect(()=>{
    if(!profile?.projectionValidUntil)return;
    let timer;
    function expire(){
      const remaining=Date.parse(profile.projectionValidUntil)-Date.now();
      if(remaining>0){timer=setTimeout(expire,Math.min(remaining,2147483647));return;}
      if(profileRef.current===profile){clearProfile();setRefresh(value=>value+1);}
    }
    expire();
    return()=>clearTimeout(timer);
  },[profile]);
  useEffect(()=>{const change=()=>setForeground(!globalThis.document.hidden);globalThis.document?.addEventListener('visibilitychange',change);return()=>globalThis.document?.removeEventListener('visibilitychange',change);},[]);
  useEffect(()=>{
    setProjects(null);if(!visible)return;
    const controller=new AbortController();
    let timer,attempt=0;
    if(embeddedAuxiliary)setMessage('');
    setProjectBusy(true);
    async function loadProjects(){
      try{
        const result=await projectClient.projects({afterProjectId:after,limit:32},controller.signal);
        if(controller.signal.aborted)return;
        const selected=callbacks.current.projectId||projectRef.current;
        if(embeddedAuxiliary&&selected&&!result.projects.some(project=>project.projectId===selected)){
          clearProfile();setMessage('当前工程没有可查看的已发布设备。');
        }else{
          setProjects(result);
          if(!selected&&result.projects.length===1&&!result.nextAfterProjectId&&!after){
            setProjectId(result.projects[0].projectId);setName(result.projects[0].name);
            callbacks.current.onProjectChanged?.(result.projects[0].projectId);
          }else if(!selected&&context.embeddedShell){
            setMessage(result.projects.length||result.nextAfterProjectId?'当前无法确定唯一工程，请联系管理员核查工程配置。':'当前没有可用工程，请在配置与维护中建立工程。');
          }
        }
      }catch(error){
        if(controller.signal.aborted)return;
        const syncing=error.status===503&&error.code==='RUNTIME_CATALOG_UNAVAILABLE'
          ||error.status===409&&error.code==='RUNTIME_CATALOG_CHANGED';
        if(embeddedAuxiliary)clearProfile();
        if(embeddedAuxiliary&&syncing&&attempt<8){
          timer=setTimeout(loadProjects,Math.min(250*2**attempt++,4000));
          return;
        }
        setMessage(error.status===403?'无权读取当前工程目录，请联系管理员。':error.message);
        if(error.status===401)callbacks.current.onSessionExpired?.();
      }
      setProjectBusy(false);
    }
    void loadProjects();
    return()=>{clearTimeout(timer);controller.abort();};
  },[projectClient,visible,after,refresh,embeddedAuxiliary,context.embeddedShell,context.actorUserId,context.epoch]);
  const waitingForDirectory=embeddedAuxiliary&&!projects;
  useEffect(()=>{
    if(!workspaceVisible||!projectId||!auxiliary){clearProfile();return;}
    // Keep the mounted auxiliary view while its browser tab is in the background.
    if(!foreground||waitingForDirectory)return;
    let stopped=false,inflight=false;const controller=new AbortController();
    async function load(){
      if(stopped||inflight)return;
      inflight=true;
      let expected=profileRef.current;
      try{
        const result=await client.runtimePublished(controller.signal,expected,()=>{
          if(stopped||profileRef.current!==expected)return;
          clearProfile();
          expected=null;
        });
        if(stopped||profileRef.current!==expected)return;
        if(result!==expected){profileRef.current=result;setProfile(result);}
        if(messageRef.current){messageRef.current='';setMessage('');}
      }catch(error){
        if(!stopped){clearProfile();setMessage(error.status===403?'当前无权读取辅控监控页面，请联系管理员。':error.message);if(error.status===401)callbacks.current.onSessionExpired?.();}
      }finally{inflight=false;}
    }
    void load();const timer=setInterval(()=>void load(),15000);return()=>{stopped=true;clearInterval(timer);controller.abort();};
  },[client,workspaceVisible,foreground,refresh,context.refreshVersion,context.actorUserId,context.epoch,auxiliary,waitingForDirectory]);
  function choose(project){setProjectId(project.projectId);setName(project.name);clearProfile();callbacks.current.onProjectChanged?.(project.projectId);}
  const page=workspaceVisible&&profile?.projectId===projectId?profile:null;
  const projectName=projects?.projects.find(project=>project.projectId===projectId)?.name||name;
  const reload=()=>setRefresh(value=>value+1);
  if(!workspaceVisible||central&&!foreground||(typeof context.projectId==='string'&&context.projectId!==projectId))return null;
  if(central){
    if(projectId)return <section className="central-diagram-runtime" aria-label="接线图"><ScreenRuntime key={projectId} context={{...context,visible,projectId,projectName,autoSelectFirst:true,onProjectChanged:id=>{if(id!==projectId)choose({projectId:id,name:''});}}}/></section>;
    if(projectBusy||(!projects&&!message))return <section className="central-diagram-empty" role="status">正在读取当前工程…</section>;
    if(!projects)return <section className="central-diagram-empty"><p role="alert">{message||'工程目录暂不可用。'}</p><button type="button" onClick={reload}>重新读取</button></section>;
    if(projects.projects.length||projects.nextAfterProjectId)return <section className="central-diagram-empty"><p role="alert">工程上下文不唯一，请联系管理员核查。</p></section>;
    return <section className="central-diagram-empty"><h2>暂无可查看的画面</h2><p>先配置接线图并随工程发布，发布后即可在这里查看。</p>{context.onOpenScreenConfiguration&&<button type="button" onClick={context.onOpenScreenConfiguration}>前往接线图配置</button>}</section>;
  }
  const unavailable=!page&&!projectBusy&&(!!message||(!projectId&&!!projects));
  const picker=<div className="aux-monitor-picker">{!context.embeddedShell&&<EquipmentProjectPicker projects={projects} projectId={projectId} projectName={projectName} busy={projectBusy} visible={visible} after={after} trail={trail} onChoose={choose} onPrevious={()=>{setAfter(trail.at(-1));setTrail(value=>value.slice(0,-1));}} onNext={()=>{setTrail(value=>[...value,after]);setAfter(projects.nextAfterProjectId);}}/>}<button type="button" disabled={projectBusy} onClick={reload}>{unavailable?'重试':'刷新'}</button></div>;
  return <section className="aux-monitor" data-monitor-state={page?'ready':unavailable?'unavailable':'loading'} aria-label="辅控监控画面">
    {page?<>{message&&<p role="status">{message}</p>}<AuxiliaryRuntime toolbar={picker} key={projectId} page={page} projectName={projectName} foreground={foreground} context={{...context,visible:workspaceVisible,refreshVersion:refresh,onDirectoryInvalid:error=>{clearProfile();setMessage(error.message);}}} onRefresh={reload}/></>:<div className="aux-monitor-startup">
      <p role={unavailable?'alert':'status'}>{unavailable?(message||'当前没有可用工程。'):projectId?'正在读取已发布工程…':'正在读取当前工程…'}</p>
      {(!context.embeddedShell||unavailable)&&picker}
    </div>}
  </section>;
}
