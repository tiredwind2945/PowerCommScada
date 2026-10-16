import {cardDefinitions} from '../../../web/features/auxiliary/device-cards/definitions.mjs';
// Only the explicit local simulator inventory supplies this one-time mapping.
// Product rendering never imports this file or matches equipment names/IDs.
export function configureDemoCards(manifest,directory,points){
 const definitionById=new Map(cardDefinitions.map(type=>[type.id,type]));
 const quantity={sf6:'sf6',pd1:'pd',oil1:'oil',level1:'level'};
 for(const source of manifest.devices){
  const type=definitionById.get(source.type==='quantity'?quantity[source.id]:source.type);
  const equipment=directory.equipment.find(e=>e.code===`aux-${source.module}:${source.id}`);
  if(!equipment||!type)throw new Error('演示设备或专属卡片定义不完整。');
  equipment.category=type.category;
  for(const roleSource of source.slots){
   const point=points.find(p=>p.sourcePointId===`${source.id}.${roleSource.key}`);
   const binding=equipment.pointBindings.find(b=>b.pointId===point?.pointId);
   const slot=equipment.slots.find(s=>s.slotId===binding?.slotId),role=type.roles.find(r=>r.id===roleSource.key);
   if(!slot||!role)throw new Error('演示角色无法核验现有逻辑点绑定。');
   slot.name=role.name;slot.required=role.required;
  }
  if(type.id==='level'&&!equipment.attributeDefinitions.some(d=>d.name==='液位量程下限')){
   for(const [attributeId,name,value] of [['demo-level-min','液位量程下限','0'],['demo-level-max','液位量程上限','2']]){
    equipment.attributeDefinitions.push({attributeId,name,type:'decimal',unit:'m',required:false,precision:2});
    equipment.attributeValues.push({attributeId,value});
   }
  }
 }
 return directory;
}
