import React,{useEffect,useState} from 'react';
import {valueLabel,qualityLabel,formatPointTime} from '../data/model.mjs';
export function CalculatedValue({projectId,pointId,visible=true,onSessionExpired}){
  const [value,setValue]=useState(null),[message,setMessage]=useState('计算值待同步'),[refresh,setRefresh]=useState(0);
  useEffect(()=>{
    setValue(null);if(!visible||!projectId||!pointId)return;let stopped=false;
    const url=new URL('/api/v1/calculations/subscribe',globalThis.location.href);url.protocol=url.protocol==='https:'?'wss:':'ws:';url.search=new URLSearchParams({projectId,pointId});
    const socket=new WebSocket(url);
    socket.onmessage=event=>{if(stopped)return;try{const envelope=JSON.parse(event.data),body=envelope.point;
      if(envelope.messageType!=='CalculatedPoint'||body?.schemaVersion!==1||body.sourceKind!=='calculated'||body.projectId!==projectId||body.pointId!==pointId||!Array.isArray(body.dependencies)||!Array.isArray(body.evidence)||!body.quality||!body.calculatedAt)throw new Error();
      setValue(body);setMessage(body.availability==='current'?'当前计算结果':body.errorCode||'计算输入无效');
    }catch{setValue(null);setMessage('计算响应无法核验，请重新读取');socket.close();}};
    socket.onclose=()=>{if(!stopped){setValue(null);setMessage('计算订阅已关闭，请重新核验授权和输入状态');}};
    socket.onerror=()=>{if(!stopped){setValue(null);setMessage('计算订阅暂不可用');}};
    return()=>{stopped=true;socket.close();};
  },[projectId,pointId,visible,refresh]);
  return <section aria-label="中心计算当前值"><p role="status">{message}</p>{value&&<><strong>{value.value===null?'无有效值':valueLabel(value.value)}</strong><p>{qualityLabel(value.quality)} · 计算时间 {formatPointTime(value.calculatedAt)}</p><details><summary>计算定义和输入证据</summary><dl><dt>已发布修订</dt><dd>{value.configRevision}</dd><dt>定义摘要</dt><dd>{value.definitionSha256}</dd><dt>执行代次 / 序号</dt><dd>{value.executionId} / {value.sequence}</dd><dt>传递依赖</dt><dd>{value.dependencies.join('、')}</dd></dl>{value.evidence.map(input=><p key={input.pointId}>{input.pointId} · {input.nodeId} · {valueLabel(input.value)} · 原接收时间 {formatPointTime(input.receivedTime)}</p>)}</details></>}<button type="button" onClick={()=>setRefresh(old=>old+1)}>重新订阅计算值</button></section>;
}
