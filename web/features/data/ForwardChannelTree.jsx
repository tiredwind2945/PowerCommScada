import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {createPortal} from 'react-dom';
import {CaretRight, DownloadSimple, UploadSimple} from '@phosphor-icons/react';
import {channelDisplayName} from './directory-labels.mjs';
import {channelTreeObservation} from './channel-tree-model.mjs';

export function ForwardChannelTree({channels, configuration, runtime, inputs, selection, onSelect, onDetails, loading}) {
  const [open,setOpen]=useState({input:true,output:true});
  const [tooltip,setTooltip]=useState(null),[menu,setMenu]=useState(null),[now,setNow]=useState(()=>performance.now());
  const tooltipId=useId(),treeRef=useRef(null),menuRef=useRef(null),menuOrigin=useRef(null);
  useEffect(()=>{const timer=setInterval(()=>setNow(performance.now()),1000);return()=>clearInterval(timer);},[]);
  useEffect(()=>{const close=event=>{if(event.key==='Escape')setTooltip(null);};window.addEventListener('keydown',close);return()=>window.removeEventListener('keydown',close);},[]);
  useEffect(()=>{
    if(!menu)return;
    const close=event=>{if(event.type==='keydown'&&event.key==='Escape'){event.preventDefault();setMenu(null);menuOrigin.current?.focus();}else if(event.type==='pointerdown'&&!menuRef.current?.contains(event.target))setMenu(null);};
    window.addEventListener('keydown',close);window.addEventListener('pointerdown',close);
    return()=>{window.removeEventListener('keydown',close);window.removeEventListener('pointerdown',close);};
  },[menu]);
  useEffect(()=>{const selected=treeRef.current?.querySelector('.pc-runtime-tree-item[aria-current="page"]'),list=selected?.closest('.pc-runtime-tree-list');if(!selected||!list)return;const item=selected.getBoundingClientRect(),box=list.getBoundingClientRect();if(item.top<box.top)list.scrollTop-=box.top-item.top;else if(item.bottom>box.bottom)list.scrollTop+=item.bottom-box.bottom;},[selection?.channelKey,selection?.destinationId,channels.length,configuration?.destinations?.length,open.input,open.output]);
  const sort=useMemo(()=>new Intl.Collator('zh-CN',{numeric:true,sensitivity:'base'}),[]);
  const sources=channels.map((channel,index)=>({...channel,displayName:channelDisplayName(channel,index,channels.length)})).sort((a,b)=>sort.compare(a.displayName,b.displayName)||sort.compare(a.channelKey,b.channelKey));
  const outputs=[...(configuration?.destinations||[])].sort((a,b)=>sort.compare(a.name,b.name)||sort.compare(a.destinationId,b.destinationId));
  let tooltipObservation=null;
  function show(event,id,name){
    if(menu)return;
    const box=event.currentTarget.getBoundingClientRect(),width=280;
    setTooltip({id,name,left:Math.max(8,Math.min(box.right+10,window.innerWidth-width-8)),top:Math.max(8,Math.min(box.top,window.innerHeight-170))});
  }
  function showMenu(event,target){
    event.preventDefault();setTooltip(null);menuOrigin.current=event.currentTarget;
    const box=event.currentTarget.getBoundingClientRect();
    const x=event.type==='keydown'?box.right:event.clientX,y=event.type==='keydown'?box.top:event.clientY;
    setMenu({target,left:Math.max(8,Math.min(x,window.innerWidth-196)),top:Math.max(8,Math.min(y,window.innerHeight-58))});
  }
  function row({id,name,selected,target,observation,duplicate}){
    const active=tooltip?.id===id;
    if(active)tooltipObservation=observation;
    return <button type="button" key={id} className="pc-runtime-tree-item" aria-label={`${name}${duplicate ? ` · ${duplicate}` : ''}，${observation.label}`} aria-current={selected?'page':undefined} aria-describedby={active?tooltipId:undefined} aria-haspopup="menu" onContextMenu={event=>showMenu(event,target)} onKeyDown={event=>{if(event.key==='ContextMenu'||event.shiftKey&&event.key==='F10')showMenu(event,target);}} onClick={()=>{setMenu(null);onSelect(target);}} onMouseEnter={event=>show(event,id,name)} onMouseLeave={()=>setTooltip(null)} onFocus={event=>show(event,id,name)} onBlur={()=>setTooltip(null)}>
      <span className="pc-runtime-tree-name">{name}{duplicate&&<small> · {duplicate}</small>}</span><span className="pc-runtime-tree-state" data-tone={observation.tone}>{observation.label}</span>
    </button>;
  }
  return <div ref={treeRef} className="pc-runtime-tree" aria-label="运行通道导航" onScrollCapture={()=>{setTooltip(null);setMenu(null);}}>
    <div className="pc-runtime-tree-group"><button type="button" className="pc-runtime-tree-heading" aria-expanded={open.input} onClick={()=>setOpen(value=>({...value,input:!value.input}))}><CaretRight className="pc-runtime-tree-chevron" aria-hidden="true" size={12}/><DownloadSimple size={15} aria-hidden="true"/><span>采集通道</span><b>{channels.length}</b></button>
      {open.input&&<div className="pc-runtime-tree-list">{sources.map((channel,index)=>row({id:`input:${channel.channelKey}`,name:channel.displayName,selected:selection?.channelKey===channel.channelKey,target:{kind:'input',channelKey:channel.channelKey,nodeId:channel.nodeId,channelId:channel.channelId,name:channel.displayName},duplicate:sources.filter(item=>item.displayName===channel.displayName).length>1?index+1:null,observation:channelTreeObservation({nodeId:channel.nodeId,channelId:channel.channelId,runtime,inputs,now})}))}{!sources.length&&<p>{loading?'读取通道中…':'暂无可查看的采集通道'}</p>}</div>}
    </div>
    <div className="pc-runtime-tree-group"><button type="button" className="pc-runtime-tree-heading" aria-expanded={open.output} onClick={()=>setOpen(value=>({...value,output:!value.output}))}><CaretRight className="pc-runtime-tree-chevron" aria-hidden="true" size={12}/><UploadSimple size={15} aria-hidden="true"/><span>转发通道</span><b>{configuration?outputs.length:'—'}</b></button>
      {open.output&&<div className="pc-runtime-tree-list">{outputs.map((destination,index)=>{const settings=destination[destination.protocol],address=settings?`${settings.listenAddress||settings.remoteAddress}:${settings.port||settings.remotePort}`:'';return row({id:`output:${destination.destinationId}`,name:destination.name,selected:selection?.destinationId===destination.destinationId,target:{kind:'output',destinationId:destination.destinationId,nodeId:destination.nodeId,name:destination.name},duplicate:outputs.filter(item=>item.name===destination.name).length>1?address||index+1:null,observation:channelTreeObservation({nodeId:destination.nodeId,destination,runtime,inputs,now})});})}{!configuration?<p>转发通道尚未核验</p>:!outputs.length?<p>暂无转发通道</p>:null}</div>}
    </div>
    {tooltip&&tooltipObservation&&createPortal(<div id={tooltipId} role="tooltip" className="pc-runtime-tree-tooltip" style={{left:tooltip.left,top:tooltip.top}}><strong>{tooltip.name} · {tooltipObservation.label}</strong>{tooltipObservation.details.map((detail,index)=><span key={index}>{detail}</span>)}</div>,document.body)}
    {menu&&createPortal(<div ref={menuRef} className="pc-runtime-tree-menu" role="menu" aria-label={`${menu.target.name}的操作`} style={{left:menu.left,top:menu.top}}><button type="button" role="menuitem" autoFocus disabled={!runtime} title={!runtime?'运行状态尚未核验':''} onClick={()=>{const target=menu.target;setMenu(null);menuOrigin.current?.focus();onDetails?.(target);}}>通道详情与排障</button></div>,document.body)}
  </div>;
}
