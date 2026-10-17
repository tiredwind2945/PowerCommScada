import {scopedLocations} from './location-model.mjs';
import {collectBindings} from '../screens/model.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';

// Only identical, recognized published backgrounds form a floor overview. Other
// drawings retain their own names and identities; never infer floors from names.
export function overviewLocations(catalog,devices,context,artworkFor){
  const stationDevices=devices.filter(device=>device.stationId===context?.stationId);
  const requested=new Set(context?.equipmentIds||[]),visible=new Set(stationDevices.filter(device=>requested.has(device.equipmentId)).map(device=>device.equipmentId)),groups=new Map();
  for(const entry of scopedLocations(catalog,{stationId:context?.stationId,equipmentIds:stationDevices.map(device=>device.equipmentId)})){
    if(!entry.scene||entry.overBudget)continue;
    const art=artworkFor(entry),id=art?.scope||'scene:'+entry.screenId;
    if(!groups.has(id))groups.set(id,{id,label:art?.tabLabel||entry.name,projectReference:entry.projectReference===true,entries:[]});
    groups.get(id).entries.push(entry);
  }
  return [...groups.values()].map(group=>{
    const base=group.entries[0].scene;
    const scene={...base,name:group.label,elements:[...base.elements.filter(element=>!element.equipmentId),
      ...group.entries.flatMap(entry=>entry.scene.elements.filter(element=>element.equipmentId&&visible.has(element.equipmentId)).map(element=>({...element,id:entry.screenId+':'+element.id,groupId:entry.screenId+':'+(element.groupId||'')})))]};
    const ids=new Set(scene.elements.map(element=>element.equipmentId).filter(Boolean));
    const pointIds=[...new Set([...collectBindings(scene).map(binding=>binding.pointId),...stationDevices.filter(device=>ids.has(device.equipmentId)).flatMap(device=>device.pointBindings.map(binding=>binding.pointId))])];
    return {...group,scene,pointIds,overBudget:pointIds.length>auxiliaryPointBudget};
  }).sort((a,b)=>a.projectReference&&b.projectReference?a.label.localeCompare(b.label,'zh-CN',{numeric:true}):a.id.localeCompare(b.id));
}

export async function authorizeOverviewLocation(group,client,revisionId,signal,{published=true}={}){
  let cursor=0,failed=false;
  await Promise.all(Array.from({length:Math.min(2,group.entries.length)},async()=>{
    while(!failed&&!signal.aborted&&cursor<group.entries.length){
      const entry=group.entries[cursor++];
      try{
        const body=await client.get(entry.screenId,published,signal);
        if(body.revisionId!==revisionId||body.rowVersion!==entry.rowVersion)throw new Error('位置图版本已变化，请刷新工程。');
      }catch(error){failed=true;throw error;}
    }
  }));
  signal.throwIfAborted();
}
