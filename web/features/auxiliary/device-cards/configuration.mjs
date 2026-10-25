import {cardDefinitionForCategory,cardDefinitions} from './definitions.mjs';
import {templateRoleSlotId,compatibleTemplateSlot} from '../../equipment/card-template-model.mjs';
// Reports use stable slot/point IDs. Labels identify versioned display roles only.
export function cardBindingReport(device,points=[],{complete=false,category=device.category}={}){
  const definition=cardDefinitionForCategory(category);
  if(!definition)return [];
  return definition.roles.map(role=>{
    const matches=device.cardTemplate?device.slots.filter(slot=>slot.slotId===templateRoleSlotId(device,role)):device.slots.filter(slot=>slot.name===role.name),slot=matches.length===1?matches[0]:null;
    const binding=slot&&device.pointBindings.find(binding=>binding.slotId===slot.slotId),point=binding&&points.find(point=>(point.id??point.pointId)===binding.pointId);
    const type=role.type==='analog'?'analog':'single_point';
    const incompatible=device.cardTemplate?!compatibleTemplateSlot(role,slot):!slot?.allowedPointTypes.includes(type)||!role.units.includes(slot?.unit);
    const polarityMissing=device.cardTemplate&&role.type==='singlePoint'&&typeof device.cardTemplate.roles.find(r=>r.roleId===role.id)?.activeValue!=='boolean';
    let status=!matches.length?'缺少角色槽':matches.length>1?'角色槽重名':incompatible?'角色类型或单位不符':polarityMissing?'角色极性未确认':!binding?'未绑定':!point?(complete?'绑定点不存在':'绑定点尚未核验'):point.type!==type||point.unit!==slot.unit?'绑定点类型或单位不符':'已核验';
    return {...role,slotId:slot?.slotId||'',pointId:binding?.pointId||'',pointName:point?.name||'',status,issue:status!=='已核验'&&(role.required||!!binding||matches.length>1)};
  });
}
export function cardTypeChange(device,typeId,points=[],options={}){
  const target=cardDefinitions.find(type=>type.id===typeId);
  if(!target)return null;
  const roles=cardBindingReport(device,points,{...options,category:target.category});
  const retained=device.slots.filter(slot=>!target.roles.some(role=>role.name===slot.name));
  return {from:device.category,to:target.category,name:target.name,roles,added:roles.filter(role=>role.status==='缺少角色槽'),retained};
}
