import {validCoverageReading,validPointCoverage} from '../data/coverage.mjs';
import {collectorElements,elementReferences} from './collector.mjs';
export function subscribeCollector(document,deviceKey,onUpdate,onError,env={}){
  const scene=document.scene, refs=elementReferences(collectorElements(scene,deviceKey));
  const expected=new Set(refs.map(r=>JSON.stringify([r.nodeId,r.pointId])));
  const Socket=env.WebSocket||globalThis.WebSocket,timers=env.timers||globalThis;
  let stopped=false,socket=null,timer=null,watchdog=null,sequence=0n,confirmed=false,retries=0,readings={};
  const clear=()=>{readings={};if(!stopped)onUpdate({},false);};
  const stop=()=>{stopped=true;timers.clearTimeout(timer);timers.clearTimeout(watchdog);socket?.close();};
  function connect(){
    if(stopped)return;clear();sequence=0n;confirmed=false;
    const query=new URLSearchParams({projectId:scene.projectId,screenId:scene.screenId,revisionId:document.revisionId,rowVersion:document.rowVersion});if(deviceKey)query.set('deviceKey',deviceKey);
    const url=new URL(`/api/v1/screens/subscribe?${query}`,env.baseUrl||globalThis.location.href);url.protocol=url.protocol==='https:'?'wss:':'ws:';
    const connection=new Socket(url.href);socket=connection;let accepting=true;
    const arm=()=>{timers.clearTimeout(watchdog);watchdog=timers.setTimeout(()=>{if(stopped||socket!==connection)return;accepting=false;clear();onError(new Error('画面订阅超时，状态已清除。'));connection.close();},8000);};arm();
    connection.addEventListener('message',event=>{
      if(stopped||socket!==connection||!accepting)return;
      try{
        if(typeof event.data!=='string'||event.data.length>524288)throw new Error('画面消息超限');const m=JSON.parse(event.data);
        if(m.schemaVersion!==1||m.projectId!==scene.projectId||m.screenId!==scene.screenId||m.revisionId!==document.revisionId||m.rowVersion!==document.rowVersion||m.deviceKey!==deviceKey
          ||typeof m.sequence!=='string'||!/^[1-9][0-9]{0,19}$/.test(m.sequence)||BigInt(m.sequence)!==sequence+1n
          ||m.messageType!==(confirmed?'ScreenDelta':'ScreenSnapshot')||!Array.isArray(m.points)||m.points.length>288)throw new Error('画面版本、消息顺序或范围变化，需要重新同步');
        const update={},seen=new Set();
        for(const item of m.points){const key=JSON.stringify([item.nodeId,item.pointId]);if(!expected.has(key)||seen.has(key)||!['current','stale','unavailable'].includes(item.availability))throw new Error('画面点集范围无效');seen.add(key);
          const state=item.state;
          if(item.coverage&&!validPointCoverage(item.coverage,item.availability,state?.point??null))throw new Error('逐点覆盖证据无效');
          if(item.availability==='unavailable'){if(state!==null)throw new Error('不可用点携带有效状态');}
          else if(!state||!(state.schemaVersion===1||validCoverageReading(state,item.pointId))||state.projectId!==scene.projectId||state.nodeId!==item.nodeId||state.configRevision!==document.revisionId||state.point?.pointId!==item.pointId||!state.point?.quality||!state.point?.value||state.availability!==item.availability)throw new Error('点值版本或质量信息不完整');
          update[key]={state,confirmed:state!==null};
        }
        if(!confirmed&&seen.size!==expected.size)throw new Error('初始画面快照不完整');
        arm();sequence=BigInt(m.sequence);confirmed=true;retries=0;readings={...readings,...update};onUpdate(readings,true);
      }catch(error){accepting=false;clear();onError(error);connection.close();}
    });
    connection.addEventListener('close',()=>{if(stopped||socket!==connection)return;socket=null;timers.clearTimeout(watchdog);clear();onError(new Error('连接已断开或发布/权限已变化，当前状态未确认。'));if(++retries<=5)timer=timers.setTimeout(connect,Math.min(30000,1000*2**(retries-1)));});
    connection.addEventListener('error',()=>{if(stopped||socket!==connection)return;accepting=false;clear();connection.close();});
  }
  if(refs.length>288){onError(new Error('当前画面与详情超过288点'));return stop;}
  connect();return stop;
}
