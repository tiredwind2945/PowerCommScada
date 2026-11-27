import {equipmentLocation} from '../../features/equipment/model.mjs';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {sectionForModule} from '../../features/auxiliary/v2/navigation.mjs';

// Basic verification is persisted separately from map placement and runtime health.
function equipmentNeedsBasicConfiguration(device){
 return device.configurationStatus!=='ready'||device.slots.some(slot=>slot.required&&!device.pointBindings.some(b=>b.slotId===slot.slotId))||device.attributeDefinitions.some(a=>a.required&&!device.attributeValues.some(v=>v.attributeId===a.attributeId));
}
export function equipmentConfigurationState(device,{locatedIds=[],provisionalIds=[],locationsKnown=false}={}){
 const basicPending=equipmentNeedsBasicConfiguration(device),located=locationsKnown&&(locatedIds instanceof Set?locatedIds:new Set(locatedIds)).has(device.equipmentId);
 if(basicPending)return {kind:'pending',label:'待配置',detail:locationsKnown&&!located?'基础配置未完成，且尚未在平面图上定位':'必填属性、测点绑定或基础配置核对尚未完成'};
 if(!locationsKnown)return {kind:'unknown',label:'定位待核验',detail:'基础配置已核对，位置尚未核验'};
 if(!located)return {kind:'pending',label:'待定位',detail:'基础配置已核对，尚未在平面图上定位'};
 if(new Set(provisionalIds).has(device.equipmentId))return {kind:'pending',label:'位置待复核',detail:'已从图纸自动匹配大致位置，请核对后定位或移动确认'};
 return {kind:'ready',label:'配置完整',detail:'基础配置已核对，且已在平面图上定位'};
}
export function equipmentFilterState(directory,{query='',module='all',filter='all',locatedIds=[],provisionalIds=[],locationsKnown=false}={}){
 const text=query.trim().toLocaleLowerCase(),located=new Set(locatedIds);
 const base=(directory?.equipment||[]).filter(device=>(module==='all'||sectionForModule(moduleFor(device))===module)
  &&`${device.name} ${equipmentLocation(directory,device)}`.toLocaleLowerCase().includes(text));
 const states=base.map(device=>({device,state:equipmentConfigurationState(device,{locatedIds:located,provisionalIds,locationsKnown})}));
 const pending=states.filter(({state})=>state.kind==='pending').map(({device})=>device),unknown=states.some(({state})=>state.kind==='unknown');
 const unplaced=locationsKnown?base.filter(device=>!located.has(device.equipmentId)):[];
 const items=filter==='pending'?pending:filter==='unplaced'?unplaced:base;
 const emptyMessage=!directory?.equipment.length?'暂无设备':!base.length?'当前搜索或子模块下没有设备':filter==='pending'?(unknown?'设备位置尚未核验，暂无法确认待配置设备':'当前范围没有待配置设备'):filter==='unplaced'?(locationsKnown?'当前范围内的设备均已定位':'设备位置尚未核验'):'没有匹配的设备';
 return {items,counts:{all:base.length,pending:unknown?null:pending.length,unplaced:locationsKnown?unplaced.length:null},emptyMessage};
}
export function filteredEquipmentSelection(items,currentId){
 return items.find(device=>device.equipmentId===currentId)?.equipmentId||items[0]?.equipmentId||'';
}
// Two existing transactions: stop at the first unconfirmed result, keep successful work.
export async function saveEquipmentAndLocation({equipmentDirty,locationDirty,saveEquipment,saveLocation}){
 let equipment;
 if(equipmentDirty){equipment=await saveEquipment();if(!equipment)return {equipmentSaved:false,locationSaved:false};}
 if(locationDirty){const location=await saveLocation(equipment?.revisionRowVersion);return {equipmentSaved:!!equipment,locationSaved:!!location};}
 return {equipmentSaved:!!equipment,locationSaved:false};
}
