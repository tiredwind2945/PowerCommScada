import {equipmentNameReviews} from './equipment-name-review.mjs';
import {normalizePointName,recognizePointName} from '../../../shared/point-recognition/index.mjs';
import {cardDefinitions,cardDefinitionForCategory,configureCardType} from '../device-cards/definitions.mjs';
import {spatialCategoryError} from '../../equipment/auxiliary-spatial.mjs';

// Display-role vocabulary only. The common importer continues to own source
// identity, grouping, protocol addresses and point bindings.
const aliases={
 '运行反馈':['运行状态','启停状态','工作状态'], '设备故障':['故障','故障信号','故障状态'],
 '自动模式':['自动模式反馈'], '室温':['室内温度'], '照明开关反馈':['照明状态','照明反馈'],
 '水浸报警':['水浸告警'], '烟雾报警':['烟感报警','烟雾告警'],
 '手动报警':['手报报警'], '门开启':['门开启反馈','开门状态'], '入侵报警':['入侵告警'],
 '液位':['水位','水位值'], 'SF₆ 浓度':['SF6浓度','六氟化硫浓度'], '氧气浓度':['O2浓度'],
};
const communicationAliases={'通信异常':['通讯异常报警','通信异常报警','通信中断','通讯中断']};
const typeAliases={sf6:{'SF₆ 浓度':['SF6'],'氧气浓度':['O2']},gasP20:{'P20':['密度（P20）','密度（P20压力）','SF6气体密度(P20压力)']},levelMm:communicationAliases,air:{'室温':['温度']},light:{'照明开关反馈':['开灯状态']},gasDensity:{'通信异常':['通讯异常报警','通信异常报警','通信中断','通讯中断'],'设备故障':['设备运行异常']}};
const normalize=value=>normalizePointName(value).replace(/\s/g,'');
const genericCategories=new Set(['','general','environment','monitoring','security','fire','water','lighting','power','other']);
const signature=(directory,points)=>JSON.stringify([directory,points]);
function roleLabel(value,deviceName){
 const name=normalize(value),prefix=normalize(deviceName);
 if(name===prefix){const signal=recognizePointName({name:value}).signal;if(signal.status==='matched')return normalize(signal.label);}
 return (prefix&&name.startsWith(prefix)?name.slice(prefix.length):name).replace(/^[#_:、/·—-]+/u,'');
}

export function auxiliaryMatchSummary(review){
 const partial=review.candidates.filter(row=>row.missing.length>0).length;
 return {ready:review.candidates.length-partial,partial,unmatched:review.unmatched.length};
}

export function matchAuxiliaryEquipment(directory,points,{complete=false}={}){
 const result={candidates:[],unmatched:[],preserved:0,signature:signature(directory,points),complete};
 if(!complete||!directory)return result;
 const pointMap=new Map(points.map(p=>[p.id??p.pointId,p]));
 for(const device of directory.equipment){
  if(cardDefinitionForCategory(device.category)||device.cardTemplate||device.auxiliaryMonitoring||device.auxiliaryPresentation||!genericCategories.has(device.category)){result.preserved++;continue;}
  const recognition=recognizePointName({name:device.name});let type=recognition.device.status==='matched'&&cardDefinitions.find(t=>t.id===recognition.device.id);
  if(type?.id==='gasDensity'&&device.slots.some(s=>['P20','密度(P20)','密度(P20压力)','SF6气体密度(P20压力)'].map(normalize).includes(roleLabel(s.name,device.name))))type=cardDefinitions.find(t=>t.id==='gasP20');
  if(type?.id==='level'){
   const levelSlots=device.slots.filter(s=>['液位','水位','水位值'].map(normalize).includes(roleLabel(s.name,device.name)));
   if(levelSlots.length===1&&levelSlots[0].unit==='mm')type=cardDefinitions.find(t=>t.id==='levelMm');
  }
  const row={equipmentId:device.equipmentId,name:device.name,typeId:type?.id,typeName:type?.name,mappings:[],missing:[],issues:[]};
  if(type?.id==='gasDensity'&&device.slots.some(s=>normalize(s.name).includes('P20'))){result.unmatched.push({...row,typeId:undefined,typeName:undefined,reason:'P20测点名称不完整或用途不明确，请核对原表；未按质量密度匹配'});continue;}
  if(!type){result.unmatched.push({...row,reason:recognition.device.status==='ambiguous'?'设备名称有歧义，请选择设备类型':recognition.device.status==='matched'?`已识别为${recognition.device.label}，暂无可自动配置的业务卡片`:'尚未识别设备类型'});continue;}
  const spatialError=spatialCategoryError(device,type.category);
  if(spatialError){result.unmatched.push({...row,reason:spatialError});continue;}
  const roles=type.roles.map(role=>({
   role,labels:[role.name,...(aliases[role.name]||[]),...(typeAliases[type.id]?.[role.name]||[])].map(normalize),
  }));
  const slots=device.slots.map(slot=>{
   const bindings=device.pointBindings.filter(b=>b.slotId===slot.slotId);
   const binding=bindings.length===1?bindings[0]:null;
   const point=binding&&pointMap.get(binding.pointId);
   const pointLabel=point?roleLabel(point.name,device.name):'';
   // The source label belongs to the original analog binding. A manually
   // renamed slot must still pass the usual original-name verification.
   const reportedName=point?.type==='analog'&&normalize(slot.name)===normalize(point.name)?binding.reportedName:undefined;
   const reportedLabel=reportedName?normalize(reportedName):'';
   return {slot,binding,point,pointLabel,reportedName,reportedLabel,slotLabel:roleLabel(slot.name,device.name)};
  });
  for(const {role,labels} of roles){
   const candidates=slots.filter(s=>labels.includes(s.slotLabel)
    || role.type==='analog'&&s.reportedLabel&&labels.includes(s.reportedLabel));
   if(candidates.length>1){row.issues.push(`${role.name}有多个候选测点`);continue;}
   if(!candidates.length){if(role.required)row.missing.push(role.name);continue;}
   const {slot,binding,point,pointLabel,reportedName,reportedLabel}=candidates[0];
   const fromReportedName=role.type==='analog'&&reportedLabel&&labels.includes(reportedLabel);
   if(reportedLabel){
    const originalRole=roles.find(other=>other.labels.includes(pointLabel));
    const reportedRole=roles.find(other=>other.role.type==='analog'&&other.labels.includes(reportedLabel));
    const originalSignal=recognizePointName({name:point.name}).signal;
    const reportedSignal=recognizePointName({name:reportedName}).signal;
    const signalConflict=originalSignal.status==='ambiguous'||originalSignal.status==='matched'
     &&(originalSignal.typeHint!=='analog'||reportedSignal.status==='matched'&&originalSignal.id!==reportedSignal.id);
    if(reportedRole&&(signalConflict||originalRole&&originalRole!==reportedRole)){
     row.issues.push(`${role.name}的上报名称“${reportedName}”与原始测点用途不一致`);continue;
    }
   }
   const pointType=role.type==='analog'?'analog':'single_point';
   // Check the original point name as well as the slot: never relabel an
   // unrelated binding based on an edited display name alone.
   if(!point||!labels.includes(pointLabel)&&!fromReportedName){row.issues.push(`${role.name}的原始测点名称或绑定来源不一致`);continue;}
   if(point.type!==pointType||!slot.allowedPointTypes.includes(pointType)){row.issues.push(`${role.name}需要${role.type==='analog'?'模拟量':'单点状态'}，原测点类型不符`);continue;}
   if(point.unit!==slot.unit){row.issues.push(`${role.name}的原测点单位与槽位单位不一致`);continue;}
   if(!role.units.includes(slot.unit)){row.issues.push(`${role.name}原单位为 ${slot.unit||'空'}，支持 ${role.units.filter(Boolean).join(' / ')||'无单位'}；需核对单位或换算，未自动改值`);continue;}
   row.mappings.push({slotId:slot.slotId,pointId:binding.pointId,pointName:point.name,from:slot.name,to:role.name,required:role.required,
    ...(fromReportedName&&!labels.includes(pointLabel)?{reportedName}:{})});
  }
  if(row.issues.length||!row.mappings.length)result.unmatched.push({...row,reason:row.issues.join('；')||(row.missing.length?`没有可确认的角色测点，缺少必需测点：${row.missing.join('、')}`:'没有可确认的角色测点')});
  else result.candidates.push(row);
 }
 result.unmatched=equipmentNameReviews(directory,pointMap,result.unmatched);
 return result;
}

export function applyAuxiliaryMatches(directory,points,review,selectedIds){
 if(!review.complete||review.signature!==signature(directory,points))throw Error('设备或点表已变化，请重新核对自动匹配结果。');
 const selected=new Set(selectedIds),byId=new Map(review.candidates.filter(c=>selected.has(c.equipmentId)).map(c=>[c.equipmentId,c]));
 return {...directory,equipment:directory.equipment.map(device=>{
  const candidate=byId.get(device.equipmentId);if(!candidate)return device;
  const names=new Map(candidate.mappings.map(m=>[m.slotId,m.to]));
  const updated=configureCardType({...device,slots:device.slots.map(s=>({...s,name:names.get(s.slotId)||s.name}))},candidate.typeId);
  // Applying a suggestion does not certify missing required roles or metadata.
  return {...updated,configurationStatus:candidate.missing.length?'pending':device.configurationStatus};
 })};
}
