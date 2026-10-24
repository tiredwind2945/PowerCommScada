import catalog from '../../../../contracts/equipment/v1/card-template-catalog.json' with {type:'json'};
const freeze=value=>{if(value&&typeof value==='object'){Object.values(value).forEach(freeze);Object.freeze(value);}return value;};
export const cardTemplateCatalog=freeze(catalog.templates);
export const cardTemplateDefinition=(id,version)=>cardTemplateCatalog.find(t=>t.id===id&&t.version===version)||null;
const id=v=>typeof v==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(v);
const keys=(v,required,optional=[])=>v&&typeof v==='object'&&!Array.isArray(v)&&required.every(k=>Object.hasOwn(v,k))&&Object.keys(v).every(k=>required.includes(k)||optional.includes(k));
export const compatibleTemplateSlot=(role,slot)=>!!slot&&slot.allowedPointTypes?.length===1&&slot.allowedPointTypes[0]===(role.type==='analog'?'analog':'single_point')&&role.units.includes(slot.unit);
export function templateRoleSlotId(device,role){
  if(device.cardTemplate)return device.cardTemplate.roles.find(r=>r.roleId===role.id)?.slotId||'';
  const matches=device.slots?.filter(s=>s.name===role.name)||[];
  return matches.length===1?matches[0].slotId:'';
}
export function templateDeviceErrors(device){
  const value=device.cardTemplate,definition=cardTemplateCatalog.find(t=>t.category===device.category);
  if(value===undefined)return definition?.version>=2?['新版设备类别必须记录模板版本和角色映射。']:[];
  const fail=()=>['设备模板版本、角色槽、类型单位、极性或必选绑定无效。'];
  if(!keys(value,['schemaVersion','templateId','version','roles'])||value.schemaVersion!==1||!definition||device.auxiliaryMonitoring||definition.id!==value.templateId||definition.version!==value.version||!Array.isArray(value.roles)||value.roles.length>32)return fail();
  const seen=new Set(),slots=new Set();
  for(const r of value.roles){
    if(!keys(r,['roleId','slotId'],['activeValue'])||!id(r.roleId)||!id(r.slotId)||seen.has(r.roleId)||slots.has(r.slotId))return fail();
    const role=definition.roles.find(role=>role.id===r.roleId),slot=device.slots.find(s=>s.slotId===r.slotId);
    if(!role||!compatibleTemplateSlot(role,slot)||(role.type==='singlePoint'?typeof r.activeValue!=='boolean':Object.hasOwn(r,'activeValue')))return fail();
    seen.add(r.roleId);slots.add(r.slotId);
  }
  if(device.configurationStatus==='ready'&&definition.roles.some(r=>r.required&&(!seen.has(r.id)||!device.pointBindings.some(b=>b.slotId===value.roles.find(v=>v.roleId===r.id)?.slotId))))return fail();
  return [];
}
