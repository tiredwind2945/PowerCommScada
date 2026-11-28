import {collectBindings} from '../screens/model.mjs';
import {cadToScene} from '../screens/cad-background.mjs';
import {elementBounds} from '../screens/geometry.mjs';
import {floorBackgroundKey} from './floor-geometry.mjs';

export function locationEntry(scene, rowVersion) {
  const equipmentIds=[...new Set(scene.elements.map(element=>element.equipmentId).filter(Boolean))];
  const bindings=collectBindings(scene),resources=new Set((scene.resources||[]).filter(resource=>['image/png','image/jpeg'].includes(resource.mediaType)).map(resource=>resource.id));
  // Published static raster pages belong to the project. Showing the drawing
  // does not establish a station, floor or device coordinate association.
  const projectReference=!scene.cadBackground&&!equipmentIds.length&&!bindings.length
    &&scene.elements.some(element=>element.kind==='image'&&resources.has(element.resourceId));
  if(!scene.cadBackground&&!equipmentIds.length&&!projectReference)return null;
  return {screenId:scene.screenId,name:scene.name,rowVersion,equipmentIds,
    stationId:scene.cadBackground?.stationId||'',projectReference,backgroundKey:floorBackgroundKey(scene),overBudget:bindings.length>32};
}

// Inspect actual associations with two requests at a time, within the existing
// published scene budget (100 scenes / 16 MiB). Names never classify locations.
export async function loadLocationCatalog(client, revisionId, signal, {retainScenes=false,published=true}={}) {
  signal?.throwIfAborted();
  const listing=await client.list(published,signal);
  signal?.throwIfAborted();
  if(listing.revisionId!==revisionId)throw new Error('工程已换版，请重新读取。');
  if(listing.screens.length>100)throw new Error('工程位置图目录超过100张。');
  const entries=[];let cursor=0,bytes=0,failed=false;
  await Promise.all(Array.from({length:Math.min(2,listing.screens.length)},async()=>{
    while(!failed&&!signal?.aborted&&cursor<listing.screens.length){
      const item=listing.screens[cursor++];
      try{
        const body=await client.get(item.screenId,published,signal);
        if(body.revisionId!==revisionId||body.rowVersion!==item.rowVersion||!published&&body.revisionRowVersion!==listing.revisionRowVersion)throw new Error('位置图版本已变化，请重新读取工程。');
        bytes+=new TextEncoder().encode(JSON.stringify(body.scene)).length;
        if(bytes>16*1024*1024)throw new Error('工程位置图读取超过16MiB，请拆分工程画面。');
        const entry=locationEntry(body.scene,body.rowVersion);
        if(entry){
          entry.name=item.name??entry.name;
          entries.push(retainScenes?{...entry,scene:body.scene,...(!published?{revisionRowVersion:listing.revisionRowVersion}:{})}:entry);
        }
      }catch(error){failed=true;throw error;}
    }
  }));
  signal?.throwIfAborted();
  return entries.sort((a,b)=>a.screenId.localeCompare(b.screenId));
}

export function scopedLocations(entries, context) {
  const ids=new Set(context?.equipmentIds||[]);
  return entries.filter(entry=>entry.equipmentIds.some(id=>ids.has(id))
    ||!entry.equipmentIds.length&&entry.stationId&&entry.stationId===context?.stationId
    ||entry.projectReference===true);
}

function floorLabel(entry) {
  // PDF generation prefixes its recognized floor labels to the drawing names.
  return entry.name.normalize('NFKC').trim().toUpperCase().match(/^(?:[1-9]\d?F|B[1-9]\d?|屋面)(?=$|[\s·(])/u)?.[0]||'';
}

export function chooseLocation(entries, context, preferred='', followFloor=false) {
  const usable=scopedLocations(entries,context).filter(entry=>!entry.overBudget);
  if(usable.some(entry=>entry.screenId===preferred))return preferred;
  if(followFloor){
    const belongsToStation=entry=>!entry.projectReference&&(!entry.stationId||entry.stationId===context?.stationId);
    const source=entries.find(entry=>entry.screenId===preferred&&belongsToStation(entry));
    if(source){
      const floor=floorLabel(source);
      const matches=usable.filter(entry=>belongsToStation(entry)&&(
        source.backgroundKey&&source.backgroundKey===entry.backgroundKey||floor&&floor===floorLabel(entry)));
      if(matches.length===1)return matches[0].screenId;
    }
  }
  const focused=usable.find(entry=>entry.equipmentIds.includes(context?.selectedEquipmentId));
  if(focused)return focused.screenId;
  const ids=new Set(context?.equipmentIds||[]);
  return usable.map(entry=>({entry,count:entry.equipmentIds.filter(id=>ids.has(id)).length}))
    .sort((a,b)=>b.count-a.count||Number(a.entry.projectReference)-Number(b.entry.projectReference)||a.entry.name.localeCompare(b.entry.name,'zh-CN',{numeric:true})||a.entry.screenId.localeCompare(b.entry.screenId))[0]?.entry.screenId||'';
}

export function locationZoom(scene, size, height=scene.height, padding=16) {
  return Math.max(.05,Math.min(1,Math.max(1,size.width-padding)/scene.width,Math.max(1,size.height-padding)/height));
}

export function moduleDrawingViewport(scene,size,height,fullscreen=false){
  const full={x:0,y:0,width:scene.width,height};
  const width=Math.max(1,size.width),availableHeight=Math.max(1,size.height);
  const fullZoom=fullscreen?Math.min(width/full.width,availableHeight/full.height):locationZoom(scene,size,height,0);
  const background=scene.cadBackground;
  if(!background)return {frame:full,zoom:fullZoom};
  const [minX,minY,maxX,maxY]=background.plan.bounds;
  const upper=cadToScene([minX,maxY],background.transform),lower=cadToScene([maxX,minY],background.transform);
  let left=upper.x,top=upper.y,right=lower.x,bottom=lower.y;
  for(const element of scene.elements){
    if(scene.navigation&&element.groupId===scene.navigation.groupId)continue;
    const bounds=elementBounds(element);
    left=Math.min(left,bounds.left);top=Math.min(top,bounds.top);
    right=Math.max(right,bounds.right);bottom=Math.max(bottom,bounds.bottom);
  }
  left=Math.max(0,left);top=Math.max(0,top);right=Math.min(scene.width,right);bottom=Math.min(height,bottom);
  if(!(right>left&&bottom>top))return {frame:full,zoom:fullZoom};
  const margin=18;
  const zoom=Math.max(.05,Math.min(fullscreen?Infinity:1.6,Math.max(1,width-2*margin)/(right-left),Math.max(1,availableHeight-2*margin)/(bottom-top)));
  const padding=margin/zoom,x=Math.max(0,left-padding),y=Math.max(0,top-padding);
  return {frame:{x,y,width:Math.min(scene.width,right+padding)-x,height:Math.min(height,bottom+padding)-y},zoom};
}

export function locationPointIds(scene,devices){
  const ids=new Set(scene.elements.map(element=>element.equipmentId));
  return [...new Set([...collectBindings(scene).map(binding=>binding.pointId),
    ...devices.filter(device=>ids.has(device.equipmentId)).flatMap(device=>device.pointBindings.map(binding=>binding.pointId))])];
}

export function scopedLocationModels(models,context){
  const ids=Array.isArray(context?.equipmentIds)?new Set(context.equipmentIds):null;
  return new Map(models.filter(model=>!ids||ids.has(model.id)).map(model=>[model.id,model]));
}
