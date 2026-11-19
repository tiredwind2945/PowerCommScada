import {sha256Hex} from '../../shared/crypto/browser-crypto.mjs';
import {createLocalForwardClient} from '../project/local-forward-client.mjs';
import {channelKeyFor} from './model.mjs';
import {localReadingState} from './local-live.mjs';
const nodeId='local-node',projectId='local-project';
const revision=snapshot=>`local-g${snapshot.generation}`;
const stopped=signal=>{if(signal?.aborted)throw new DOMException('已取消读取','AbortError');};
const mismatch=()=>Object.assign(Error('当前配置已变化，请刷新点表。'),{status:409});
export async function localDestinationChannelId(id) {
  const bytes=new TextEncoder().encode(JSON.stringify(['channel','local-project',id,'']));
  const hash=await sha256Hex(bytes);
  return `fw-channel-${hash.slice(0,40)}`;
}
export function createLocalDataClient({fetchImpl}={}) {
  const local=createLocalForwardClient({fetchImpl});let directoryPending,catalogCache;
  const memo=(load,get,set,signal)=>{stopped(signal);let pending=get();if(!pending){pending=load().catch(error=>{set(null);throw error;});set(pending);}return pending.then(result=>{stopped(signal);return result;});};
  const directory=signal=>memo(()=>local.directory(),()=>directoryPending,value=>{directoryPending=value;},signal);
  const check=(snapshot,expected)=>{if(expected&&expected!==revision(snapshot))throw mismatch();};
  async function catalog(fields,signal) {
    const snapshot=await directory(signal);check(snapshot,fields.expectedActiveRevisionId);
    const channel=fields.channelKey?snapshot.configuration.channels.find(c=>channelKeyFor({nodeId,channelId:c.id})===fields.channelKey):null;
    if(fields.channelKey&&!channel)throw mismatch();
    const filter={generation:snapshot.generation,sha256:snapshot.sha256,channelId:channel?.id||'',destinationId:fields.destinationId||'',pointId:fields.exactPointId||'',q:fields.q||'',kind:fields.pointKind||''};
    const key=JSON.stringify(filter), params={...filter,after:fields.afterPointId||'',limit:String(fields.limit||100),order:'source'};
    const result=await local.catalog(params,signal);stopped(signal);
    if(result.generation!==snapshot.generation||result.sha256!==snapshot.sha256)throw mismatch();
    const data=result.catalog;
    if(!data||!Array.isArray(data.points)||data.points.length>Number(params.limit)||!Number.isSafeInteger(data.count)||data.count<0||!Array.isArray(data.cursors)||!(data.nextAfterPointId===null||typeof data.nextAfterPointId==='string'))throw Error('点表响应无效。');
    const ids=data.points.map(p=>p.id);
    if(ids.some(id=>typeof id!=='string'||!id||id===params.after)||new Set(ids).size!==ids.length||data.nextAfterPointId!==null&&data.nextAfterPointId!==ids.at(-1))throw Error('点表响应范围无效。');
    if(data.cursors.length && (data.cursors.length!==Math.max(1,Math.ceil(data.count/100))||data.cursors[0]!==''||data.cursors.some((id,i)=>typeof id!=='string'||i>0&&!id)||new Set(data.cursors).size!==data.cursors.length))throw Error('点表分页响应无效。');
    catalogCache={key,count:data.count,cursors:data.cursors,fingerprint:snapshot.sha256};
    return {snapshot,data,index:{key,count:data.count,cursors:data.cursors,fingerprint:snapshot.sha256}};
  }
  function pointPage(snapshot,data,indexOnly){
    const points=data.points.map(p=>indexOnly?{pointId:p.id}:{pointId:p.id,name:p.name,unit:p.unit||'',valueKind:p.type,sourceOrdinal:Number.isSafeInteger(p.sourceOrder)&&p.sourceOrder>0?p.sourceOrder:null,metadataRevisionId:revision(snapshot),metadataUnavailable:false,sourceStatus:(p.enabled??true)&&p.channelEnabled?'active':'disabled',historyRecording:'disabled',canReadRealtime:true,canReadHistory:false,sources:[{nodeId,channelId:p.channelId,bindingId:p.id,enabled:(p.enabled??true)&&p.channelEnabled}],historySources:[]});
    return {schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:revision(snapshot),indexFingerprint:snapshot.sha256,points,nextAfterPointId:data.nextAfterPointId};
  }
  return {
    async projects(_fields={},signal){const s=await directory(signal);return {schemaVersion:1,purpose:'realtime',projects:[{projectId,name:'采集转发',status:'active',activeRevisionId:revision(s)}],nextAfterProjectId:null};},
    async channels(fields,signal){const s=await directory(signal);check(s,fields.expectedActiveRevisionId);const all=s.configuration.channels.map(c=>({channelKey:channelKeyFor({nodeId,channelId:c.id}),nodeId,channelId:c.id,name:c.name,archived:false})).sort((a,b)=>a.channelKey<b.channelKey?-1:a.channelKey>b.channelKey?1:0).filter(c=>c.channelKey>(fields.afterChannelKey||''));const rows=all.slice(0,fields.limit||100);return {schemaVersion:1,purpose:'realtime',projectId,activeRevisionId:revision(s),channels:rows,nextAfterChannelKey:all.length>rows.length?rows.at(-1).channelKey:null};},
    async points(fields,signal){const {snapshot,data}=await catalog(fields,signal);return pointPage(snapshot,data,false);},
    async pointIndex(fields,signal){const {snapshot,data}=await catalog(fields,signal);return pointPage(snapshot,data,true);},
    async completePointIndex(fields,expected,fingerprint,signal){
      const s=await directory(signal);check(s,expected);
      const channel=fields.channelKey?s.configuration.channels.find(c=>channelKeyFor({nodeId,channelId:c.id})===fields.channelKey):null;
      if(fields.channelKey&&!channel)throw mismatch();
      const key=JSON.stringify({generation:s.generation,sha256:s.sha256,channelId:channel?.id||'',destinationId:fields.destinationId||'',pointId:fields.exactPointId||'',q:fields.q||'',kind:fields.pointKind||''});
      const index=catalogCache?.key===key?catalogCache:(await catalog({...fields,expectedActiveRevisionId:expected,limit:1},signal)).index;
      if(index.fingerprint!==fingerprint||!index.cursors.length)throw Error('点表超过分页统计预算。');
      return {cursors:[...index.cursors],count:index.count,complete:true,fingerprint};
    },
    async pointSet(references,expected,points,signal){const s=await directory(signal);check(s,expected);const result=await local.points(references.map(r=>r.pointId));stopped(signal);if(result.generation!==s.generation||result.sha256!==s.sha256)throw mismatch();const byId=new Map(points.map(p=>[p.pointId,p]));if(result.points.length!==references.length||new Set(result.points.map(p=>p.id)).size!==references.length)throw Error('实时点集范围无效。');return {points:result.points.map(entry=>{const p=byId.get(entry.id);if(!p)throw Error('实时点集范围无效。');return {pointId:entry.id,state:localReadingState(p,entry.current,expected)};})};},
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
