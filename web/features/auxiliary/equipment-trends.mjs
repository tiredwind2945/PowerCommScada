import {ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId,validUnsigned,validTime,validPoint,validValue,valueLabel} from '../data/model.mjs';
import {equipmentEventChoices} from './equipment-events.mjs';

const id=value=>validId(value)&&!/[\r\n]/.test(value);
const stamp=time=>BigInt(time.seconds)*1000000000n+BigInt(time.nanos);
const fail=message=>{throw new ScadaApiError(502,message);};
export function equipmentTrendChoices(device){
  return equipmentEventChoices(device).filter(choice=>choice.role.types.every(type=>['analog','counter'].includes(type))).map(choice=>({...choice,unit:device.slots.find(slot=>slot.slotId===choice.slotId).unit}));
}
export const historySampleKey=sample=>JSON.stringify([sample.nodeId,sample.instanceId,sample.streamId,sample.sessionEpoch,sample.sequence]);
function compareSamples(a,b){
  for(const [left,right] of [[stamp(a.point.receivedTime),stamp(b.point.receivedTime)],[a.nodeId,b.nodeId],[a.instanceId,b.instanceId],[a.streamId,b.streamId],[BigInt(a.sessionEpoch),BigInt(b.sessionEpoch)],[BigInt(a.sequence),BigInt(b.sequence)]])if(left!==right)return left<right?-1:1;
  return 0;
}
export function validateEquipmentTrendPage(body,{projectId,pointIds,range}){
  const limit=Math.floor(100/pointIds.length);
  if(body?.schemaVersion!==1||body.projectId!==projectId||body.sampling!=='raw'||body.requestedMaxSamples!==100||body.limitPerPoint!==limit||!validTime(body.from)||!validTime(body.through)||stamp(body.from)!==stamp(range.from)||stamp(body.through)!==stamp(range.through)||!Array.isArray(body.series)||body.series.length!==pointIds.length||new Set(body.series.map(series=>series?.pointId)).size!==pointIds.length)fail('设备趋势返回范围、模式或预算无效。');
  for(const series of body.series){
    if(!pointIds.includes(series?.pointId)||typeof series.truncated!=='boolean'||!Array.isArray(series.samples)||series.samples.length>limit||series.truncated&&series.samples.length!==limit)fail('设备趋势点集或单点预算无效。');
    const seen=new Set();let previous=null;
    for(const sample of series.samples){
      if(!id(sample?.nodeId)||!id(sample.instanceId)||!id(sample.streamId)||!id(sample.configRevision)||!validUnsigned(sample.sessionEpoch)||!validUnsigned(sample.sequence)||!validPoint(sample.point,series.pointId)||!id(sample.point.bindingId)||!id(sample.point.channelId))fail('设备趋势样本身份或类型无效。');
      const identity=historySampleKey(sample);
      if(seen.has(identity)||previous&&compareSamples(sample,previous)<=0||stamp(sample.point.receivedTime)<stamp(range.from)||stamp(sample.point.receivedTime)>=stamp(range.through))fail('设备趋势样本重复、顺序或时间范围无效。');
      if(sample.point.quality.raw&&!id(sample.point.quality.raw.protocol)||sample.point.sourceTime&&sample.point.sourceTime.nanos%({second:1000000000,millisecond:1000000,microsecond:1000}[sample.point.sourceTime.precision]||1)!==0)fail('设备趋势原始品质或源时间精度无效。');
      seen.add(identity);previous=sample;
    }
  }
  return body;
}
export async function loadEquipmentTrends(client,{projectId,revisionId,choices,range},signal){
  if(!choices.length||choices.length>4||new Set(choices.map(choice=>choice.slotId)).size!==choices.length)throw new ScadaApiError(400,'请选择1至4个不同量测角色。');
  signal?.throwIfAborted();
  const controller=new AbortController(),abort=()=>controller.abort(signal.reason);signal?.addEventListener('abort',abort,{once:true});
  const unique=[...new Map(choices.map(choice=>[choice.pointId,choice])).values()],pointIds=unique.map(choice=>choice.pointId);
  async function catalog(){
    const result=await Promise.all(unique.map(async choice=>{
      const body=await client.points({projectId,exactPointId:choice.pointId,expectedActiveRevisionId:revisionId,limit:1},controller.signal);controller.signal.throwIfAborted();
      if(body.activeRevisionId!==revisionId)throw new ScadaApiError(409,'已发布修订已变化，请刷新工程。');
      const point=body.points.find(point=>point.pointId===choice.pointId);
      if(!point?.canReadHistory)throw new ScadaApiError(403,'所选量测当前不可读取历史，请核对授权与点目录。');
      if(!point.historySources.includes('realtime'))throw new ScadaApiError(409,`${choice.label}未列出实时增量历史来源，请核对已发布策略或改查SOE。`);
      for(const role of choices.filter(item=>item.pointId===choice.pointId))if(!point.metadataUnavailable&&point.metadataRevisionId===revisionId&&(point.unit!==role.unit||!role.role.types.includes(point.valueKind)))throw new ScadaApiError(409,'量测角色的点类型或单位与已发布目录不符，请刷新工程。');
      return point;
    }));
    controller.signal.throwIfAborted();return result;
  }
  try{
    const before=await catalog();
    const body=validateEquipmentTrendPage(await client.trends(pointIds,range,controller.signal),{projectId,pointIds,range});
    const metadata=await catalog();
    if(JSON.stringify(before)!==JSON.stringify(metadata))throw new ScadaApiError(409,'量测目录已变化，请刷新后重新查询。');
    return {...body,metadata,range};
  }catch(error){controller.abort();throw error;}finally{signal?.removeEventListener('abort',abort);}
}
export function trendSampleReason(sample,choice,revisionId,metadata){
  const point=sample.point,sources=metadata?.sources.filter(source=>source.enabled)||[];
  if(sample.configRevision!==revisionId||metadata?.metadataRevisionId!==revisionId||metadata?.metadataUnavailable||metadata?.sourceStatus!=='active'||metadata.unit!==choice.unit||!choice.role.types.includes(metadata.valueKind)||sources.length!==1||sources[0].nodeId!==sample.nodeId||sources[0].bindingId!==point.bindingId||sources[0].channelId!==point.channelId)return '历史修订/来源/单位待核对';
  if(!validValue(point.value)||!(['int64','uint64','decimal',...(choice.role.types.includes('analog')?['float64']:[])].includes(point.value.kind)))return '非此角色量测类型';
  if(point.quality.validity!=='good'||point.quality.freshness!=='fresh'||point.quality.test||point.quality.substituted)return '品质异常，仅保留原值';
  return '';
}
// Convert exact integer/decimal values before scaling. A float's shortest
// round-trip decimal is enough for display, never an analytical calculation.
function decimal(value){
  if(value.kind==='decimal')return {coefficient:BigInt(value.coefficient),exponent:-value.scale};
  if(value.kind==='int64'||value.kind==='uint64')return {coefficient:BigInt(value.value),exponent:0};
  const [,sign,integer,fraction='',exponent='0']=String(value.value).match(/^(-?)(\d+)(?:\.(\d+))?(?:e([+-]?\d+))?$/);
  return {coefficient:BigInt(sign+integer+fraction),exponent:Number(exponent)-fraction.length};
}
const ratio=(numerator,denominator)=>Number(numerator*1000000n/denominator)/1000000;
export function plotEquipmentTrend(samples,choice,revisionId,metadata,range){
  const omitted=new Map(),eligible=[];
  for(const sample of samples){const reason=trendSampleReason(sample,choice,revisionId,metadata);if(reason)omitted.set(reason,(omitted.get(reason)||0)+1);else eligible.push(sample);}
  const omissions=[...omitted].map(([reason,count])=>({reason,count}));
  if(!eligible.length)return {points:[],omissions};
  const values=eligible.map(sample=>decimal(sample.point.value)),exponent=Math.min(...values.map(value=>value.exponent));
  const scaled=values.map(value=>value.coefficient*10n**BigInt(value.exponent-exponent));
  const minimum=scaled.reduce((a,b)=>a<b?a:b),maximum=scaled.reduce((a,b)=>a>b?a:b),span=stamp(range.through)-stamp(range.from);
  return {minimum:valueLabel(eligible[scaled.indexOf(minimum)].point.value),maximum:valueLabel(eligible[scaled.indexOf(maximum)].point.value),omissions,
    points:eligible.map((sample,index)=>({key:historySampleKey(sample),x:48+ratio(stamp(sample.point.receivedTime)-stamp(range.from),span)*544,y:minimum===maximum?100:176-ratio(scaled[index]-minimum,maximum-minimum)*160,value:valueLabel(sample.point.value),time:sample.point.receivedTime}))};
}
