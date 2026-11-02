import {ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId,validUnsigned,validPoint,validTime} from '../data/model.mjs';
import {monitoringProfile,compatibleMonitoringSlot} from './monitoring.mjs';

const fail=message=>{throw new ScadaApiError(502,message);};
const id=value=>validId(value)&&!/[\r\n]/.test(value);
const instant=time=>BigInt(time.seconds)*1000000000n+BigInt(time.nanos);
export function equipmentEventChoices(device){
  const monitoring=device?.auxiliaryMonitoring,profile=monitoringProfile(monitoring?.profileId);
  if(!profile)return [];
  return profile.roles.flatMap(role=>{
    const signals=monitoring.signals.filter(signal=>signal.role===role.id);
    if(signals.length!==1)return [];
    const signal=signals[0],slot=device.slots.find(slot=>slot.slotId===signal.slotId),bindings=device.pointBindings.filter(binding=>binding.slotId===signal.slotId);
    if(!compatibleMonitoringSlot(role,slot)||bindings.length!==1||!id(bindings[0].pointId)||role.types.includes('single_point')&&typeof signal.activeValue!=='boolean')return [];
    return [{slotId:signal.slotId,pointId:bindings[0].pointId,label:role.label,role,activeValue:signal.activeValue}];
  });
}
export function eventCursor(sample){
  return {...sample.event.receivedTime,nodeId:sample.nodeId,streamId:sample.streamId,sequence:sample.event.sequence};
}
export function compareEventCursor(a,b){
  for(const [left,right] of [[instant(a),instant(b)],[a.nodeId,b.nodeId],[a.streamId,b.streamId],[BigInt(a.sequence),BigInt(b.sequence)]])if(left!==right)return left<right?-1:1;
  return 0;
}
export function validateEquipmentEventPage(body,{projectId,pointId,range,after=null,limit=100}){
  if(!Number.isInteger(limit)||limit<1||limit>100)fail('设备事件单页预算无效。');
  if(body?.schemaVersion!==1||body.projectId!==projectId||body.pointId!==pointId||!Array.isArray(body.samples)||body.samples.length>limit||typeof body.truncated!=='boolean')fail('设备事件返回范围无效。');
  if(!validTime(body.from)||!validTime(body.through)||instant(body.from)!==instant(range.from)||instant(body.through)!==instant(range.through))fail('设备事件返回时间窗无效。');
  const seen=new Set();let previous=after;
  for(const sample of body.samples){
    const e=sample?.event;
    if(sample?.projectId!==projectId||!id(sample.nodeId)||!id(sample.streamId)||!e||e.eventKind!=='pointTransition'||!id(e.eventId)||!id(e.effectiveConfigRevision)||!validUnsigned(e.sequence)||e.sequence==='0'||!validPoint(e,pointId)||!['live','replay'].includes(e.origin)||!(e.sourceEventId===null||typeof e.sourceEventId==='string'&&e.sourceEventId.length>0&&e.sourceEventId.length<=256)||!(e.sourceSequence===null||validUnsigned(e.sourceSequence)))fail('设备事件原始来源或类型无效。');
    if(!id(e.bindingId)||!id(e.channelId)||e.quality.raw&&!id(e.quality.raw.protocol)||e.sourceTime&&e.sourceTime.nanos%({second:1000000000,millisecond:1000000,microsecond:1000}[e.sourceTime.precision]||1)!==0)fail('设备事件来源或源时标精度无效。');
    const key=JSON.stringify([sample.nodeId,e.eventId]),cursor=eventCursor(sample);
    if(seen.has(key)||instant(cursor)<instant(range.from)||instant(cursor)>=instant(range.through)||previous&&compareEventCursor(cursor,previous)<=0)fail('设备事件顺序、身份或时间范围无效。');
    seen.add(key);previous=cursor;
  }
  const next=body.nextAfter??null;
  if(body.truncated?(!previous||!body.samples.length||!next||!validTime(next)||!id(next.nodeId)||!id(next.streamId)||!validUnsigned(next.sequence)||compareEventCursor(next,previous)!==0):next!==null)fail('设备事件游标与本页末条不匹配。');
  return {...body,nextAfter:next};
}
export async function loadEquipmentEvents(client,{projectId,revisionId,choice,range,after=null},signal){
  const fields={projectId,exactPointId:choice.pointId,expectedActiveRevisionId:revisionId,limit:1};
  async function catalog(){
    signal?.throwIfAborted();
    const body=await client.points(fields,signal);signal?.throwIfAborted();
    if(body.activeRevisionId!==revisionId)throw new ScadaApiError(409,'已发布修订已变化，请刷新工程。');
    const point=body.points.find(point=>point.pointId===choice.pointId);
    if(!point?.canReadHistory)throw new ScadaApiError(403,'此角色点当前不可读取历史，请核对授权与点目录。');
    return point;
  }
  const before=await catalog();
  if(!before.historySources.includes('events'))return {samples:[],nextAfter:null,truncated:false,metadata:before,unavailable:true};
  const result=validateEquipmentEventPage(await client.history(choice.pointId,'events',range,after,signal),{projectId,pointId:choice.pointId,range,after});
  const metadata=await catalog();
  if(JSON.stringify(before)!==JSON.stringify(metadata))throw new ScadaApiError(409,'角色点目录已变化，请刷新后重新查询。');
  return {...result,metadata,unavailable:false};
}
// A historical role label is only safe with the same revision AND input source.
// Never reinterpret an older revision with today's boolean polarity.
export function eventRoleLabel(sample,choice,revisionId,metadata){
  const e=sample.event,sources=metadata?.sources.filter(source=>source.enabled)||[];
  if(e.effectiveConfigRevision!==revisionId||metadata?.metadataRevisionId!==revisionId||metadata?.metadataUnavailable||metadata?.sourceStatus!=='active'||sources.length!==1||sources[0].nodeId!==sample.nodeId||sources[0].bindingId!==e.bindingId||sources[0].channelId!==e.channelId)return '历史修订或来源，仅展示原值';
  if(e.quality.validity!=='good'||e.quality.freshness!=='fresh'||e.quality.test||e.quality.substituted)return '当时品质异常，仅展示原值';
  if(e.value.kind!=='singlePoint'||!choice.role.types.includes('single_point')||typeof choice.activeValue!=='boolean')return '角色量测原值';
  return `当时状态：${e.value.value===choice.activeValue?choice.role.on:choice.role.off}`;
}
