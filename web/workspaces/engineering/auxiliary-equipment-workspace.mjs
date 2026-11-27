import {equipmentLocation} from '../../features/equipment/model.mjs';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {sectionForModule} from '../../features/auxiliary/v2/navigation.mjs';

export function equipmentBindingState(device){
 const boundSlots=new Set(device.pointBindings.map(binding=>binding.slotId));
 if(!boundSlots.size)return {kind:'pending',label:'未绑点',summary:'未绑点',detail:'还没有关联采集点'};
 const requiredMissing=device.slots.filter(slot=>slot.required&&!boundSlots.has(slot.slotId)).length;
 const progress=`已绑 ${boundSlots.size}/${device.slots.length}`;
 const summary=requiredMissing?`${progress} · 缺 ${requiredMissing} 个必需测点`:progress;
 return {kind:requiredMissing?'pending':'ready',label:requiredMissing?'部分绑点':'已绑点',summary,detail:summary};
}
export function equipmentRoom(directory,device){
 return directory.areas.find(area=>area.areaId===device.areaId&&area.stationId===device.stationId);
}
export function equipmentPositionState(device,{locatedIds,provisionalIds,locationsKnown}){
 if(!locationsKnown)return {kind:'unknown',label:'位置待核验',detail:'当前版本的位置图尚未核验'};
 if(!locatedIds.has(device.equipmentId))return {kind:'pending',label:'未定位',detail:'尚未在当前版本的位置图上放置'};
 if(provisionalIds.has(device.equipmentId))return {kind:'pending',label:'位置待复核',detail:'请确认从图纸自动匹配的位置或调整位置'};
 return {kind:'ready',label:'已定位',detail:'已在位置图上放置并确认'};
}
export function equipmentFilterState(directory,{query='',module='all',filter='all',locatedIds=[],provisionalIds=[],locationsKnown=false}={}){
 const text=query.trim().toLocaleLowerCase(),located=new Set(locatedIds),provisional=new Set(provisionalIds);
 const base=(directory?.equipment||[]).filter(device=>(module==='all'||sectionForModule(moduleFor(device))===module)
  &&`${device.name} ${equipmentLocation(directory,device)}`.toLocaleLowerCase().includes(text));
 const groups={all:base,bound:[],unbound:[],assigned:[],unassigned:[]};
 for(const device of base){
  groups[device.pointBindings.length?'bound':'unbound'].push(device);
  groups[equipmentRoom(directory,device)?'assigned':'unassigned'].push(device);
 }
 const emptyMessages={bound:'当前范围没有已绑点的设备',unbound:'当前范围没有未绑点的设备',
  assigned:'当前范围没有已分配房间的设备',unassigned:'当前范围没有未分配房间的设备'};
 const emptyMessage=!directory?.equipment.length?'暂无设备':!base.length?'当前搜索或子模块下没有设备':emptyMessages[filter];
 return {items:groups[filter]||base,counts:{
  all:base.length,bound:groups.bound.length,unbound:groups.unbound.length,
  assigned:groups.assigned.length,unassigned:groups.unassigned.length,
  unplaced:locationsKnown?base.filter(device=>!located.has(device.equipmentId)).length:null,
  provisional:locationsKnown?base.filter(device=>located.has(device.equipmentId)&&provisional.has(device.equipmentId)).length:null,
 },emptyMessage};
}
export function filteredEquipmentSelection(items,currentId){
 return items.find(device=>device.equipmentId===currentId)?.equipmentId||items[0]?.equipmentId||'';
}
export function nextPendingEquipment(items,currentId,isPending){
 const currentIndex=items.findIndex(device=>device.equipmentId===currentId);
 const next=items.slice(currentIndex+1).find(isPending);
 if(next)return next.equipmentId;
 const current=items[currentIndex];
 return current&&!isPending(current)?items.find(isPending)?.equipmentId||'':'';
}
// Two existing transactions: stop at the first unconfirmed result, keep successful work.
export async function saveEquipmentAndLocation({equipmentDirty,locationDirty,saveEquipment,saveLocation}){
 let equipment;
 if(equipmentDirty){equipment=await saveEquipment();if(!equipment)return {equipmentSaved:false,locationSaved:false};}
 if(locationDirty){const location=await saveLocation(equipment?.revisionRowVersion);return {equipmentSaved:!!equipment,locationSaved:!!location};}
 return {equipmentSaved:!!equipment,locationSaved:false};
}
