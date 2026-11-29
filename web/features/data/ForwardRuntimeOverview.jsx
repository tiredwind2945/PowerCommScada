import React, {useEffect, useState} from 'react';
import {channelDisplayName} from './directory-labels.mjs';
import {channelTreeObservation} from './channel-tree-model.mjs';

const categories=[['good','运行中'],['bad','异常'],['unknown','待核验'],['pending','其他状态'],['neutral','已停用']];

export function ForwardRuntimeOverview({channels, configuration, runtime, inputs, localChannelStates, loading, error, partial, onSelect, onDetails}) {
  const [now,setNow]=useState(()=>performance.now());
  useEffect(()=>{const timer=setInterval(()=>setNow(performance.now()),1000);return()=>clearInterval(timer);},[]);
  const localState=key=>localChannelStates===undefined?undefined:localChannelStates&&now-localChannelStates.observedAt<12000?localChannelStates.states[key]||'unavailable':'unavailable';
  const sources=(channels||[]).map((channel,index)=>({key:channel.channelKey,name:channelDisplayName(channel,index,channels.length),kind:'采集通道',target:{kind:'input',channelKey:channel.channelKey,nodeId:channel.nodeId,channelId:channel.channelId,name:channelDisplayName(channel,index,channels.length)},observation:channelTreeObservation({nodeId:channel.nodeId,channelId:channel.channelId,runtime,inputs,now,localState:localState(`input:${channel.channelId}`)})}));
  const outputs=(configuration?.destinations||[]).map(destination=>({key:destination.destinationId,name:destination.name,kind:'转发通道',target:{kind:'output',destinationId:destination.destinationId,nodeId:destination.nodeId,name:destination.name},observation:channelTreeObservation({nodeId:destination.nodeId,destination,runtime,inputs,now,localState:localState(`output:${destination.destinationId}`)})}));
  const priority={bad:0,unknown:1,pending:2,good:3,neutral:4};
  const rows=[...sources,...outputs].sort((a,b)=>priority[a.observation.tone]-priority[b.observation.tone]||a.kind.localeCompare(b.kind,'zh-CN')||a.name.localeCompare(b.name,'zh-CN',{numeric:true})||a.key.localeCompare(b.key));
  function summary(title,items,available){
    return <section className="pc-forward-overview-summary"><h3>{title}</h3>{!available?<p>{title==='采集通道'&&loading?'正在读取通道…':'尚未取得已核验的通道目录'}</p>:<><p className="pc-forward-overview-total"><strong>{items.length}</strong> 个{partial&&title==='采集通道'?'（当前已读取）':''}</p><div className="pc-forward-overview-counts">{categories.map(([tone,label])=><span key={tone} data-tone={tone}>{label} <b>{items.filter(item=>item.observation.tone===tone).length}</b></span>)}</div></>}</section>;
  }
  return <div className="pc-forward-overview pc-module-page" aria-label="运行总览">
    <header className="pc-module-header"><h2>运行总览</h2></header>
    <div className="pc-module-body pc-module-body--inset">
    {error&&<p className="pc-forward-overview-notice" role="alert">采集通道目录读取失败：{error}</p>}
    {partial&&<p className="pc-forward-overview-notice" role="status">采集通道目录尚未读取完整，统计仅包含已读取通道。</p>}
    <div className="pc-forward-overview-grid">{summary('采集通道',sources,!!channels)}{summary('转发通道',outputs,!!configuration)}</div>
    <section className="pc-forward-channel-section" aria-label="全部通道详情">
      <div className="pc-forward-channel-heading"><h3>通道详情 <span>{rows.length}{partial||!channels||!configuration?' 个已读取通道':' 个通道'}</span></h3></div>
      <div className="pc-forward-channel-scroll" role="region" aria-label="通道详情表" tabIndex={0}>
        <table className="pc-forward-channel-table" aria-label="采集与转发通道详情">
          <colgroup><col className="pc-channel-name-col"/><col className="pc-channel-address-col"/><col className="pc-channel-state-col"/><col className="pc-channel-time-col"/><col className="pc-channel-count-col"/><col className="pc-channel-failure-col"/><col className="pc-channel-actions-col"/></colgroup>
          <thead><tr>{['通道 / 协议','连接地址','运行状态','最近收发时间','累计数量','失败 / 拒绝','操作'].map(label=><th scope="col" key={label}>{label}</th>)}</tr></thead>
          <tbody>{rows.map(item=>{const {summary,label,tone}=item.observation;return <tr key={`${item.kind}:${item.key}`}>
            <th scope="row"><strong>{item.name}</strong><small>{item.kind} · {summary.protocolLabel}</small></th>
            <td><span>{summary.address}</span>{summary.commonAddress!==undefined&&<small>公共地址 {summary.commonAddress}</small>}</td>
            <td><span className="pc-runtime-tree-state" data-tone={tone}>{label}</span></td>
            <td className="pc-channel-number"><span>{summary.recentValue}</span><small>{summary.recentLabel}</small></td>
            <td className="pc-channel-number"><span>{summary.quantityValue}</span><small>{summary.quantityLabel}</small></td>
            <td className="pc-channel-number"><span>{summary.failureValue}</span>{summary.failureLabel&&<small>{summary.failureLabel}</small>}</td>
            <td><div className="pc-forward-channel-actions"><button type="button" aria-label={`查看${item.name}点表`} onClick={()=>onSelect(item.target)}>点表</button><button type="button" aria-label={`查看${item.name}详情`} disabled={!runtime||!onDetails} onClick={()=>onDetails?.(item.target)}>详情</button></div></td>
          </tr>;})}</tbody>
        </table>
        {!rows.length&&<p className="pc-forward-channel-empty" role="status">{loading?'正在读取通道…':error?'通道目录读取失败，请重新读取。':!channels||!configuration?'通道目录尚未核验。':'暂无已配置通道。'}</p>}
      </div>
    </section>
    <p className="pc-forward-overview-footnote">状态以有效观测为准；观测过期或缺失时显示待核验。转发运行状态不代表接收端已收到数据。</p>
    </div>
  </div>;
}
