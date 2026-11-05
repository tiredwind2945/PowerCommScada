import {readContinuousDirectory} from './continuous.mjs';
import {pageReferences, referenceKey, uniqueSource, qualityTone} from './model.mjs';

export const inspectionFilters = [['issues','仅看异常'],['connection','连接异常'],['stale','数据陈旧'],['quality','质量异常'],['forwarding','转发拒绝关联点'],['unchecked','待核验']];
export const INSPECTION_TTL = 60000;
export function classifyInspectionPoint(point, item, channel, forwarding) {
  const flags=[];
  if (point.sourceStatus !== 'active' || !point.canReadRealtime || !item?.state) flags.push('unchecked');
  else {
    const s=item.state;
    if(s.configRevision!==point.metadataRevisionId || s.availability!=='current' || s.point.quality.freshness==='stale')flags.push('stale');
    if(qualityTone(s.point.quality)!=='good')flags.push('quality');
  }
  if(!channel||channel.state==='unavailable')flags.push('unchecked');
  if(channel && ['disconnected','error','stopped','stopping','connecting','initializing','starting'].includes(channel.state))flags.push('connection');
  if(forwarding)flags.push('forwarding');
  return [...new Set(flags)];
}
// Bounded sequential read, not a simultaneous RTDB snapshot. Never return partial counts.
export async function inspectProject({client, projectId, revisionId, signal, readRuntime, pageFields, onProgress=()=>{}, now=()=>Date.now()}) {
  const startedAt=now();
  const check=()=>{if(signal.aborted)throw new DOMException('巡检已取消','AbortError');if(now()-startedAt>45000)throw Error('全工程巡检超过 45 秒预算，未生成部分统计。请重试。');};
  check();
  const readCatalog=()=>pageFields?client.points({...pageFields,projectId,expectedActiveRevisionId:revisionId,limit:100},signal):readContinuousDirectory(client,{projectId,expectedActiveRevisionId:revisionId},signal);
  const catalog=await readCatalog();check();
  if(!catalog || catalog.activeRevisionId!==revisionId)throw Error('巡检期间工程版本已变化，请重新同步。');
  const refs=pageReferences(catalog.points), samples=new Map();
  for(let i=0;i<refs.length;i+=32){
    check();const batch=refs.slice(i,i+32);
    const body=await client.pointSet(batch,revisionId,catalog.points,signal);check();
    for(const item of body.points)samples.set(referenceKey(item),item);
    onProgress(Math.min(refs.length,i+32),refs.length);
  }
  const runtime=await readRuntime(signal);check();
  const channels=new Map(),rejected=new Set();let uncheckedNodes=0;
  for(const node of runtime.result.nodes){
    // Do not use expired connection observations as current diagnoses.
    if(node.observation.status!=='current'||now()-runtime.startedAt>=node.observation.validForMillis){uncheckedNodes++;continue;}
    for(const row of node.observation.runtimeStatistics)channels.set(JSON.stringify([node.nodeId,row.channelId]),row);
    for(const output of node.outputs){
      const row=node.observation.runtimeStatistics.find(r=>r.channelId===output.channelId);
      if(row&&BigInt(row.udp?.rejectedRequests??row.failedRequests)>0n)
        for(const m of runtime.config.configuration.mappings)if(m.destinationId===output.destinationId&&m.enabled)rejected.add(m.sourcePointId);
    }
  }
  // Reauthorize and freeze the complete directory again before publishing counts.
  const final=await readCatalog();check();
  if(!final||JSON.stringify(final)!==JSON.stringify(catalog))throw Error('巡检期间工程目录或授权范围变化，已丢弃本次统计。');
  const rows=catalog.points.map(point=>{const source=uniqueSource(point);return {point,flags:classifyInspectionPoint(point,source?samples.get(referenceKey({nodeId:source.nodeId,pointId:point.pointId})):null,source?channels.get(JSON.stringify([source.nodeId,source.channelId])):null,rejected.has(point.pointId))};});
  const counts=Object.fromEntries(inspectionFilters.map(([key])=>[key,rows.filter(r=>key==='issues'?r.flags.some(f=>f!=='unchecked'):r.flags.includes(key)).length]));
  return {projectId,revisionId,startedAt,completedAt:now(),rows,counts,total:rows.length,uncheckedNodes};
}
export function inspectionIds(result,filter) {
  return new Set(result.rows.filter(r=>filter==='issues'?r.flags.some(f=>f!=='unchecked'):r.flags.includes(filter)).map(r=>r.point.pointId));
}
