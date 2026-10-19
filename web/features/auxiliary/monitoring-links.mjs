const media=device=>['camera','patrol'].includes(device?.specialized?.profileId);
const relatedIds=device=>device?.specialized?.relatedIds||(device?.specialized?.related||[]).map(item=>item.id);
export const monitoringLinkPageSize=4;
export function createMonitoringLinkIndex(devices){
  const byId=new Map(devices.map(device=>[device.id,device])),incoming=new Map();
  for(const source of devices){
    if(media(source))continue;
    for(const id of new Set(relatedIds(source))){
      const target=byId.get(id);
      if(!target||target.stationId!==source.stationId||!media(target)||source.id===id)continue;
      const list=incoming.get(id)||[];list.push(source.id);incoming.set(id,list);
    }
  }
  for(const list of incoming.values())list.sort((a,b)=>a<b?-1:a>b?1:0);
  return {byId,incoming};
}
export function monitoringLinkContext(index,equipmentId,{stationId,enabledModules=null}={}){
  const source=index.byId.get(equipmentId),isMedia=media(source);
  if(!source||source.stationId!==stationId||enabledModules&&!enabledModules.includes(source.module))return {source:null,incoming:false,items:[],key:JSON.stringify([equipmentId,stationId,'unavailable'])};
  const ids=isMedia?index.incoming.get(equipmentId)||[]:relatedIds(source),seen=new Set();
  const items=ids.map(id=>{
    const device=index.byId.get(id);
    const reason=seen.has(id)?'关联重复':id===equipmentId?'不能关联自身':!device?'关联设备不在当前目录':device.stationId!==stationId?'关联跨站':!isMedia&&!media(device)?'关联目标不是视频／巡视设备':enabledModules&&!enabledModules.includes(device.module)?'所属模块未启用':'';
    seen.add(id);return {id,device:reason?null:device,reason};
  });
  // Only identities and configured scope belong in this key; live values cannot close their own inputs.
  const key=JSON.stringify([equipmentId,stationId,isMedia,items.map(item=>[item.id,item.reason,item.device?.specialized?.profileId,(item.device?.specialized?.roles||[]).map(role=>[role.id,role.slotId,role.pointId,role.configured])])]);
  return {source,incoming:isMedia,items,key};
}
export function monitoringLinkPage(context,page=0){
  const pages=Math.max(1,Math.ceil(context.items.length/monitoringLinkPageSize)),number=Math.min(Math.max(0,Number.isInteger(page)?page:0),pages-1);
  return {number,pages,total:context.items.length,items:context.items.slice(number*monitoringLinkPageSize,(number+1)*monitoringLinkPageSize)};
}
export function monitoringLinkPointIds(context,page=0,{open=false,preview=false}={}){
  if(!open||preview)return [];
  return [...new Set(monitoringLinkPage(context,page).items.flatMap(item=>(item.device?.specialized?.roles||[]).filter(role=>role.configured).map(role=>role.pointId)).filter(Boolean))].sort();
}
