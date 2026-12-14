import {calibratedFloor} from './floor-relief.mjs';
import {loadLocationCatalog} from './location-model.mjs';
import {locationDevicePresentation,locationMarkers} from './location-presentation.mjs';
import {describeRoom} from './module-location-rooms.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';

// Match a published pair only within a single catalog. Keep this separate
// from equipmentIds: placement, alarm navigation and editing belong to 1F.
export async function loadFloorCatalog(client,revisionId,signal,options){
  if(!options.published)return loadLocationCatalog(client,revisionId,signal,options);
  const entries=await loadLocationCatalog(client,revisionId,signal,{...options,retainScenes:true});
  const floors=new Map(entries.filter(e=>e.stationId&&!e.overBudget).map(e=>[e,calibratedFloor(e.scene)]));
  for(const detail of entries){
    if(floors.get(detail)!=='detail')continue;
    const sources=entries.filter(e=>e.stationId===detail.stationId&&floors.get(e)==='1F');
    if(sources.length===1){
      const {screenId,rowVersion}=sources[0];
      detail.sf6Source={screenId,rowVersion};
      if(options.models&&options.devices){
        detail.sf6References=[...referenceIds(sources[0].scene,detail.scene,options.devices,options.models)];
      }
    }
  }
  return options.retainScenes?entries:entries.map(({scene,...entry})=>entry);
}

const compact=text=>(text||'').normalize('NFKC').toUpperCase().replace(/\s+/g,'');
const hall='110kV配电装置室';
const isHall=name=>/^110KV(?:配电装置|开关)室$/.test(compact(name));

function sf6Monitor(device){
  const type=device.card?.type;
  return type?.id==='sf6'||type?.visual?.id==='sf6'
    ||/^(?:SF6|六氟化硫)监测(?:主机|\d+)(?:$|[_·-])/.test(compact(device.name));
}

function referenceIds(source,detail,devices,models){
  const monitors=new Map(models.filter(device=>device.stationId===detail.cadBackground.stationId&&sf6Monitor(device))
    .map(device=>[device.id,device]));
  const placed=new Set(detail.elements.map(e=>e.equipmentId));
  const linked=new Set();
  for(const {equipmentId,label} of locationMarkers(source,devices)){
    const device=monitors.get(equipmentId);
    if(!device||placed.has(equipmentId))continue;
    const location=device.locationContext;
    if(isHall(location?.source==='directory'?location.label:label))linked.add(equipmentId);
  }
  return linked;
}

export async function linkDetail(scene,entry,pointIds,{client,signal,revisionId,context,devices,models}){
  const source=entry?.sf6Source;
  if(!source||entry.stationId!==context?.stationId||scene.cadBackground?.stationId!==entry.stationId
    ||calibratedFloor(scene)!=='detail')return {scene,pointIds};
  const body=await client.get(source.screenId,true,signal);
  signal.throwIfAborted();
  if(body.revisionId!==revisionId||body.rowVersion!==source.rowVersion
    ||body.scene.cadBackground?.stationId!==entry.stationId||calibratedFloor(body.scene)!=='1F'){
    throw new Error('关联楼层版本已变化，请刷新工程。');
  }
  const visible=new Set(context.equipmentIds);
  const linked=referenceIds(body.scene,scene,devices,models.filter(device=>visible.has(device.id)));
  const ids=new Set(pointIds);
  for(const device of devices)if(linked.has(device.equipmentId)){
    for(const binding of device.pointBindings)ids.add(binding.pointId);
  }
  if(ids.size>auxiliaryPointBudget)throw new Error('关联设备超过位置图实时点位预算，请缩小筛选范围。');
  return {scene,pointIds:[...ids],linked};
}

// A reference has a room but no location marker on this sheet.
export function sf6Room(plan,linked,models,markers){
  if(!linked?.size||plan?.image?.file!=='detail')return null;
  const zone=plan.zones.find(room=>room.name===hall);
  if(!zone)return null;
  const placed=new Set(markers.map(marker=>marker.equipmentId));
  const members=[...linked].filter(id=>models.has(id)&&!placed.has(id)).map(id=>{
    const device=models.get(id);
    return {device,view:locationDevicePresentation(device)};
  });
  return members.length?describeRoom({...zone,members}):null;
}
