import {calibratedFloor,floorRelief} from '../floor-relief.mjs';
import {locationMarkers} from '../location-presentation.mjs';
import {controlBuildingFloors} from './floor-stack.mjs';
import {buildFloorGeometry} from './floor-geometry.mjs';
import {deviceModel} from './device-models.mjs';

// This assembly uses the calibrated drawing planes of a specific building.
// Never assign it to another station based on a matching name or floor count.
export function stationLayout(entries,areas,stationId,projectId){
  const floors=controlBuildingFloors(entries,areas,stationId,projectId);
  const sheets=['cables','1F','2F'];
  return floors.length===sheets.length&&floors.every(({screenId},i)=>
    calibratedFloor(entries.find(entry=>entry.screenId===screenId)?.scene)===sheets[i])?floors:null;
}

export function stationDevices(snapshot,context){
  const visible=new Set(context.equipmentIds);
  const enabled=new Set(snapshot.sites[context.stationId]?.modules);
  return snapshot.devices.filter(d=>d.stationId===context.stationId&&enabled.has(d.module)&&visible.has(d.id))
    .map(d=>({id:d.id,model:deviceModel(d),name:d.name,code:d.code}));
}

export function stationMarkers(scene,devices){
  const byId=new Map(devices.map(d=>[d.id,d]));
  const directory=devices.map(d=>({equipmentId:d.id}));
  const source=scene.cadBackground.plan.layers?.some(layer=>layer.name==='pdf:source-v3');
  return locationMarkers(scene,directory)
    .filter(marker=>source||marker.placementStatus!=='provisional')
    .map(marker=>({...marker,model:byId.get(marker.equipmentId).model}));
}

export function stationLayers(verified,devices){
  return verified.map(({screenId,label,scene,level})=>{
    const geometry=buildFloorGeometry(scene,floorRelief(scene));
    if(!geometry)throw Error('楼层轮廓缺失');
    const markers=stationMarkers(scene,devices);
    return {screenId,label,level,geometry,markers,equipmentIds:[...new Set(markers.map(m=>m.equipmentId))]};
  });
}
