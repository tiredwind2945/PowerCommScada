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
const positions={
 unknown:{kind:'unknown',label:'位置待核验',detail:'当前版本的位置图尚未核验'},
 unplaced:{kind:'pending',label:'未定位',detail:'尚未分配房间或图上位置'},
 room:{kind:'ready',label:'已定位',detail:'已按所属房间定位，未指定图上坐标'},
 provisional:{kind:'review',label:'位置待复核',detail:'请确认从图纸自动匹配的位置或调整位置'},
 placed:{kind:'ready',label:'已定位',detail:'已在位置图上放置并确认'}
};
function positionKey(id,located,provisional){
 return !located.has(id)?'unplaced':provisional.has(id)?'provisional':'placed';
}
export function equipmentPositionState(device,{locatedIds,provisionalIds,roomOnlyIds,locationsKnown}){
 if(locationsKnown&&roomOnlyIds?.has(device.equipmentId))return positions.room;
 return positions[locationsKnown?positionKey(device.equipmentId,locatedIds,provisionalIds):'unknown'];
}
export function equipmentFilterState(directory,{query='',module='all',filter='all',roomFilter='all',locatedIds=[],provisionalIds=[],locationsKnown=false}={}){
 const text=query.trim().toLocaleLowerCase(),located=new Set(locatedIds),provisional=new Set(provisionalIds);
 const base=(directory?.equipment||[]).filter(device=>(module==='all'||sectionForModule(moduleFor(device))===module)
  &&`${device.name} ${equipmentLocation(directory,device)}`.toLocaleLowerCase().includes(text));
 const groups={all:[],bound:[],unbound:[],assigned:[],unassigned:[],placed:[],provisional:[],unplaced:[]};
 for(const device of base){
  const assignment=equipmentRoom(directory,device)?'assigned':'unassigned';
  groups[assignment].push(device);
  if(roomFilter!=='all'&&assignment!==roomFilter)continue;
  groups.all.push(device);
  groups[device.pointBindings.length?'bound':'unbound'].push(device);
  if(locationsKnown)groups[positionKey(device.equipmentId,located,provisional)].push(device);
 }
 const emptyMessages={bound:'当前范围没有已绑点的设备',unbound:'当前范围没有未绑点的设备',
  placed:'当前范围没有已定位的设备',unplaced:'当前范围没有未定位的设备',provisional:'当前范围没有待复核的设备',
  assigned:'当前范围没有已分配房间的设备',unassigned:'当前范围没有未分配房间的设备'};
 const emptyMessage=!directory?.equipment.length?'暂无设备':!base.length?'当前搜索或子模块下没有设备'
  :!groups.all.length?emptyMessages[roomFilter]:!locationsKnown&&Object.hasOwn(positions,filter)?'位置图待核验':emptyMessages[filter];
 const positionCounts={placed:locationsKnown?groups.placed.length:null,provisional:locationsKnown?groups.provisional.length:null,unplaced:locationsKnown?groups.unplaced.length:null};
 return {items:groups[filter]||groups.all,positionCounts,counts:{
  all:groups.all.length,bound:groups.bound.length,unbound:groups.unbound.length,
  assigned:groups.assigned.length,unassigned:groups.unassigned.length,
  unplaced:positionCounts.unplaced,provisional:positionCounts.provisional,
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
