import {createPublishedPageClient} from '../project/published-client.mjs';
import {RuntimeTroubleshooting} from './RuntimeTroubleshooting.jsx';
import React, {useEffect, useState} from 'react';
import {createForwardingClient} from './client.mjs';
import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validateRuntime} from './runtime-model.mjs';
import './runtime-status.css';
export function RuntimeStatus({projectId, activeRevisionId, visible, onSessionExpired, onPoints, onConfigure, openReference, detailRequest, onPublishedConfiguration, onRuntimeSnapshot, onInputConfiguration}) {
  const [selected,setSelected]=useState(openReference?.projectId===projectId?openReference:null);
  const [state,setState]=useState({loading:true}),[clock,setClock]=useState(0);
  useEffect(()=>{setSelected(openReference?.projectId===projectId?openReference:null);},[projectId,openReference?.nonce]);
  useEffect(()=>{
    if(!projectId||!visible)return;
    let current=true,timer,config=null;const abort=new AbortController();
    setState({loading:true});
    const poll=async()=>{
      let failed=false;
      try {
        if(globalThis.document.hidden)return;
        const request=createScadaRequester();
        const started=performance.now();
        // The authorized published configuration can populate the tree while
        // the independent runtime observation is still being read.
        const initialConfig=!config ? createForwardingClient({projectId}).published(abort.signal).then(value=>{
          if(current&&!failed&&activeRevisionId&&value.revisionId===activeRevisionId) onPublishedConfiguration?.(value);
          return {value};
        },error=>({error})) : null;
        const observation=await request(`/api/v1/forwarding/runtime?${new URLSearchParams({projectId})}`,{signal:abort.signal});
        if(!config||config.revisionId!==observation.revisionId){
          const loaded=initialConfig ? await initialConfig : await createForwardingClient({projectId}).published(abort.signal).then(value=>({value}),error=>({error}));
          if(loaded.error)throw loaded.error;
          config=loaded.value;
        }
        const result=validateRuntime(observation,projectId,config.revisionId);
        if(current){setState({config,result,started});onPublishedConfiguration?.(config);onRuntimeSnapshot?.({result,started});}
      } catch(error) {
        failed=true;
        if(current) {setState({error:error.status===404?'尚无已发布配置。':error.message||'运行状态暂不可用。'});onPublishedConfiguration?.(null);onRuntimeSnapshot?.(null);if(error.status===401)onSessionExpired?.();}
      } finally {if(current)timer=setTimeout(poll,1000);}
    };
    void poll();const expiry=setInterval(()=>setClock(performance.now()),1000);
    return ()=>{current=false;abort.abort();clearTimeout(timer);clearInterval(expiry);};
  },[projectId,activeRevisionId,visible]);
  const revisionId=state.result?.revisionId;
  useEffect(()=>{
    if(!detailRequest||detailRequest.projectId!==projectId||detailRequest.revisionId!==state.result?.revisionId)return;
    const node=state.result.nodes.find(item=>item.nodeId===detailRequest.nodeId);
    const output=detailRequest.destinationId&&node?.outputs.find(item=>item.destinationId===detailRequest.destinationId);
    setSelected({...detailRequest,channelId:detailRequest.destinationId?output?.channelId:detailRequest.channelId});
  },[detailRequest]);
  useEffect(()=>{
    onInputConfiguration?.(null);
    if(!visible||!projectId||!revisionId)return;
    let current=true,timer;const abort=new AbortController();
    const read=async()=>{
      try{if(globalThis.document.hidden)return;const body=await createPublishedPageClient({projectId,revisionId}).read({limit:1},abort.signal);if(current){const inputs={projectId,revisionId,channels:body.channels};onInputConfiguration?.(inputs);}}
      catch(error){if(current){const inputs={projectId,revisionId,error:error.status===403?'无权读取采集地址':error.message||'采集地址暂不可用'};onInputConfiguration?.(inputs);if(error.status===401)onSessionExpired?.();}}
      finally{if(current)timer=setTimeout(read,30000);}
    };
    void read();return()=>{current=false;abort.abort();clearTimeout(timer);};
  },[projectId,revisionId,visible]);
  if(!visible||!projectId)return null;
  return <section className="pc-forward-runtime" aria-label="通道运行详情">
    {state.error && <p className="pc-runtime-inline-error" role="alert">运行状态暂不可用：{state.error}</p>}
    {selected&&state.result&&<><div className="pc-runtime-backdrop" aria-hidden="true" onClick={()=>setSelected(null)}/><RuntimeTroubleshooting key={`${selected.revisionId}:${selected.destinationId||selected.channelId}`} target={selected} config={state.config} result={state.result} fresh={(()=>{const o=state.result.nodes.find(n=>n.nodeId===selected.nodeId)?.observation;return o?.status==='current'&&Math.max(clock,performance.now())-state.started<o.validForMillis;})()} onClose={()=>setSelected(null)} onPoints={onPoints} onConfigure={onConfigure} onSessionExpired={onSessionExpired}/></>}
  </section>;
}
