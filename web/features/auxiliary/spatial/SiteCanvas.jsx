import React,{useEffect,useRef,useState} from 'react';
import {ArrowsOutSimple,Crosshair,Minus,Plus,Tag} from '@phosphor-icons/react';
import {siteBytes} from './site-model.mjs';
import {siteLevels} from './site-lod.mjs';
import './site-canvas.css';

function labelsAt(host,points){
  if(!host)return;
  const positions=new Map(points.map(p=>[p.id,p]));
  const boxes=[];
  for(const node of host.children){
    const p=positions.get(node.dataset.marker);
    node.hidden=!p;
    if(!p)continue;
    const width=node.offsetWidth,height=node.offsetHeight;
    const x=Math.max(4,Math.min(host.clientWidth-width-4,p.x*host.clientWidth-width/2));
    const top=p.y*host.clientHeight;
    const y=[top-height-11,top+11].find(y=>y>=0&&y+height<=host.clientHeight&&
      !boxes.some(b=>x<b.r+3&&x+width+3>b.x&&y<b.b+2&&y+height+2>b.y));
    if(y===undefined){node.hidden=true;continue;}
    boxes.push({x,y,r:x+width,b:y+height});
    node.style.transform='translate('+Math.round(x)+'px,'+Math.round(y)+'px)';
  }
}
const levels={auto:'自动',far:'远景',detail:'精细'};
const initial={mode:'auto',displayed:'',loading:true};
export function SiteCanvas({bytes,asset,markers,selectedId,revealSelection=false,onSelect,onPick,onInvalid}){
  const host=useRef(),labels=useRef(),viewer=useRef(),callbacks=useRef(),loader=useRef();
  const [status,setStatus]=useState(initial),[names,setNames]=useState(true),[attempt,setAttempt]=useState(0);
  const {displayed,failure,loading,target,mode}=status;
  const ready=!!displayed;
  callbacks.current={onSelect,onPick,onInvalid};
  useEffect(()=>{
    const controller=new AbortController(),{signal}=controller;
    setStatus(initial);
    function fail(message){
      if(signal.aborted)return;
      controller.abort();viewer.current=null;loader.current=null;
      setStatus({...initial,loading:false,failure:message});
    }
    const session=siteLevels({asset,signal,onState:setStatus,
      // The editor supplies its current local buffer. Published scenes request
      // just one file from the authenticated manifest, including on LOD changes.
      load:asset?siteBytes:()=>bytes,
      onInvalid:error=>{
        fail('无法核对模型读取权限或版本。');
        callbacks.current.onInvalid?.(error);
      },
      async display(buffer,loadSignal){
        const timer=setTimeout(()=>fail('模型解析超时，请检查显卡及模型复杂度。'),30000);
        loadSignal.addEventListener('abort',()=>clearTimeout(timer),{once:true});
        try{
          if(viewer.current)return await viewer.current.replace(buffer,loadSignal);
          const {mountSiteViewport}=await import('./site-viewport.mjs');
          loadSignal.throwIfAborted();
          const api=await mountSiteViewport(host.current,{bytes:buffer,signal,loadSignal,onFail:fail,
            onDistance:ratio=>session.distance(ratio),onProject:points=>labelsAt(labels.current,points),
            onPick:point=>callbacks.current.onPick?.(point),onSelect:id=>callbacks.current.onSelect?.(id)});
          if(!signal.aborted)viewer.current=api;
        }finally{clearTimeout(timer);}
      },
    });
    loader.current=session;
    session.open();
    return ()=>{controller.abort();viewer.current=null;loader.current=null;};
  },[bytes,asset,attempt]);
  useEffect(()=>{
    if(ready)viewer.current?.update(markers,selectedId);
  },[ready,markers,selectedId,names]);
  const active=markers.some(m=>m.id===selectedId);
  useEffect(()=>{
    if(ready&&active&&revealSelection)viewer.current?.focus(selectedId,true);
  },[ready,active,selectedId,revealSelection]);
  const tools=[[Minus,'缩小',()=>viewer.current.zoom(.8)],[Plus,'放大',()=>viewer.current.zoom(1.25)],
    [Crosshair,'聚焦所选位置',()=>viewer.current.focus(selectedId),!active],[ArrowsOutSimple,'恢复全景',()=>viewer.current.reset()]];
  const priority=m=>m.id===selectedId?5:({reference:4,danger:3,warning:2,unknown:1})[m.tone]||0;
  const retry=()=>loader.current?loader.current.open():setAttempt(n=>n+1);
  const level=levels[target]||'现场';
  return <div className="aux-site-canvas" data-level={displayed||undefined} aria-busy={loading}>
    <div ref={host} className="site-webgl"/>
    <div ref={labels} className="site-labels">
      {ready&&markers.filter(m=>names||m.id===selectedId||m.tone==='reference')
        .sort((a,b)=>priority(b)-priority(a)).map(({id,label,tone,status})=><button type="button" key={id}
          data-marker={id} data-tone={tone} aria-pressed={id===selectedId} title={label}
          onClick={()=>onSelect(id)}>{label}{id===selectedId&&status&&<small>{status}</small>}</button>)}
    </div>
    {asset?.far&&<div className="site-levels" role="group" aria-label="模型精度">
      {Object.entries(levels).map(([id,label])=><button type="button" key={id}
        aria-pressed={id===mode} onClick={()=>loader.current?.mode(id)}>{label}</button>)}
      {ready&&mode==='auto'&&<span>{levels[displayed]}</span>}
    </div>}
    {ready&&<div className="site-camera">
      <button type="button" aria-label="显示名称" title="显示名称" aria-pressed={names} onClick={()=>setNames(!names)}><Tag size={16}/></button>
      {tools.map(([Icon,title,run,disabled])=><button key={title} type="button" aria-label={title}
        title={title} onClick={run} disabled={!!disabled}><Icon size={16}/></button>)}
    </div>}
    {(loading||failure)&&<div className="site-notice" role="status" data-overlay={ready||undefined}>
      {failure?<><span>{/[^\x00-\x7f]/.test(failure)?failure:level+'模型加载失败。'}
        {ready&&' 仍显示'+levels[displayed]+'模型。'}</span><button type="button" onClick={retry}>重试</button></>
        :<span>正在加载{asset?.far?level:'现场'}模型…</span>}
    </div>}
  </div>;
}
