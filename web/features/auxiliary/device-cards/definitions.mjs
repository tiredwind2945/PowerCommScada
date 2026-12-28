import {cardTemplateCatalog} from '../../equipment/card-template-model.mjs';
import {spatialCategoryError} from '../../equipment/auxiliary-spatial.mjs';
export const cardDefinitions=Object.freeze(cardTemplateCatalog.filter(t=>t.version===1));
export const cardDefinitionForCategory=category=>cardTemplateCatalog.find(type=>type.category===category)||null;
export function configureCardType(device,typeId,makeId=()=>`slot-${crypto.randomUUID()}`){
 if(device.cardTemplate)throw new Error('请先解除原模板，再更换设备类型。');
 const type=cardDefinitions.find(type=>type.id===typeId);if(!type)return device;
 const spatialError=spatialCategoryError(device,type.category);
 if(spatialError)throw new Error(spatialError);
 const slots=[...device.slots];
 for(const role of type.roles)if(!slots.some(slot=>slot.name===role.name))slots.push({slotId:makeId(),name:role.name,allowedPointTypes:[role.type==='analog'?'analog':'single_point'],unit:role.unit==='℃'?'C':role.unit,required:role.required});
 if(slots.length>128)throw new Error('设备槽位超过128项，请先整理已有槽位。');
 return {...device,category:type.category,configurationStatus:'pending',slots};
}
