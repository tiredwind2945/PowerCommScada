import React,{useEffect,useRef,useState} from 'react';
import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {createPatrolClient,patrolStatusLabels} from './patrol-client.mjs';

const inProgress=run=>run.status==='pending'||run.status==='unknown';
const denied=error=>[401,403,404,503].includes(error.status);
const safeReject=error=>[400,401,403,404,405,422].includes(error.status)||['PATROL_BUSY','PATROL_OPERATION_CONFLICT'].includes(error.code);
const time=value=>{
  const date=new Date(value);
  return Number.isNaN(date.getTime())?value:date.toLocaleString('zh-CN',{hour12:false});
};

export function EquipmentPatrol({projectId,revisionId,equipmentId,access,onSessionExpired}){
  const {actorUserId,csrfToken}=access;
  const [view,setView]=useState(null),action=useRef(null),expire=useRef(onSessionExpired);
  expire.current=onSessionExpired;
  useEffect(()=>{
    const client=createPatrolClient({projectId,revisionId,equipmentId,csrfToken});
    const storageKey=`auxiliary.patrol.${JSON.stringify([actorUserId,projectId,revisionId,equipmentId])}`;
    let active=true,ready=false,read=null,post=null,timer=null,runs=[],pending='',error='',available=false,storage;
    try{storage=globalThis.sessionStorage;pending=storage.getItem(storageKey)||'';}catch{error='本浏览器无法保留巡视操作号。';}
    const current=()=>active&&!document.hidden;
    const publish=()=>{if(current())setView(available||pending?{ready,runs,pending,posting:!!post,error}:null);};
    const clearPending=id=>{
      if(pending!==id)return;
      try{if(storage.getItem(storageKey)===id)storage.removeItem(storageKey);pending='';}
      catch{error='原巡视操作号仍保留，请重新打开后查证。';}
    };
    function plan(){
      clearTimeout(timer);
      if(current())timer=setTimeout(refresh,post||pending||runs.some(inProgress)?2000:10000);
    }
    async function refresh(){
      if(!current()||post||read)return;
      const controller=new AbortController();read=controller;
      try{
        const result=await client.list(controller.signal);
        if(!current()||controller.signal.aborted)return;
        available=true;ready=result.canRequest;runs=result.runs;
        if(error==='当前无法核对巡视记录。')error='';
        if(runs.some(run=>run.operationId===pending))clearPending(pending);
        publish();
      }catch(failure){
        if(!current()||controller.signal.aborted)return;
        ready=false;runs=[];
        if(denied(failure))available=false;
        error='当前无法核对巡视记录。';publish();
        if(failure.status===401)expire.current?.();
      }finally{
        if(read===controller){read=null;if(available||pending)plan();}
      }
    }
    async function start(){
      if(!current()||!ready||!csrfToken||post||pending||runs[0]&&inProgress(runs[0]))return;
      let id;
      try{
        pending=storage.getItem(storageKey)||'';
        if(pending){publish();return;}
        id=randomUuid();storage.setItem(storageKey,id);pending=id;
      }catch{error='无法保存巡视操作号，当前不能发起。';publish();return;}
      clearTimeout(timer);read?.abort();read=null;
      const controller=new AbortController();post=controller;error='';publish();
      try{
        const run=await client.start(id,controller.signal);
        if(!current()||controller.signal.aborted)return;
        runs=[run,...runs.filter(item=>item.operationId!==id)];
        clearPending(id);
      }catch(failure){
        if(!current()||controller.signal.aborted)return;
        if(safeReject(failure)){
          clearPending(id);
          error=failure.code==='PATROL_BUSY'?'该点位已有巡视，请查看原巡视记录。':'巡视请求未受理。';
          if(denied(failure)){available=ready=false;runs=[];}
        }
        if(failure.status===401)expire.current?.();
      }finally{
        if(post===controller){post=null;publish();void refresh();}
      }
    }
    function stop(){
      clearTimeout(timer);read?.abort();post?.abort();read=null;post=null;ready=false;runs=[];setView(null);
    }
    function visibility(){if(document.hidden)stop();else void refresh();}
    const unsubscribe=subscribeAuthorityInvalidation(()=>{stop();if(current())timer=setTimeout(refresh,1000);});
    action.current=start;
    document.addEventListener('visibilitychange',visibility);
    publish();void refresh();
    return()=>{
      active=false;clearTimeout(timer);read?.abort();post?.abort();unsubscribe();action.current=null;
      document.removeEventListener('visibilitychange',visibility);
    };
  },[projectId,revisionId,equipmentId,actorUserId,csrfToken]);

  if(!view)return null;
  const latest=view.runs[0];
  return <section aria-label="点位巡视">
    {view.ready&&csrfToken&&<button type="button" className="button" disabled={view.posting||!!view.pending||!!latest&&inProgress(latest)} onClick={()=>void action.current?.()}>发起点位巡视</button>}
    {view.posting?<p className="small" role="status">正在提交巡视请求…</p>:view.pending?<p className="small" role="status">巡视请求结果待核对 · {view.pending}</p>:view.error?<p className="small" role="status">{view.error}</p>:null}
    {latest&&<dl className="aux-linked-roles">
      <div><dt>最近巡视</dt><dd><strong>{patrolStatusLabels[latest.status]}</strong><small>{latest.source==='alarm'?'告警联动':'人工发起'} · {time(latest.createdAt)}</small><small>{latest.operationId}</small></dd></div>
      {latest.value!=null&&<div><dt>回传值</dt><dd>{String(latest.value)}</dd></div>}
      {latest.observedAt&&<div><dt>回传时间</dt><dd>{time(latest.observedAt)}</dd></div>}
    </dl>}
  </section>;
}
