import {collectBindings} from '../screens/model.mjs';
import {floorBackgroundKey} from './floor-geometry.mjs';

export function locationEntry(scene, rowVersion) {
  const equipmentIds=[...new Set(scene.elements.map(element=>element.equipmentId).filter(Boolean))];
  if(!scene.cadBackground&&!equipmentIds.length)return null;
  return {screenId:scene.screenId,name:scene.name,rowVersion,equipmentIds,
    stationId:scene.cadBackground?.stationId||'',backgroundKey:floorBackgroundKey(scene),overBudget:collectBindings(scene).length>32};
}

// Inspect actual associations with two requests at a time, within the existing
// published scene budget (100 scenes / 16 MiB). Names never classify locations.
export async function loadLocationCatalog(client, revisionId, signal, {retainScenes=false}={}) {
  signal?.throwIfAborted();
  const listing=await client.list(true,signal);
  signal?.throwIfAborted();
  if(listing.revisionId!==revisionId)throw new Error('工程已换版，请重新读取。');
  if(listing.screens.length>100)throw new Error('工程位置图目录超过100张。');
  const entries=[];let cursor=0,bytes=0,failed=false;
  await Promise.all(Array.from({length:Math.min(2,listing.screens.length)},async()=>{
    while(!failed&&!signal?.aborted&&cursor<listing.screens.length){
      const item=listing.screens[cursor++];
      try{
        const body=await client.get(item.screenId,true,signal);
        if(body.revisionId!==revisionId||body.rowVersion!==item.rowVersion)throw new Error('位置图版本已变化，请重新读取工程。');
        bytes+=new TextEncoder().encode(JSON.stringify(body.scene)).length;
        if(bytes>16*1024*1024)throw new Error('工程位置图读取超过16MiB，请拆分工程画面。');
        const entry=locationEntry(body.scene,body.rowVersion);if(entry)entries.push(retainScenes?{...entry,scene:body.scene}:entry);
      }catch(error){failed=true;throw error;}
    }
  }));
  signal?.throwIfAborted();
  return entries.sort((a,b)=>a.screenId.localeCompare(b.screenId));
}

export function scopedLocations(entries, context) {
  const ids=new Set(context?.equipmentIds||[]);
  return entries.filter(entry=>entry.equipmentIds.some(id=>ids.has(id))
    ||!entry.equipmentIds.length&&entry.stationId&&entry.stationId===context?.stationId);
}

export function chooseLocation(entries, context, preferred='') {
  const usable=scopedLocations(entries,context).filter(entry=>!entry.overBudget);
  if(usable.some(entry=>entry.screenId===preferred))return preferred;
  const focused=usable.find(entry=>entry.equipmentIds.includes(context?.selectedEquipmentId));
  if(focused)return focused.screenId;
  const ids=new Set(context?.equipmentIds||[]);
  return usable.map(entry=>({entry,count:entry.equipmentIds.filter(id=>ids.has(id)).length}))
    .sort((a,b)=>b.count-a.count||a.entry.screenId.localeCompare(b.entry.screenId))[0]?.entry.screenId||'';
}

export function locationZoom(scene, size, height=scene.height, padding=16) {
  return Math.max(.05,Math.min(1,Math.max(1,size.width-padding)/scene.width,Math.max(1,size.height-padding)/height));
}

export function locationPointIds(scene,devices){
  const ids=new Set(scene.elements.map(element=>element.equipmentId));
  return [...new Set([...collectBindings(scene).map(binding=>binding.pointId),
    ...devices.filter(device=>ids.has(device.equipmentId)).flatMap(device=>device.pointBindings.map(binding=>binding.pointId))])].slice(0,32);
}
