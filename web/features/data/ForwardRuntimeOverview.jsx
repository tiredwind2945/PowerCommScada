import React, {useEffect, useState} from 'react';
import {channelDisplayName} from './directory-labels.mjs';
import {channelTreeObservation} from './channel-tree-model.mjs';

const categories=[['good','运行中'],['bad','异常'],['unknown','待核验'],['pending','其他状态'],['neutral','已停用']];

export function ForwardRuntimeOverview({channels, configuration, runtime, inputs, loading, error, partial, onSelect}) {
  const [now,setNow]=useState(()=>performance.now());
  useEffect(()=>{const timer=setInterval(()=>setNow(performance.now()),1000);return()=>clearInterval(timer);},[]);
  const sources=(channels||[]).map((channel,index)=>({key:channel.channelKey,name:channelDisplayName(channel,index,channels.length),kind:'采集通道',target:{kind:'input',channelKey:channel.channelKey,nodeId:channel.nodeId,channelId:channel.channelId,name:channelDisplayName(channel,index,channels.length)},observation:channelTreeObservation({nodeId:channel.nodeId,channelId:channel.channelId,runtime,inputs,now})}));
  const outputs=(configuration?.destinations||[]).map(destination=>({key:destination.destinationId,name:destination.name,kind:'转发通道',target:{kind:'output',destinationId:destination.destinationId,nodeId:destination.nodeId,name:destination.name},observation:channelTreeObservation({nodeId:destination.nodeId,destination,runtime,inputs,now})}));
  const issues=[...sources,...outputs].filter(item=>['bad','unknown','pending'].includes(item.observation.tone)).sort((a,b)=>({bad:0,unknown:1,pending:2}[a.observation.tone]-{bad:0,unknown:1,pending:2}[b.observation.tone])||a.name.localeCompare(b.name,'zh-CN',{numeric:true}));
  function summary(title,items,available){
    return <section className="pc-forward-overview-summary"><h3>{title}</h3>{!available?<p>{title==='采集通道'&&loading?'正在读取通道…':'尚未取得已核验的通道目录'}</p>:<><p className="pc-forward-overview-total"><strong>{items.length}</strong> 个{partial&&title==='采集通道'?'（当前已读取）':''}</p><div className="pc-forward-overview-counts">{categories.map(([tone,label])=><span key={tone} data-tone={tone}>{label} <b>{items.filter(item=>item.observation.tone===tone).length}</b></span>)}</div></>}</section>;
  }
  return <div className="pc-forward-overview" aria-label="运行总览">
    <header><div><h2>运行总览</h2><p>查看当前授权范围内的通道状态，选择通道进入点表。</p></div><span>基于已发布配置和运行观测</span></header>
    {error&&<p className="pc-forward-overview-notice" role="alert">采集通道目录读取失败：{error}</p>}
    {partial&&<p className="pc-forward-overview-notice" role="status">采集通道目录尚未读取完整，统计仅包含已读取通道。</p>}
    <div className="pc-forward-overview-grid">{summary('采集通道',sources,!!channels)}{summary('转发通道',outputs,!!configuration)}</div>
    <section className="pc-forward-overview-attention"><div className="pc-forward-overview-attention-heading"><h3>需要关注的通道</h3><span>异常、待核验及其他非运行状态</span></div>
      {issues.length?<div className="pc-forward-overview-list">{issues.map(item=><button type="button" key={`${item.kind}:${item.key}`} onClick={()=>onSelect(item.target)}><span><strong>{item.name}</strong><small>{item.kind}</small></span><span className="pc-runtime-tree-state" data-tone={item.observation.tone}>{item.observation.label}</span><span aria-hidden="true">›</span></button>)}</div>:<p>{!channels||!configuration||partial?'通道信息尚未全部核验，请稍候。':'当前没有需要关注的通道。'}</p>}
    </section>
    <p className="pc-forward-overview-footnote">状态以有效观测为准；观测过期或缺失时显示待核验。转发运行状态不代表接收端已收到数据。</p>
  </div>;
}
