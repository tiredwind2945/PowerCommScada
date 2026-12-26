import React,{useEffect,useState} from 'react';
import {valueLabel,qualityLabel,formatPointTime} from '../data/model.mjs';
import {subscribeCalculatedValue} from './live.mjs';
export function CalculatedValue({projectId,pointId,activeRevisionId,visible=true,onSessionExpired}){
  const [reading,setValue]=useState(null),[message,setMessage]=useState('计算值待同步'),[refresh,setRefresh]=useState(0);
  const value=visible&&reading?.projectId===projectId&&reading?.pointId===pointId&&reading?.configRevision===activeRevisionId?reading:null;
  useEffect(()=>{
    setValue(null);setMessage('计算值待同步');
    if(!visible||!projectId||!pointId||!activeRevisionId)return;
    return subscribeCalculatedValue({projectId,pointId,activeRevisionId}, (next,status)=>{
      setValue(next);setMessage(status);
    }, onSessionExpired);
  },[projectId,pointId,activeRevisionId,visible,refresh,onSessionExpired]);
  return <section aria-label="中心计算当前值"><p role="status">{message}</p>{value&&<><strong>{value.value===null?'无有效值':valueLabel(value.value)}</strong><p>{qualityLabel(value.quality)} · 计算时间 {formatPointTime(value.calculatedAt)}</p><details><summary>计算定义和输入证据</summary><dl><dt>已发布修订</dt><dd>{value.configRevision}</dd><dt>定义摘要</dt><dd>{value.definitionSha256}</dd><dt>执行代次 / 序号</dt><dd>{value.executionId} / {value.sequence}</dd><dt>传递依赖</dt><dd>{value.dependencies.join('、')}</dd></dl>{value.evidence.map(input=><p key={input.pointId}>{input.pointId} · {input.nodeId} · {valueLabel(input.value)} · 原接收时间 {formatPointTime(input.receivedTime)}</p>)}</details></>}<button type="button" onClick={()=>setRefresh(old=>old+1)}>重新订阅计算值</button></section>;
}
