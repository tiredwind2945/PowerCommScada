import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {createScadaPointClient} from '../../features/points/scada-client.mjs';
import {createPublishedPageClient} from '../../features/project/published-client.mjs';
import {validId} from '../../features/equipment/model.mjs';

export function acquisitionPointLabel(point,channelNames={}){
 if(!point)return '已绑定 · 来源待核验';
 if(!point.inputs.length)return '未配置采集来源';
 const sources=point.inputs.filter(input=>input.enabled);
 const labels=(sources.length?sources:point.inputs).map(input=>{
  const device=Object.hasOwn(channelNames,input.channelId)?channelNames[input.channelId]:'采集设备待核验';
  const number=Number.isInteger(input.ioa)&&input.ioa>=0&&input.ioa<=16777215?`${input.ioa}号点`:'点号待核验';
  return `${device} · ${number}${input.enabled?'':'（停用）'}`;
 });
 return (labels.length>1?'多来源：':'')+labels.join('；');
}

// Display metadata uses the same immutable revision as the equipment directory.
// Published bindings use the existing, equipment-filtered read-only page API.
export async function readEquipmentPointSources({context,device,revisionRowVersion,signal,fetcher=globalThis.fetch}){
 const {projectId,revisionId}=context,request=createScadaRequester(fetcher);
 const setup=await request('/api/v1/engineering/setup?'+new URLSearchParams({projectId,revisionId}),{signal});
 if(setup.schemaVersion!=='1'||setup.projectId!==projectId||setup.revisionId!==revisionId||setup.revisionRowVersion!==revisionRowVersion
  ||setup.setup?.scheme!=='auxiliary'||!Array.isArray(setup.setup.sources)||setup.setup.sources.length>256)
  throw new ScadaApiError(409,'采集来源与设备配置版本不一致，请重新读取。');
 const channelNames=Object.create(null);
 for(const source of setup.setup.sources){
  if(!validId(source.channelId)||Object.hasOwn(channelNames,source.channelId)||typeof source.name!=='string'||!source.name.trim()||source.name.length>200)
   throw new ScadaApiError(502,'采集设备名称无法核验，请重新读取。');
  channelNames[source.channelId]=source.name;
 }
 const ids=[...new Set(device.pointBindings.map(binding=>binding.pointId))];
 if(ids.length>128)throw new ScadaApiError(502,'设备测点绑定超过读取范围。');
 const points=[];
 if(context.readOnly&&ids.length){
  const client=createPublishedPageClient(context,fetcher);let afterPointId='';
  for(let page=0;page<3;page++){
   const body=await client.read({equipmentId:device.equipmentId,expectedRevisionRowVersion:revisionRowVersion,afterPointId,limit:50},signal);
   if(body.points.some(point=>!ids.includes(point.id)))throw new ScadaApiError(409,'设备绑定已变化，请重新读取。');
   points.push(...body.points);afterPointId=body.nextAfterPointId||'';
   if(!afterPointId)break;
  }
  if(afterPointId)throw new ScadaApiError(502,'设备测点绑定超过读取范围。');
 }else if(ids.length){
  const client=createScadaPointClient(context,fetcher);let next=0,failed=false;
  await Promise.all(Array.from({length:Math.min(4,ids.length)},async()=>{
   try{while(!failed&&next<ids.length){
    signal?.throwIfAborted();const id=ids[next++];
    const body=await client.list(revisionId,{text:id},signal);
    if(body.revisionRowVersion!==revisionRowVersion)throw new ScadaApiError(409,'采集点版本已变化，请重新读取。');
    const point=body.points.find(point=>point.id===id);if(point)points.push(point);
   }}catch(error){failed=true;throw error;}
  }));
 }
 signal?.throwIfAborted();
 return {points,channelNames};
}
