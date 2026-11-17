import {referenceKey,validValue,validQuality,validTime} from './model.mjs';
function stamp(value,source=false){
  if(typeof value!=='string')return null;const ms=Date.parse(value);if(!Number.isFinite(ms))return null;
  const time={seconds:String(Math.floor(ms/1000)),nanos:((ms%1000)+1000)%1000*1000000};if(source)Object.assign(time,{precision:'millisecond',trust:'untrusted'});return time;
}
export function localReadingState(point,current,revision){
  if(current===null)return null;
  if(!current||typeof current!=='object'||!current.quality)throw Error('实时点值无效。');
  let value;
  if(point.valueKind==='single_point')value={kind:'singlePoint',value:current.value};
  else if(point.valueKind==='double_point')value={kind:'doublePoint',value:({0:'intermediate',1:'off',2:'on',3:'indeterminate'})[current.value]};
  else if(point.valueKind==='counter')value={kind:'int64',value:String(current.value)};
  else value={kind:'float64',value:current.value};
  const q=current.quality,quality={validity:q.failure?'bad':q.blocked||q.overflow?'suspect':q.validity,freshness:q.oldData?'stale':'fresh',test:q.test,substituted:q.substituted,raw:null};
  const receivedTime=stamp(current.receiveTime),sourceTime=current.sourceTime===null?null:stamp(current.sourceTime,true);
  if(!validValue(value)||!validQuality(quality)||!validTime(receivedTime)||(current.sourceTime!==null&&!validTime(sourceTime,true)))throw Error('实时点值格式无效。');
  return {configRevision:revision,availability:quality.freshness==='stale'?'stale':'current',point:{value,quality,receivedTime,sourceTime}};
}
export function subscribeLocalPage({points,activeRevisionId,sha256},onUpdate,onError,{WebSocket:Socket=globalThis.WebSocket,baseUrl=globalThis.location.href,timers=globalThis}={}) {
  const pointsById=new Map(points.filter(p=>p.canReadRealtime&&p.sourceStatus==='active').map(p=>[p.pointId,p]));
  let ended=false,socket,timer,resyncTimer,attempts=0,epoch='',readings={};
  const clear=()=>{readings=Object.fromEntries([...pointsById.values()].map(p=>[referenceKey({nodeId:p.sources[0].nodeId,pointId:p.pointId}),{confirmed:false,state:null}]));if(!ended)onUpdate({...readings});};
  const cancelResync=()=>{if(resyncTimer!==undefined){timers.clearTimeout(resyncTimer);resyncTimer=undefined;}};
  const pending=()=>{readings=Object.fromEntries([...pointsById.values()].map(p=>{const key=referenceKey({nodeId:p.sources[0].nodeId,pointId:p.pointId});return [key,{confirmed:false,state:readings[key]?.state||null}];}));if(!ended)onUpdate({...readings});};
  function apply(entries){for(const entry of entries){const p=pointsById.get(entry.id);if(!p)throw Error('实时点范围无效。');const key=referenceKey({nodeId:p.sources[0].nodeId,pointId:p.pointId});readings[key]={confirmed:true,state:localReadingState(p,entry.current,activeRevisionId)};}onUpdate({...readings});}
  function connect(){
    if(ended||!pointsById.size)return;const url=new URL('/api/forward-local/v1/realtime',baseUrl);url.protocol=url.protocol==='https:'?'wss:':'ws:';for(const id of pointsById.keys())url.searchParams.append('pointId',id);
    try{socket=new Socket(url.href);}catch(error){onError(error);timer=timers.setTimeout(connect,1000);return;}
    const ws=socket;
    ws.addEventListener('message',event=>{if(ended||socket!==ws)return;try{
      if(typeof event.data!=='string'||event.data.length>524288)throw Error('实时消息超过容量限制。');const msg=JSON.parse(event.data);
      if(msg.schemaVersion!==1)throw Error('实时协议版本无效。');
      if(msg.type==='unavailable'){
        epoch='';cancelResync();
        if(msg.code==='RESYNC_REQUIRED'){
          pending();onError(Object.assign(Error('实时数据正在重新同步。'),{recovering:true}));
          resyncTimer=timers.setTimeout(()=>{resyncTimer=undefined;if(!ended)onError(Error('实时数据暂不可用，正在重新同步。'));},1000);
        }else {clear();onError(Error('实时数据暂不可用，正在重新同步。'));}
        return;
      }
      if(!Array.isArray(msg.points)||typeof msg.streamEpoch!=='string'||!msg.streamEpoch)throw Error('实时消息格式无效。');
      if(msg.type==='snapshot'){
        if(`local-g${msg.generation}`!==activeRevisionId||msg.sha256!==sha256)throw Object.assign(Error('配置已变化，请刷新点表。'),{status:409});
        if(msg.points.length!==pointsById.size||new Set(msg.points.map(p=>p.id)).size!==pointsById.size)throw Error('实时快照范围不匹配。');
        const next={};for(const entry of msg.points){const p=pointsById.get(entry.id);if(!p)throw Error('实时点范围无效。');const key=referenceKey({nodeId:p.sources[0].nodeId,pointId:p.pointId});next[key]={confirmed:true,state:localReadingState(p,entry.current,activeRevisionId)};}
        epoch=msg.streamEpoch;cancelResync();readings=next;onUpdate({...readings});attempts=0;
      }else if(msg.type==='changes'){if(!epoch||msg.streamEpoch!==epoch)throw Error('实时数据流已变化，请重新同步。');apply(msg.points);}
      else throw Error('未知实时消息。');
    }catch(error){cancelResync();clear();onError(error);ws.close();}});
    ws.addEventListener('close',()=>{if(ended||socket!==ws)return;socket=null;epoch='';cancelResync();clear();if(++attempts<=5){onError(Error('实时连接断开，正在重新连接。'));timer=timers.setTimeout(connect,Math.min(30000,1000*2**(attempts-1)));}else onError(Error('实时连接失败，请点击刷新。'));});
    ws.addEventListener('error',()=>ws.close());
  }
  clear();connect();return()=>{ended=true;cancelResync();if(timer)timers.clearTimeout(timer);socket?.close();};
}
