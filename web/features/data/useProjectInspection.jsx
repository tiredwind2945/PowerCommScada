import {useEffect,useRef,useState} from 'react';
import {createDataClient} from './client.mjs';
import {createForwardingClient} from '../forwarding/client.mjs';
import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validateRuntime} from '../forwarding/runtime-model.mjs';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {inspectProject,INSPECTION_TTL} from './inspection.mjs';
export function useProjectInspection({projectId,revisionId,visible,onAccessLost,refresh,pageFields}) {
  const pageKey=JSON.stringify(pageFields);
  const [state,setState]=useState({}),[tick,setTick]=useState(Date.now()),[generation,setGeneration]=useState(0);
  const cancelCurrent=useRef(()=>{});
  const callbacks=useRef(onAccessLost);callbacks.current=onAccessLost;
  useEffect(()=>subscribeAuthorityInvalidation(()=>{cancelCurrent.current();setState({});setGeneration(g=>g+1);}),[]);
  useEffect(()=>{if(!visible)return;const t=setInterval(()=>setTick(Date.now()),1000);return()=>clearInterval(t);},[visible]);
  useEffect(()=>{
    setState({});if(!visible||!projectId||!revisionId)return;
    let active=true,timer;const abort=new AbortController(),client=createDataClient({projectId,purpose:'realtime'});
    cancelCurrent.current=()=>{active=false;abort.abort();clearTimeout(timer);};
    const run=async()=>{
      if(!active)return;setState(previous=>({...previous,busy:true,error:'',progress:0}));
      const deadline=setTimeout(()=>abort.abort(),46000);
      try{
         const result=await inspectProject({client,projectId,revisionId,pageFields,signal:abort.signal,onProgress:(done,total)=>{if(active)setState(s=>({...s,progress:done,total}));},readRuntime:async signal=>{
          const startedAt=Date.now(),config=await createForwardingClient({projectId}).published(signal);
          if(config.revisionId!==revisionId)throw Error('巡检期间发布版本变化，请重新同步。');
          const body=await createScadaRequester()(`/api/v1/forwarding/runtime?${new URLSearchParams({projectId})}`,{signal});
          return {startedAt,config,result:validateRuntime(body,projectId,revisionId)};
        }});
         if(active)setState({result,busy:false,pageKey});
      }catch(error){if(active){setState({error:abort.signal.aborted?'巡检超时，未生成完整结果。请重新巡检。':error.message,busy:false});if([401,403].includes(error.status))callbacks.current?.(error);}}
      finally{clearTimeout(deadline);if(active&&!abort.signal.aborted)timer=setTimeout(run,30000);}
    };
    void run();return()=>{active=false;abort.abort();clearTimeout(timer);};
   },[projectId,revisionId,visible,generation,refresh,pageKey]);
   const result=state.pageKey===pageKey&&state.result?.projectId===projectId&&state.result?.revisionId===revisionId?state.result:null;
  return {...state,result,fresh:!!result&&visible&&tick-result.completedAt<INSPECTION_TTL,retry:()=>setGeneration(g=>g+1)};
}
