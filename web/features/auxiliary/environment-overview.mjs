const sourceLabels=Object.freeze({directory:'工程区域',name:'名称位置 · 待核对',unknown:'区域待配置'});
const sourceRank={directory:0,name:1,unknown:2};
const collator=new Intl.Collator('zh-CN',{numeric:true});
const key=(...parts)=>JSON.stringify(parts);

// Per-snapshot, display-only evidence. A name hint never creates an area or map
// coordinate, and equally named directory rooms retain their separate IDs.
export function createLocationContext(directory){
 const areas=new Map(directory.areas.map(area=>[area.areaId,area]));
 return (device,naming={})=>{
  const path=[],seen=new Set();let area=areas.get(device.areaId);
  while(area&&area.stationId===device.stationId&&!seen.has(area.areaId)&&path.length<8){seen.add(area.areaId);path.unshift(area);area=areas.get(area.parentAreaId);}
  if(path.length){const leaf=path.at(-1);return {key:key('directory',device.stationId,leaf.areaId),source:'directory',sourceLabel:sourceLabels.directory,label:leaf.name,path:path.map(area=>area.name).join(' / ')};}
  if(naming.context)return {key:key('name',device.stationId,naming.context),source:'name',sourceLabel:sourceLabels.name,label:naming.context,path:naming.context};
  return {key:key('unknown',device.stationId),source:'unknown',sourceLabel:sourceLabels.unknown,label:'区域待配置',path:''};
 };
}
export function deviceLocationContext(device){
 return device.locationContext||{key:key('unknown',device.stationId),source:'unknown',sourceLabel:sourceLabels.unknown,label:'区域待配置',path:''};
}
export function attentionPriority(device){
 return device.status==='danger'?0:device.status==='warning'||device.activeAlarm?1:device.status==='offline'?2:3;
}
export function groupDevicesByLocation(devices){
 const groups=new Map();
 for(const device of devices){const location=deviceLocationContext(device);if(!groups.has(location.key))groups.set(location.key,{...location,devices:[]});groups.get(location.key).devices.push(device);}
 const list=[...groups.values()];
 return list.map(group=>({...group,displayLabel:list.some(other=>other.key!==group.key&&other.label===group.label&&other.source===group.source)?group.path:group.label,
  attentionCount:group.devices.filter(device=>attentionPriority(device)<3).length,
  abnormalCount:group.devices.filter(device=>device.status==='danger'||device.status==='warning'||device.activeAlarm).length,
  unknownCount:group.devices.filter(device=>device.status==='offline').length,
  priority:Math.min(...group.devices.map(attentionPriority))
 })).sort((a,b)=>sourceRank[a.source]-sourceRank[b.source]||collator.compare(a.displayLabel,b.displayLabel)||collator.compare(a.key,b.key));
}
const kindOrder=['air','sensor','sf6','water','level','fan','weather'];
export const environmentTypeId=device=>device.card?.type.visual?.id||device.card?.type.id||'generic';
const kindRank=id=>{const index=kindOrder.indexOf(id);return index<0?kindOrder.length:index;};
const kinds={air:{label:'空调',icon:'air-conditioner'},sensor:{label:'温湿度',icon:'environment'},sf6:{label:'SF₆',icon:'flask'},water:{label:'水浸',icon:'drop'},level:{label:'水位',icon:'drop'},fan:{label:'风机',icon:'fan'},weather:{label:'气象',icon:'cloud-sun'}};
const dataKnown=device=>device.dataSummary ? device.dataSummary.total>0&&device.dataSummary.unknown===0 : ['normal','warning','danger'].includes(device.status);
const abnormal=device=>device.status==='danger'||device.status==='warning'||device.activeAlarm===true;
export function environmentOverview(devices,{alarmReady=true}={}){
 const types=new Map();
 for(const device of devices){const id=environmentTypeId(device);if(!types.has(id))types.set(id,{id,...(kinds[id]||{label:id==='generic'?'其他环境设备':device.card?.type.visual?.label||device.card?.type.name||'其他环境设备',icon:'devices'}),devices:[]});types.get(id).devices.push(device);}
 return {total:devices.length,validCount:devices.filter(dataKnown).length,unknownCount:devices.filter(device=>!dataKnown(device)).length,abnormalCount:alarmReady?devices.filter(abnormal).length:null,
  types:[...types.values()].sort((a,b)=>kindRank(a.id)-kindRank(b.id)||collator.compare(a.id,b.id)).map(type=>({...type,total:type.devices.length,validCount:type.devices.filter(dataKnown).length,unknownCount:type.devices.filter(device=>!dataKnown(device)).length,abnormalCount:alarmReady?type.devices.filter(abnormal).length:null}))};
}
