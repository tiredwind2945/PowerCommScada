import React, {useEffect, useId, useMemo, useRef, useState} from 'react';
import {createPortal} from 'react-dom';
import {CaretRight, DownloadSimple, UploadSimple} from '@phosphor-icons/react';
import {channelDisplayName} from './directory-labels.mjs';
import {channelTreeObservation} from './channel-tree-model.mjs';

export function ForwardChannelTree({channels, configuration, runtime, inputs, selection, onSelect, onDetails, loading,localChannelStates}) {
  const [open,setOpen]=useState({input:true,output:true});
  const [filters,setFilters]=useState({input:'all',output:'all'});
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
  function showMenu(event,target,group){
    event.preventDefault();setTooltip(null);menuOrigin.current=event.currentTarget;
    const box=event.currentTarget.getBoundingClientRect();
    const x=event.type==='keydown'?box.right:event.clientX,y=event.type==='keydown'?box.top:event.clientY;
    setMenu({target,group,left:Math.max(8,Math.min(x,window.innerWidth-210)),top:Math.max(8,Math.min(y,window.innerHeight-(target?205:165)))});
  }
  function row({id,name,selected,target,observation,duplicate}){
    const active=tooltip?.id===id;
    if(active)tooltipObservation=observation;
    return <button type="button" key={id} className="pc-runtime-tree-item" aria-label={`${name}${duplicate ? ` · ${duplicate}` : ''}，${observation.label}`} aria-current={selected?'page':undefined} aria-describedby={active?tooltipId:undefined} aria-haspopup="menu" onContextMenu={event=>showMenu(event,target,target.kind)} onKeyDown={event=>{if(event.key==='ContextMenu'||event.shiftKey&&event.key==='F10')showMenu(event,target,target.kind);}} onClick={()=>{setMenu(null);onSelect(target);}} onMouseEnter={event=>show(event,id,name)} onMouseLeave={()=>setTooltip(null)} onFocus={event=>show(event,id,name)} onBlur={()=>setTooltip(null)}>
      <span className="pc-runtime-tree-name">{name}{duplicate&&<small> · {duplicate}</small>}</span><span className="pc-runtime-tree-state" data-tone={observation.tone}>{observation.label}</span>
    </button>;
  }
  const localState=(key)=>localChannelStates===undefined?undefined:localChannelStates&&now-localChannelStates.observedAt<12000?localChannelStates.states[key]||'unavailable':'unavailable';
  const sourceRows=sources.map((channel,index)=>({id:`input:${channel.channelKey}`,name:channel.displayName,selected:selection?.channelKey===channel.channelKey,target:{kind:'input',channelKey:channel.channelKey,nodeId:channel.nodeId,channelId:channel.channelId,name:channel.displayName},duplicate:sources.filter(item=>item.displayName===channel.displayName).length>1?index+1:null,observation:channelTreeObservation({nodeId:channel.nodeId,channelId:channel.channelId,runtime,inputs,now,localState:localState(`input:${channel.channelId}`)})}));
  const outputRows=outputs.map((destination,index)=>{const settings=destination[destination.protocol],address=settings?`${settings.listenAddress||settings.remoteAddress}:${settings.port||settings.remotePort}`:'';return {id:`output:${destination.destinationId}`,name:destination.name,selected:selection?.destinationId===destination.destinationId,target:{kind:'output',destinationId:destination.destinationId,nodeId:destination.nodeId,name:destination.name},duplicate:outputs.filter(item=>item.name===destination.name).length>1?address||index+1:null,observation:channelTreeObservation({nodeId:destination.nodeId,destination,runtime,inputs,now,localState:localState(`output:${destination.destinationId}`)})};});
  const filtered=(rows,group)=>filters[group]==='all'?rows:rows.filter(item=>item.observation.connectivity===filters[group]);
  const inputRows=filtered(sourceRows,'input'),visibleOutputs=filtered(outputRows,'output');
  const heading=(group,label,Icon,count,visibleCount)=><button type="button" className="pc-runtime-tree-heading" aria-expanded={open[group]} aria-haspopup="menu" onContextMenu={event=>showMenu(event,null,group)} onKeyDown={event=>{if(event.key==='ContextMenu'||event.shiftKey&&event.key==='F10')showMenu(event,null,group);}} onClick={()=>setOpen(value=>({...value,[group]:!value[group]}))}><CaretRight className="pc-runtime-tree-chevron" aria-hidden="true" size={12}/><Icon size={15} aria-hidden="true"/><span>{label}{filters[group]!=='all'&&<small> · {filters[group]==='online'?'在线':'离线'}</small>}</span><b>{filters[group]!=='all'&&count!=='—'?`${visibleCount}/${count}`:count}</b></button>;
  return <div ref={treeRef} className="pc-runtime-tree" aria-label="运行通道导航" onScrollCapture={()=>{setTooltip(null);setMenu(null);}}>
    <div className="pc-runtime-tree-group">{heading('input','采集通道',DownloadSimple,channels.length,inputRows.length)}
      {open.input&&<div className="pc-runtime-tree-list">{inputRows.map(row)}{!inputRows.length&&<p>{!sources.length?(loading?'读取通道中…':'暂无可查看的采集通道'):'没有符合筛选条件的通道'}</p>}</div>}
    </div>
    <div className="pc-runtime-tree-group">{heading('output','转发通道',UploadSimple,configuration?outputs.length:'—',visibleOutputs.length)}
      {open.output&&<div className="pc-runtime-tree-list">{visibleOutputs.map(row)}{!visibleOutputs.length&&<p>{!configuration?'转发通道尚未核验':!outputs.length?'暂无转发通道':'没有符合筛选条件的通道'}</p>}</div>}
    </div>
    {tooltip&&tooltipObservation&&createPortal(<div id={tooltipId} role="tooltip" className="pc-runtime-tree-tooltip" style={{left:tooltip.left,top:tooltip.top}}><strong>{tooltip.name} · {tooltipObservation.label}</strong>{tooltipObservation.details.map((detail,index)=><span key={index}>{detail}</span>)}</div>,document.body)}
    {menu&&createPortal(<div ref={menuRef} className="pc-runtime-tree-menu" role="menu" aria-label={`${menu.group==='input'?'采集':'转发'}通道筛选`} style={{left:menu.left,top:menu.top}}>{[['all','显示全部通道'],['online','只显示在线通道'],['offline','只显示离线通道']].map(([value,label],index)=><button key={value} type="button" role="menuitemradio" aria-checked={filters[menu.group]===value} autoFocus={index===0} onClick={()=>{setFilters(current=>({...current,[menu.group]:value}));setOpen(current=>({...current,[menu.group]:true}));setMenu(null);treeRef.current?.querySelectorAll('.pc-runtime-tree-heading')[menu.group==='input'?0:1]?.focus();}}>{filters[menu.group]===value?'✓　':'　　'}{label}</button>)}<p>{menu.group==='output'?'转发按本机运行状态筛选，不代表对端已连接。':'连接中、停用或状态待核验的通道不归入在线或离线。'}</p>{menu.target&&<button type="button" role="menuitem" disabled={!runtime} title={!runtime?'运行详情尚不可用':''} onClick={()=>{const target=menu.target;setMenu(null);menuOrigin.current?.focus();onDetails?.(target);}}>通道详情与排障</button>}</div>,document.body)}
  </div>;
}
