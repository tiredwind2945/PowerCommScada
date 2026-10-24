import {resolveVisiblePoints} from './model.mjs';
import {subscribeAuxiliaryPoints} from './live.mjs';

// One visible scope owns one bounded read/subscription lifecycle. Rapid local
// navigation cancels the pending read; it never carries permission evidence forward.
export function loadAuxiliaryPointScope({projectId,revisionId,pointIds},callbacks,environment={}){
  const timers=environment.timers||globalThis,resolve=environment.resolve||resolveVisiblePoints,subscribe=environment.subscribe||subscribeAuxiliaryPoints;
  const ids=[...pointIds],controller=new AbortController();let stopped=false,timer=null,retries=0,unsubscribe=()=>{};
  callbacks.onReadings({});
  const schedule=delay=>{timer=timers.setTimeout(()=>{timer=null;void load();},delay);};
  async function load(){
    try{
      const points=await resolve(projectId,revisionId,ids,controller.signal);
      if(stopped)return;
      callbacks.onMetadata(points);
      if(stopped)return;
      unsubscribe=subscribe({projectId,activeRevisionId:revisionId,points},values=>{if(!stopped)callbacks.onReadings(values);},error=>{if(!stopped)callbacks.onError(error);});
      if(stopped)unsubscribe();
    }catch(error){
      if(stopped)return;
      callbacks.onError(error);
      // Only explicit temporary authentication capacity errors are retried.
      // Each attempt uses the original authorized API again; denial is final.
      if(!stopped&&error.status===503&&error.code==='AUTH_BUSY'&&retries<2)schedule(500*2**retries++);
    }
  }
  schedule(150);
  return()=>{stopped=true;controller.abort();if(timer!==null)timers.clearTimeout(timer);timer=null;unsubscribe();};
}
