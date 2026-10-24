import React,{useEffect,useState} from 'react';
import {channelStateLabel,remainingChannelValidity,channelStateNames} from './channel-state.mjs';
export function ChannelStateEvidence({value,time}){
  const [,tick]=useState(0);
  useEffect(()=>{const remaining=remainingChannelValidity(value);if(remaining<=0)return;const timer=setTimeout(()=>tick(n=>n+1),Math.ceil(remaining));return()=>clearTimeout(timer);},[value]);
  const label=channelStateLabel(value),e=value?.evidence;
  return <div className="pc-alarm-channel-observation"><small>{label}</small>{e&&<details><summary>查看锚点通道观测</summary><small>{e.channel.channelId} · 代次 {e.channel.generation} · 序号 {e.sequence}</small><small>最近报告：{channelStateNames[e.channel.state]}</small><small>Forward采样 {time(e.sampledTime)}</small><small>中心接收 {time(value.receivedTime)}</small><small>会话 {e.instanceId} / {e.sessionEpoch} · 工程版本 {e.configRevision}</small><small>采样快照不代表完整通信事件，也不授予控制许可。</small></details>}</div>;
}
