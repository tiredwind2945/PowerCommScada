import {ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId} from '../data/model.mjs';
import {eventCursor,compareEventCursor,validateEquipmentEventPage} from './equipment-events.mjs';

export function defaultEventComparison(choices){
  const priority=['fire','started','feedback','fault','intrusion','open','locked','timeout','running','result','online'];
  const rank=choice=>{const i=priority.indexOf(choice.role.id);return i<0?priority.length:i;};
  return [...choices].sort((a,b)=>rank(a)-rank(b)).slice(0,4).map(choice=>choice.slotId);
}
export async function loadEquipmentEventComparison(client,{projectId,revisionId,choices,range},signal){
  if(!Array.isArray(choices)||!choices.length||choices.length>4||new Set(choices.map(choice=>choice.slotId)).size!==choices.length||choices.some(choice=>!validId(choice.pointId)||!validId(choice.slotId)))throw new ScadaApiError(400,'请选择1至4个不同的设备角色。');
  signal?.throwIfAborted();
  const controller=new AbortController(),abort=()=>controller.abort(signal.reason);signal?.addEventListener('abort',abort,{once:true});
  const unique=[...new Map(choices.map(choice=>[choice.pointId,choice])).values()],limit=Math.floor(100/unique.length);
  async function catalog(){
    const points=await Promise.all(unique.map(async choice=>{
      controller.signal.throwIfAborted();
      const body=await client.points({projectId,exactPointId:choice.pointId,expectedActiveRevisionId:revisionId,limit:1},controller.signal);controller.signal.throwIfAborted();
      if(body.activeRevisionId!==revisionId)throw new ScadaApiError(409,'已发布修订已变化，请刷新工程。');
      const point=body.points.find(point=>point.pointId===choice.pointId);
      if(!point?.canReadHistory)throw new ScadaApiError(403,`${choice.label}当前不可读取历史，请核对授权与点目录。`);
      if(!point.historySources.includes('events'))throw new ScadaApiError(409,`${choice.label}未列出事件历史来源，请核对已发布 events 策略，或取消该角色后查询。`);
      for(const mapped of choices.filter(item=>item.pointId===choice.pointId))if(!point.metadataUnavailable&&point.metadataRevisionId===revisionId&&(!mapped.role.types.includes(point.valueKind)||!mapped.role.units.includes(point.unit)))throw new ScadaApiError(409,'所选角色的类型或单位与已发布点目录不符，请刷新工程。');
      return point;
    }));
    controller.signal.throwIfAborted();return points;
  }
  try{
    const before=await catalog();
    const pages=await Promise.all(unique.map(async choice=>{
      const body=await client.history(choice.pointId,'events',range,null,controller.signal,limit);controller.signal.throwIfAborted();
      return validateEquipmentEventPage(body,{projectId,pointId:choice.pointId,range,limit});
    }));
    // Recheck every point after ALL reads, so an early point cannot retain an old grant.
    const metadata=await catalog();
    if(JSON.stringify(before)!==JSON.stringify(metadata))throw new ScadaApiError(409,'事件角色目录已变化，请重新查询。');
    const identities=new Set(),cursors=new Set(),rows=[];
    for(const page of pages)for(const sample of page.samples){
      const identity=JSON.stringify([sample.nodeId,sample.event.eventId]),cursor=eventCursor(sample),cursorKey=JSON.stringify([cursor.seconds,cursor.nanos,cursor.nodeId,cursor.streamId,cursor.sequence]);
      if(identities.has(identity)||cursors.has(cursorKey))throw new ScadaApiError(502,'多信号事件身份或流序号冲突，无法可靠对照。');
      identities.add(identity);cursors.add(cursorKey);rows.push({key:identity,sample,choices:choices.filter(choice=>choice.pointId===page.pointId),metadata:metadata.find(point=>point.pointId===page.pointId)});
    }
    rows.sort((a,b)=>compareEventCursor(eventCursor(a.sample),eventCursor(b.sample)));
    return {rows,range,limitPerPoint:limit,coverage:pages.map(page=>({pointId:page.pointId,choices:choices.filter(choice=>choice.pointId===page.pointId),count:page.samples.length,truncated:page.truncated,nextAfter:page.nextAfter})),truncated:pages.some(page=>page.truncated)};
  }catch(error){controller.abort();throw error;}finally{signal?.removeEventListener('abort',abort);}
}
