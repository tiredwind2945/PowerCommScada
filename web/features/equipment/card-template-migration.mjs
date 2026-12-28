import {cardTemplateDefinition,cardTemplateCatalog,compatibleTemplateSlot,templateRoleSlotId,templateDeviceErrors} from './card-template-model.mjs';
import {spatialCategoryError} from './auxiliary-spatial.mjs';

export function templateChoices(device){
  if(device.auxiliaryMonitoring)return [];
  const pin=device.cardTemplate;
  return cardTemplateCatalog.filter(t=>!pin||t.id===pin.templateId&&t.version>=pin.version);
}
export function defaultTemplateMappings(device,target){
  const old=cardTemplateCatalog.find(t=>t.category===device.category);
  return Object.fromEntries(target.roles.map(role=>{
    const previous=device.cardTemplate?.roles.find(r=>r.roleId===role.id);
    const legacy=old?.id===target.id&&old.roles.some(r=>r.id===role.id);
    const slotId=previous?.slotId||(legacy?templateRoleSlotId(device,role):'');
    const slot=device.slots.find(s=>s.slotId===slotId),usable=compatibleTemplateSlot(role,slot);
    return [role.id,{slotId:usable?slotId:role.required?'__new':'__omit',
      activeValue:role.type==='singlePoint'?(previous?String(previous.activeValue):usable&&legacy?'true':''):''}];
  }));
}
export function previewTemplateMigration(device,targetId,version,mappings,scopeKey,makeId=()=>`slot-${crypto.randomUUID()}`){
  const target=cardTemplateDefinition(targetId,version);
  if(!target||!templateChoices(device).includes(target))throw new Error('目标模板不可采用或升级，请重新读取当前设备。');
  const spatialError=spatialCategoryError(device,target.category);
  if(spatialError)throw new Error(spatialError);
  const slots=[...device.slots],roles=[],changes=[],used=new Set();
  for(const role of target.roles){
    const choice=mappings[role.id];
    if(!choice||choice.slotId==='__omit'){
      if(role.required)throw new Error(`${role.name}为必选角色，请选择槽位。`);
      if(device.cardTemplate?.roles.some(r=>r.roleId===role.id))throw new Error(`${role.name}已有映射，升级必须保留。`);
      changes.push({...role,action:'未配置选配角色',slotId:'',pointId:''});continue;
    }
    if(role.type==='singlePoint'&&!['true','false'].includes(choice.activeValue))throw new Error(`请明确${role.name}的有效极性。`);
    let slot=slots.find(s=>s.slotId===choice.slotId),added=false;
    if(choice.slotId==='__new'){
      slot={slotId:makeId(),name:role.name,allowedPointTypes:[role.type==='analog'?'analog':'single_point'],unit:role.unit==='℃'?'C':role.unit,required:role.required};
      if(slots.some(s=>s.slotId===slot.slotId))throw new Error('新槽身份重复，请重新预览。');
      slots.push(slot);added=true;
    }
    if(!compatibleTemplateSlot(role,slot)||used.has(slot.slotId))throw new Error(`${role.name}的槽位不兼容或被其他角色使用。`);
    used.add(slot.slotId);
    const r={roleId:role.id,slotId:slot.slotId,...(role.type==='singlePoint'?{activeValue:choice.activeValue==='true'}:{})};
    const previous=device.cardTemplate?.roles.find(r=>r.roleId===role.id);
    if(previous&&(previous.slotId!==r.slotId||previous.activeValue!==r.activeValue))throw new Error(`${role.name}已有映射或极性不同，升级必须保留原映射。`);
    roles.push(r);changes.push({...role,...r,unit:slot.unit,action:added?'新增未绑定槽':'保留原槽与绑定',pointId:device.pointBindings.find(b=>b.slotId===slot.slotId)?.pointId||''});
  }
  if(slots.length>128)throw new Error('模板迁移后超过128个设备槽，请先整理。');
  const candidate={...device,category:target.category,configurationStatus:'pending',slots,cardTemplate:{schemaVersion:1,templateId:target.id,version:target.version,roles}};
  if(templateDeviceErrors(candidate).length)throw new Error('候选模板无效，请核对角色配置。');
  return {scopeKey,source:JSON.stringify(device),candidate,changes,target};
}
export function applyTemplateMigration(preview,device,scopeKey){
  if(!preview||preview.scopeKey!==scopeKey||preview.source!==JSON.stringify(device))throw new Error('设备或授权上下文已变化，请重新预览模板迁移。');
  return structuredClone(preview.candidate);
}
