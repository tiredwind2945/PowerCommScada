import {createLocalForwardClient} from '../project/local-forward-client.mjs';
import {channelKeyFor} from './model.mjs';
import {localReadingState} from './local-live.mjs';
const nodeId='local-node',projectId='local-project';
const revision=snapshot=>`local-g${snapshot.generation}`;
const stopped=signal=>{if(signal?.aborted)throw new DOMException('已取消读取','AbortError');};
const mismatch=()=>Object.assign(Error('当前配置已变化，请刷新点表。'),{status:409});
export async function localDestinationChannelId(id) {
  const bytes=new TextEncoder().encode(JSON.stringify(['channel','local-project',id,'']));
  const hash=await globalThis.crypto.subtle.digest('SHA-256',bytes);
  return `fw-channel-${Array.from(new Uint8Array(hash),b=>b.toString(16).padStart(2,'0')).join('').slice(0,40)}`;
}
export function createLocalDataClient({fetchImpl}={}) {
  const local=createLocalForwardClient({fetchImpl});let pending,directoryPending,filteredCache,sortedPoints;
  const memo=(load,get,set,signal)=>{stopped(signal);let pending=get();if(!pending){pending=load().catch(error=>{set(null);throw error;});set(pending);}return pending.then(result=>{stopped(signal);return result;});};
  const directory=signal=>memo(()=>local.directory(),()=>directoryPending,value=>{directoryPending=value;},signal);
  const read=async signal=>{
    const summary=await directory(signal);
    const snapshot=await memo(()=>local.read(),()=>pending,value=>{pending=value;},signal);
    if(snapshot.generation!==summary.generation||snapshot.sha256!==summary.sha256)throw mismatch();
    return snapshot;
  };
  const check=(snapshot,expected)=>{if(expected&&expected!==revision(snapshot))throw mismatch();};
  const inputs=(p,c)=>[{nodeId,channelId:p.channelId,bindingId:p.id,enabled:(p.enabled??true)&&(c?.enabled??true)}];
  // Keep only one filtered set. Index scans and page changes reuse it instead of
  // repeatedly sorting and materializing the entire configuration for each batch.
  function matchingPoints(snapshot,fields){
    const key=JSON.stringify([fields.destinationId||'',fields.exactPointId||'',fields.channelKey||'',fields.q||'',fields.pointKind||'']);
    if(filteredCache?.key===key)return filteredCache.points;
    if(!sortedPoints)sortedPoints=[...snapshot.configuration.points].sort((a,b)=>a.id<b.id?-1:a.id>b.id?1:0);
    const selected=fields.destinationId?new Set(snapshot.configuration.mappings.filter(m=>m.destinationId===fields.destinationId&&m.enabled!==false).map(m=>m.pointId)):null;
    const channelIds=fields.channelKey?new Set(snapshot.configuration.channels.filter(c=>channelKeyFor({nodeId,channelId:c.id})===fields.channelKey).map(c=>c.id)):null;
    const query=fields.q?.toLowerCase();
    const points=sortedPoints.filter(p=>(!selected||selected.has(p.id))&&(!fields.exactPointId||fields.exactPointId===p.id)&&(!channelIds||channelIds.has(p.channelId))&&(!query||p.name.toLowerCase().includes(query))&&(!fields.pointKind||(fields.pointKind==='signal'?['single_point','double_point'].includes(p.type):fields.pointKind==='measurement'?p.type==='analog':!['single_point','double_point','analog'].includes(p.type))));
    filteredCache={key,points};return points;
  }
  function pointPage(snapshot,fields,indexOnly){
    const all=matchingPoints(snapshot,fields),after=fields.afterPointId||'';
    let lo=0,hi=all.length;while(lo<hi){const mid=(lo+hi)>>>1;if(all[mid].id<=after)lo=mid+1;else hi=mid;}
    const end=Math.min(all.length,lo+(fields.limit||100)),slice=all.slice(lo,end);
    const channels=indexOnly?null:new Map(snapshot.configuration.channels.map(c=>[c.id,c]));
    const points=slice.map(p=>indexOnly?{pointId:p.id}:{pointId:p.id,name:p.name,unit:p.unit||'',valueKind:p.type,metadataRevisionId:revision(snapshot),metadataUnavailable:false,sourceStatus:(p.enabled??true)&&(channels.get(p.channelId)?.enabled??true)?'active':'disabled',historyRecording:'disabled',canReadRealtime:true,canReadHistory:false,sources:inputs(p,channels.get(p.channelId)),historySources:[]});
    return {schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:revision(snapshot),indexFingerprint:snapshot.sha256,points,nextAfterPointId:end<all.length?slice.at(-1).id:null};
  }
  return {
    async projects(_fields={},signal){const s=await directory(signal);return {schemaVersion:1,purpose:'realtime',projects:[{projectId,name:'采集转发',status:'active',activeRevisionId:revision(s)}],nextAfterProjectId:null};},
    async channels(fields,signal){const s=await directory(signal);check(s,fields.expectedActiveRevisionId);const all=s.configuration.channels.map(c=>({channelKey:channelKeyFor({nodeId,channelId:c.id}),nodeId,channelId:c.id,name:c.name,archived:false})).sort((a,b)=>a.channelKey<b.channelKey?-1:a.channelKey>b.channelKey?1:0).filter(c=>c.channelKey>(fields.afterChannelKey||''));const rows=all.slice(0,fields.limit||100);return {schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:revision(s),channels:rows,nextAfterChannelKey:all.length>rows.length?rows.at(-1).channelKey:null};},
    async points(fields,signal){const s=await read(signal);check(s,fields.expectedActiveRevisionId);return pointPage(s,fields,false);},
    async pointIndex(fields,signal){const s=await read(signal);check(s,fields.expectedActiveRevisionId);return pointPage(s,fields,true);},
    async pointSet(references,expected,points,signal){const s=await read(signal);check(s,expected);const result=await local.points(references.map(r=>r.pointId));stopped(signal);if(result.generation!==s.generation||result.sha256!==s.sha256)throw mismatch();const byId=new Map(points.map(p=>[p.pointId,p]));if(result.points.length!==references.length||new Set(result.points.map(p=>p.id)).size!==references.length)throw Error('实时点集范围无效。');return {points:result.points.map(entry=>{const p=byId.get(entry.id);if(!p)throw Error('实时点集范围无效。');return {pointId:entry.id,state:localReadingState(p,entry.current,expected)};})};},
    async configuration(signal){return directory(signal);},
    async channelsStatus(ids,snapshot){
      if(!ids.length)return {channels:[]};
      const result=await local.channels(ids);
      if(snapshot&&(result.generation!==snapshot.generation||result.sha256!==snapshot.sha256))throw mismatch();
      const seen=new Set();
      if(!Array.isArray(result.channels)||result.channels.length!==ids.length||result.channels.some(c=>!ids.includes(c.id)||seen.has(c.id)||!['running','connecting','initializing','starting','disconnected','error','stopped','stopping','unavailable'].includes(c.state)||(seen.add(c.id),false)))throw Error('通道状态响应无效。');
      return result;
    },
  };
}
