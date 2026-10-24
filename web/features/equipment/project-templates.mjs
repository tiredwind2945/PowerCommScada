import {validateDirectory,newStableId,validId} from './model.mjs';
import {validateHistoryPolicy} from '../../shared/point-ui/model.mjs';
import {createRule,validateRule} from '../alarms/model.mjs';
const object=v=>v&&typeof v==='object'&&!Array.isArray(v);
const keys=(v,required,optional=[])=>object(v)&&required.every(k=>Object.hasOwn(v,k))&&Object.keys(v).every(k=>required.includes(k)||optional.includes(k));
export const templateCanonical=v=>Array.isArray(v)?`[${v.map(templateCanonical).join(',')}]`:object(v)?`{${Object.keys(v).sort().map(k=>JSON.stringify(k)+':'+templateCanonical(v[k])).join(',')}}`:JSON.stringify(v);
export function projectTemplateDigestEncoding(value){
 if(Array.isArray(value))return '['+value.map(item=>projectTemplateDigestEncoding(item)+',').join('')+']';
 if(object(value))return '{'+Object.keys(value).sort().map(k=>projectTemplateDigestEncoding(k)+':'+projectTemplateDigestEncoding(value[k])+',').join('')+'}';
 if(typeof value==='string')return 's'+new TextEncoder().encode(value).length+':'+value;
 if(typeof value==='number'){const buffer=new ArrayBuffer(8),view=new DataView(buffer);view.setFloat64(0,value===0?0:value,false);return 'd'+[...new Uint8Array(buffer)].map(v=>v.toString(16).padStart(2,'0')).join('');}
 return value===true?'true':value===false?'false':'null';
}
export async function projectTemplateDigest(definition){return [...new Uint8Array(await globalThis.crypto.subtle.digest('SHA-256',new TextEncoder().encode(projectTemplateDigestEncoding(definition))))].map(v=>v.toString(16).padStart(2,'0')).join('');}
export const projectTemplateVersions=directory=>directory?.projectTemplates?.versions||[];
export const projectTemplateVersion=(directory,pin)=>projectTemplateVersions(directory).find(v=>v.templateId===pin?.templateId&&v.versionId===pin?.versionId)||null;
export const templateIdentity=device=>device?.projectTemplate?{templateId:device.projectTemplate.templateId,version:device.projectTemplate.versionId}:device?.cardTemplate;
export function definitionFromEquipment(device){
 if(!device||device.auxiliaryMonitoring)throw Error('请先选择普通设备；专用监视拓扑不能作为通用模板复制。');
 const value={schemaVersion:1,name:device.name,category:device.category,attributeDefinitions:structuredClone(device.attributeDefinitions),slots:structuredClone(device.slots),roles:structuredClone(device.cardTemplate?.roles||[]),suggestions:[]};
 if(device.cardTemplate)value.cardTemplate=structuredClone(device.cardTemplate);
 return value;
}
export function projectTemplateRoles(device,directory){
 const version=projectTemplateVersion(directory,device?.projectTemplate);if(!version)return [];
 return version.definition.roles.map(r=>{
  const mapping=device.projectTemplate.slots.find(m=>m.definitionId===r.slotId),slot=device.slots.find(s=>s.slotId===mapping?.slotId),definition=version.definition.slots.find(s=>s.slotId===r.slotId);
  return {...r,slotId:mapping?.slotId||'',name:definition.name,type:definition.allowedPointTypes[0]==='analog'?'analog':'singlePoint',units:[definition.unit],slot,pointId:device.pointBindings.find(b=>b.slotId===mapping?.slotId)?.pointId||'',suggestion:version.definition.suggestions.find(s=>s.slotId===r.slotId)||null};
 });
}
export function projectTemplateErrors(directory){
 const errors=[],versions=projectTemplateVersions(directory),library=directory.projectTemplates;
 if(library!==undefined&&(!keys(library,['schemaVersion','versions'])||library.schemaVersion!==1||!Array.isArray(library.versions)||versions.length>128))return ['工程模板库格式或128版本预算无效。'];
 const known=new Map();
 for(const v of versions){
  if(!keys(v,['templateId','versionId','disabled','definition'])||!validId(v.templateId)||typeof v.versionId!=='string'||!/^[a-f0-9]{64}$/.test(v.versionId)||typeof v.disabled!=='boolean'){errors.push('工程模板版本身份无效。');continue;}
  const key=`${v.templateId}/${v.versionId}`;if(known.has(key))errors.push('工程模板版本重复。');known.set(key,v);
  const d=v.definition;
  if(!keys(d,['schemaVersion','name','category','attributeDefinitions','slots','roles','suggestions'],['cardTemplate'])||d.schemaVersion!==1||typeof d.name!=='string'||!d.name.trim()||d.name.length>128||!Array.isArray(d.roles)||d.roles.length>128||!Array.isArray(d.suggestions)||d.suggestions.length>128){errors.push('工程模板定义或预算无效。');continue;}
  const sample={schemaVersion:1,projectId:'template-project',stations:[{stationId:'template-station',name:'template',code:'',description:''}],areas:[],equipment:[{equipmentId:'template-device',stationId:'template-station',areaId:'',name:d.name,category:d.category,code:'',description:'',configurationStatus:'pending',attributeDefinitions:d.attributeDefinitions,attributeValues:[],slots:d.slots,pointBindings:[],...(d.cardTemplate?{cardTemplate:d.cardTemplate}:{})}]};
  const invalid=validateDirectory(sample);if(invalid.length){errors.push(...invalid);continue;}
  const roles=new Set(),roleSlots=new Set(),suggested=new Set();
  for(const role of d.roles){const slot=d.slots.find(s=>s.slotId===role?.slotId),single=slot?.allowedPointTypes.length===1&&slot.allowedPointTypes[0]==='single_point';if(!keys(role,['roleId','slotId'],['activeValue'])||!validId(role.roleId)||!slot||roles.has(role.roleId)||roleSlots.has(role.slotId)||(single?typeof role.activeValue!=='boolean':Object.hasOwn(role,'activeValue')))errors.push('模板角色、显式极性或槽引用无效。');roles.add(role.roleId);roleSlots.add(role.slotId);}
  for(const suggestion of d.suggestions){
   const slot=d.slots.find(s=>s.slotId===suggestion?.slotId);
   if(!keys(suggestion,['slotId'],['alarm','history'])||!slot||suggested.has(suggestion.slotId)||!Object.hasOwn(suggestion,'alarm')&&!Object.hasOwn(suggestion,'history')){errors.push('模板策略建议槽引用无效。');continue;}suggested.add(suggestion.slotId);
   if(Object.hasOwn(suggestion,'history')){const h=suggestion.history;if(!keys(h,['schemaVersion','onValueChange','onQualityChange','periodicMillis','maximumGapMillis','floatDeadband'],['inputSource'])||validateHistoryPolicy(h,slot.allowedPointTypes[0]))errors.push('模板历史建议无效。');}
   if(Object.hasOwn(suggestion,'alarm')){
    const a=suggestion.alarm;if(!keys(a,['kind','severity','guidance','activationDelayMillis','recoveryDelayMillis'],['booleanValue','doublePointValue','threshold','hysteresis'])||!['booleanEquals','doublePointEquals','analogHigh','analogLow','integerHigh','integerLow','qualityAbnormal'].includes(a.kind)){errors.push('模板仅支持有等级的普通告警建议。');continue;}
    const rule={...createRule('project','revision'),schemaVersion:3,ruleId:'rule',ruleVersion:'v1',pointId:'point',bindingId:'binding',channelId:'channel',nodeId:'node',...a};if(validateRule(rule).length)errors.push('模板普通告警建议参数无效。');
    if(a.kind==='booleanEquals'&&slot.allowedPointTypes[0]!=='single_point'||a.kind==='doublePointEquals'&&slot.allowedPointTypes[0]!=='double_point'||a.kind.startsWith('analog')&&slot.allowedPointTypes[0]!=='analog')errors.push('模板告警建议与槽类型不符。');
   }
  }
 }
 for(const device of directory.equipment||[])if(device.projectTemplate){
  const pin=device.projectTemplate,v=known.get(`${pin.templateId}/${pin.versionId}`);
  if(!keys(pin,['schemaVersion','templateId','versionId','slots','attributes'])||pin.schemaVersion!==1||!v||!Array.isArray(pin.slots)||!Array.isArray(pin.attributes)){errors.push('设备固定模板引用或闭包缺失。');continue;}
  for(const [mapKey,definitionKey,idKey] of [['slots','slots','slotId'],['attributes','attributeDefinitions','attributeId']]){
   const maps=pin[mapKey],definitions=v.definition[definitionKey];if(!Array.isArray(definitions)||maps.length!==definitions.length||new Set(maps.map(m=>m.definitionId)).size!==maps.length||new Set(maps.map(m=>m[idKey])).size!==maps.length){errors.push('设备模板映射不完整或重复。');continue;}
   for(const m of maps){const a=definitions.find(d=>d[idKey]===m?.definitionId),b=device[definitionKey].find(d=>d[idKey]===m?.[idKey]);if(!keys(m,['definitionId',idKey])||!a||!b||a.unit!==b.unit||a.required&&!b.required||(mapKey==='slots'?templateCanonical(a.allowedPointTypes)!==templateCanonical(b.allowedPointTypes):a.type!==b.type))errors.push('设备模板映射、类型、单位或必填项不兼容。');}
  }
 }
 return [...new Set(errors)];
}
export async function appendProjectTemplateVersion(directory,templateId,definition){
 if(!validId(templateId))throw Error('模板ID无效。');const versionId=await projectTemplateDigest(definition),next=structuredClone(directory);
 next.projectTemplates??={schemaVersion:1,versions:[]};
 if(next.projectTemplates.versions.some(v=>v.templateId===templateId&&v.versionId===versionId))throw Error('该模板已有完全相同的版本，请使用原版本。');
 next.projectTemplates.versions.push({templateId,versionId,disabled:false,definition:structuredClone(definition)});
 const errors=validateDirectory(next);if(errors.length)throw Error(errors[0]);return next;
}
export function setProjectTemplateDisabled(directory,templateId,versionId,disabled){const next=structuredClone(directory),v=projectTemplateVersion(next,{templateId,versionId});if(!v||typeof disabled!=='boolean')throw Error('模板版本不存在。');v.disabled=disabled;return next;}
const plans=new WeakMap();
function migrate(device,version){
 const d=version.definition,old=device.projectTemplate,output=structuredClone(device),maps={slots:[],attributes:[]};
 if(device.auxiliaryMonitoring)throw Error('专用监视设备需保留其独立模型，请勿用普通模板覆盖。');
 if(old&&old.templateId!==version.templateId)throw Error('跨模板换型需先明确解除原模板并核对。');
 for(const [key,definitionKey,idKey,prefix] of [['slots','slots','slotId','slot'],['attributes','attributeDefinitions','attributeId','attribute']]){
  if(old&&old[key].some(m=>!d[definitionKey].some(a=>a[idKey]===m.definitionId)))throw Error('新版本移除了原映射定义；请先明确解除和处理，原槽及绑定不会自动删除。');
  for(const definition of d[definitionKey]){
   const mapping=old?.[key]?.find(m=>m.definitionId===definition[idKey]);
   const existing=output[definitionKey].find(a=>a[idKey]===(mapping?.[idKey]||definition[idKey]));
   if(existing&&(existing.unit!==definition.unit||(key==='slots'?templateCanonical(existing.allowedPointTypes)!==templateCanonical(definition.allowedPointTypes):existing.type!==definition.type)))throw Error('原属性或槽的类型、单位不兼容，不能自动转换。');
   const targetId=existing?.[idKey]||newStableId(prefix);maps[key].push({definitionId:definition[idKey],[idKey]:targetId});
   if(!existing)output[definitionKey].push({...structuredClone(definition),[idKey]:targetId});
   else if(definition.required)existing.required=true;
  }
 }
 output.category=d.category;output.configurationStatus='pending';
 if(d.cardTemplate){output.cardTemplate=structuredClone(d.cardTemplate);output.cardTemplate.roles=output.cardTemplate.roles.map(r=>({...r,slotId:maps.slots.find(m=>m.definitionId===r.slotId).slotId}));}
 else delete output.cardTemplate;
 output.projectTemplate={schemaVersion:1,templateId:version.templateId,versionId:version.versionId,...maps};return output;
}
export function previewProjectTemplateAdoption(directory,equipmentIds,templateId,versionId,scope,now=performance.now()){
 if(!Array.isArray(equipmentIds)||!equipmentIds.length||equipmentIds.length>10||new Set(equipmentIds).size!==equipmentIds.length||!Number.isFinite(now))throw Error('请选择1～10台不同目标设备。');
 const version=projectTemplateVersion(directory,{templateId,versionId});if(!version||version.disabled)throw Error('模板版本不存在或已停用。');
 const next=structuredClone(directory),changes=[];
 for(const id of equipmentIds){const index=next.equipment.findIndex(d=>d.equipmentId===id);if(index<0)throw Error('目标设备不在当前目录。');const before=next.equipment[index],after=migrate(before,version);next.equipment[index]=after;changes.push({equipmentId:id,name:before.name,oldVersion:before.projectTemplate?.versionId||'',newVersion:versionId,addedSlots:after.slots.length-before.slots.length,addedAttributes:after.attributeDefinitions.length-before.attributeDefinitions.length,preservedBindings:before.pointBindings.length,before,after});}
 const errors=validateDirectory(next);if(errors.length)throw Error(errors[0]);
 const result={templateId,versionId,changes};plans.set(result,{input:templateCanonical(directory),scope,created:now,next,content:templateCanonical(result)});return result;
}
export function applyProjectTemplateAdoption(plan,directory,scope,now=performance.now()){
 const seal=plans.get(plan),age=now-(seal?.created??NaN);if(!seal||seal.scope!==scope||seal.input!==templateCanonical(directory)||seal.content!==templateCanonical(plan)||!Number.isFinite(age)||age<0||age>=120000)throw Error('模板变更预览已失效，请重新读取并预览。');plans.delete(plan);return structuredClone(seal.next);
}
export function detachProjectTemplate(directory,equipmentId){const next=structuredClone(directory),d=next.equipment.find(d=>d.equipmentId===equipmentId);if(!d)throw Error('目标设备不存在。');delete d.projectTemplate;return next;}
export function exportProjectTemplate(version){if(!version)throw Error('请先选择模板版本。');return JSON.stringify({schemaVersion:1,kind:'equipment-template',definition:version.definition},null,2);}
export async function importProjectTemplate(directory,payload){if(new TextEncoder().encode(payload).length>512*1024)throw Error('模板输入超过512KiB。');const bundle=JSON.parse(payload);if(!keys(bundle,['schemaVersion','kind','definition'])||bundle.schemaVersion!==1||bundle.kind!=='equipment-template')throw Error('可复用模板包格式无效。');return appendProjectTemplateVersion(directory,newStableId('template'),bundle.definition);}
