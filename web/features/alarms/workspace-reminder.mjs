import {maximumAlarmRules} from './capacity.mjs';
import {createCurrentReminder} from './reminder.mjs';

// One scoped reader, one request, no retained alarm archive. Aborted/late
// responses cannot repopulate a stopped or replaced workspace subscription.
export function createWorkspaceReminder({read,onChange,onSound=()=>{},onExpired=()=>{},now=()=>performance.now(),schedule=setTimeout,cancel=clearTimeout}){
 let enabled=false,suspended=false,disposed=false,generation=0,timer=null,controller=null;
 const reminder=createCurrentReminder();
 let view={enabled:false,suspended:false,count:null,status:'off'};
 const emit=patch=>{view={...view,...patch,enabled,suspended};onChange({...view});};
 function invalidate(){generation++;if(timer!==null)cancel(timer);timer=null;controller?.abort();controller=null;reminder.reset();}
 async function poll(){
  if(!enabled||suspended||disposed)return;
  const token=generation;const active=new AbortController();controller=active;
  const timeout=schedule(()=>active.abort(),10000);
  try{
   // Race against cancellation even if a transport ignores AbortSignal.
   const aborted=new Promise((_,reject)=>active.signal.addEventListener('abort',()=>reject(new Error('读取中断')),{once:true}));
   const body=await Promise.race([read(active.signal),aborted]);
   if(token!==generation||disposed)return;
   if(active.signal.aborted)throw new Error('读取超时');
   if(!Array.isArray(body.states)||body.states.length>maximumAlarmRules||new Set(body.states.map(item=>item.rule.ruleId)).size!==body.states.length)throw new Error('告警列表无效');
   const result=reminder.observe(body.states,now());
   emit({count:result.count,status:'current'});
   if(result.sound)onSound();
  }catch(error){
   if(token!==generation||disposed)return;
   reminder.reset();
   if(error.status===401||error.status===403){enabled=false;emit({count:null,status:'denied'});if(error.status===401)onExpired();}
   else emit({count:null,status:'unavailable'});
  }finally{
   cancel(timeout);
   if(token===generation&&!disposed){controller=null;if(enabled&&!suspended)timer=schedule(poll,5000);}
  }
 }
 return {
  start(){if(disposed||enabled)return;invalidate();enabled=true;emit({count:null,status:suspended?'paused':'loading'});void poll();},
  stop(){invalidate();enabled=false;if(!disposed)emit({count:null,status:'off'});},
  suspend(value){if(disposed||suspended===value)return;invalidate();suspended=value;emit({count:null,status:enabled?(value?'paused':'loading'):(view.status==='denied'?'denied':'off')});if(enabled&&!value)void poll();},
  snapshot:()=>({...view}),
  dispose(){invalidate();enabled=false;disposed=true;},
 };
}
