import {primaryWiringErrors} from './primary-wiring.mjs';
import {projectTemplateErrors} from './project-templates.mjs';
import {runtimeStatisticsErrors} from './runtime-statistics-model.mjs';
import {templateDeviceErrors} from './card-template-model.mjs';
import {validateMonitoringDirectory} from './monitoring-schema.mjs';
import {spatialDirectoryErrors} from './auxiliary-spatial.mjs';
export const areaTypes = Object.freeze({general:'一般区域',voltageLevel:'电压等级',bay:'间隔',building:'楼宇',floor:'楼层',room:'房间'});
export const attributeTypes = Object.freeze({bool:'布尔',int64:'整数',decimal:'定点数',text:'文本',enum:'枚举',date:'日期',datetime:'UTC 日期时间'});
export const pointTypes = Object.freeze({single_point:'单点状态',double_point:'双点状态',analog:'模拟量',counter:'累计量',enumeration:'枚举',text:'文本'});
export const validId = value => typeof value==='string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
export const validVersion = value => typeof value==='string' && /^(0|[1-9][0-9]{0,19})$(?![\s\S])/.test(value) && BigInt(value)<=18446744073709551615n;
const object = value => !!value && typeof value==='object' && !Array.isArray(value);
const keys = (value,required,optional=[]) => object(value) && required.every(key=>Object.hasOwn(value,key)) && Object.keys(value).every(key=>required.includes(key)||optional.includes(key));
const text = (value,maximum,required=false,multiline=false) => typeof value==='string' && value.length<=maximum && (!required || value.trim().length>0) && !(multiline?/[^\P{Cc}\n\t]/u:/\p{Cc}/u).test(value) && !/[\uD800-\uDFFF]/u.test(value);
const optionalId = value => value==='' || validId(value);
const unique = (items,key) => new Set(items.map(item=>item[key])).size===items.length;
const int64 = value => typeof value==='string' && /^(0|-?[1-9][0-9]{0,18})$(?![\s\S])/.test(value) && BigInt(value)>=-9223372036854775808n && BigInt(value)<=9223372036854775807n;
const decimal = value => typeof value==='string' && /^-?(0|[1-9][0-9]*)(\.[0-9]+)?$(?![\s\S])/.test(value) && value.length<=64 && value.replace(/[^0-9]/g,'').length<=38 && !/^-0(\.0+)?$(?![\s\S])/.test(value);
function numericCompare(a,b){
  const precision=Math.max(a.split('.')[1]?.length || 0,b.split('.')[1]?.length || 0);
  const integer=value=>{const negative=value.startsWith('-'),[whole,fraction='']=value.replace(/^-/, '').split('.');return BigInt(whole+fraction.padEnd(precision,'0'))*(negative?-1n:1n);};
  const left=integer(a),right=integer(b);return left<right?-1:left>right?1:0;
}
export function validAttributeValue(definition,value) {
  if(definition.type==='bool')return typeof value==='boolean';
  if(typeof value!=='string')return false;
  if(definition.type==='int64' && !int64(value) || definition.type==='decimal' && !decimal(value))return false;
  if(['int64','decimal'].includes(definition.type) && (Object.hasOwn(definition,'minimum') && (!decimal(definition.minimum) || numericCompare(value,definition.minimum)<0) || Object.hasOwn(definition,'maximum') && (!decimal(definition.maximum) || numericCompare(value,definition.maximum)>0)))return false;
  if(definition.type==='int64')return int64(value);
  if(definition.type==='decimal')return decimal(value) && ((value.split('.')[1]?.length || 0)<=(definition.precision ?? 0));
  if(definition.type==='text')return text(value,definition.maxLength ?? 256,false,true);
  if(definition.type==='enum')return Array.isArray(definition.enumOptions) && definition.enumOptions.some(option=>option?.key===value);
  if(definition.type==='date')return /^(?!0000)\d{4}-\d{2}-\d{2}$(?![\s\S])/.test(value) && Number.isFinite(Date.parse(value)) && new Date(value).toISOString().slice(0,10)===value;
  if(definition.type==='datetime')return /^(?!0000)\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$(?![\s\S])/.test(value) && Number.isFinite(Date.parse(value)) && new Date(value).toISOString()===value;
  return false;
}
function validateDirectoryUnchecked(directory) {
  const errors=[];
  if(new TextEncoder().encode(JSON.stringify(directory)).length>2*1024*1024)return ['设备目录超过 2 MiB。'];
  if(!keys(directory,['schemaVersion','projectId','stations','areas','equipment'],['auxiliaryPresentation','projectTemplates','primaryWiring']) || directory.schemaVersion!==1 || !validId(directory.projectId) || ['stations','areas','equipment'].some(key=>!Array.isArray(directory[key])))return ['设备目录格式或版本无效。'];
  if(Object.hasOwn(directory,'auxiliaryPresentation')){
    const p=directory.auxiliaryPresentation,allowed=['fire','security','monitoring','environment','lighting','water','power','general'];
    if(!keys(p,['schemaVersion','enabledModules'])||p.schemaVersion!==1||!Array.isArray(p.enabledModules)||p.enabledModules.length>8||new Set(p.enabledModules).size!==p.enabledModules.length||p.enabledModules.some(id=>!allowed.includes(id)))return ['辅控模块配置无效、重复或包含未知模块。'];
  }
  const {stations,areas,equipment}=directory;
  if([...stations,...areas,...equipment].some(item=>!object(item)))return ['设备目录对象格式无效。'];
  if(stations.length+areas.length+equipment.length>2000 || equipment.reduce((sum,item)=>sum+['attributeDefinitions','attributeValues','slots','pointBindings'].reduce((n,key)=>n+(item[key]?.length || 0),0),0)>10000)return ['设备目录超出当前有界编辑范围。'];
  for(const [items,key] of [[stations,'stationId'],[areas,'areaId'],[equipment,'equipmentId']])if(!unique(items,key))errors.push('稳定对象 ID 重复。');
  const stationIds=new Set(stations.map(item=>item.stationId)), areaMap=new Map(areas.map(item=>[item.areaId,item]));
  const basic=item=>text(item.name,128,true)&&text(item.code,128)&&text(item.description,2048,false,true);
  for(const item of stations)if(!keys(item,['stationId','name','code','description']) || !validId(item.stationId) || !basic(item))errors.push('站点名称、编码或格式无效。');
  for(const item of areas){
    if(!keys(item,['areaId','stationId','parentAreaId','type','name','code','description','sortOrder']) || !validId(item.areaId) || !stationIds.has(item.stationId) || !optionalId(item.parentAreaId) || !Object.hasOwn(areaTypes,item.type) || !basic(item) || !Number.isInteger(item.sortOrder) || item.sortOrder<-1000000 || item.sortOrder>1000000){errors.push('区域位置、类型或格式无效。');continue;}
    const visited=new Set([item.areaId]);let parent=item.parentAreaId,depth=1;
    while(parent){const ancestor=areaMap.get(parent);if(!ancestor || ancestor.stationId!==item.stationId || visited.has(parent)){errors.push('区域层级存在孤儿、跨站关系或循环。');break;}visited.add(parent);parent=ancestor.parentAreaId;if(++depth>8){errors.push('区域层级最多 8 层。');break;}}
  }
  for(const item of equipment){
    if(!keys(item,['equipmentId','stationId','areaId','name','category','code','description','configurationStatus','attributeDefinitions','attributeValues','slots','pointBindings'],['auxiliaryMonitoring','auxiliarySpatial','cardTemplate','projectTemplate','runtimeStatistics']) || !validId(item.equipmentId) || !stationIds.has(item.stationId) || !optionalId(item.areaId) || item.areaId && areaMap.get(item.areaId)?.stationId!==item.stationId || !basic(item) || !validId(item.category) || !['pending','ready'].includes(item.configurationStatus) || ['attributeDefinitions','attributeValues','slots','pointBindings'].some(key=>!Array.isArray(item[key]) || item[key].length>128)){errors.push('设备位置、定义或格式无效。');continue;}
    if(['attributeDefinitions','attributeValues','slots','pointBindings'].some(key=>item[key].some(value=>!object(value)))){errors.push('设备属性、槽或绑定格式无效。');continue;}
    const definitions=new Map(item.attributeDefinitions.map(definition=>[definition.attributeId,definition])),slots=new Map(item.slots.map(slot=>[slot.slotId,slot]));
    if(!unique(item.attributeDefinitions,'attributeId') || !unique(item.attributeValues,'attributeId') || !unique(item.slots,'slotId') || !unique(item.pointBindings,'bindingId') || !unique(item.pointBindings,'slotId'))errors.push('设备属性、槽位或绑定 ID 重复。');
    for(const definition of item.attributeDefinitions){
      if(!keys(definition,['attributeId','name','type','unit','required'],['precision','minimum','maximum','maxLength','enumOptions']) || !validId(definition.attributeId) || !text(definition.name,128,true) || !Object.hasOwn(attributeTypes,definition.type) || !text(definition.unit,64) || typeof definition.required!=='boolean' || Object.hasOwn(definition,'precision') && (!Number.isInteger(definition.precision) || definition.precision<0 || definition.precision>18) || Object.hasOwn(definition,'maxLength') && (!Number.isInteger(definition.maxLength) || definition.maxLength<1 || definition.maxLength>4096) || ['minimum','maximum'].some(key=>Object.hasOwn(definition,key) && !(definition.type==='int64'?int64(definition[key]):decimal(definition[key]))))errors.push('静态属性定义或无损数值约束无效。');
      if(Object.hasOwn(definition,'precision') && definition.type!=='decimal' || Object.hasOwn(definition,'maxLength') && definition.type!=='text' || ['minimum','maximum'].some(key=>Object.hasOwn(definition,key) && !['int64','decimal'].includes(definition.type)) || Object.hasOwn(definition,'enumOptions') && definition.type!=='enum')errors.push('属性约束必须与静态类型一致。');
      if(definition.minimum!==undefined && definition.maximum!==undefined && (definition.type==='int64'?int64(definition.minimum)&&int64(definition.maximum):decimal(definition.minimum)&&decimal(definition.maximum)) && numericCompare(definition.minimum,definition.maximum)>0)errors.push('属性最小值不能大于最大值。');
      if(definition.type==='decimal' && ['minimum','maximum'].some(key=>Object.hasOwn(definition,key) && typeof definition[key]==='string' && (definition[key].split('.')[1]?.length || 0)>(definition.precision ?? 0)))errors.push('定点数约束超出声明的小数位。');
      if(definition.type==='enum' && (!Array.isArray(definition.enumOptions) || !definition.enumOptions.length || definition.enumOptions.length>128 || !unique(definition.enumOptions,'key') || definition.enumOptions.some(option=>!keys(option,['key','label']) || !validId(option.key) || !text(option.label,128,true))))errors.push('枚举属性须有唯一稳定键与显示文字。');
    }
    for(const value of item.attributeValues)if(!keys(value,['attributeId','value']) || !definitions.has(value.attributeId) || !validAttributeValue(definitions.get(value.attributeId),value.value))errors.push('静态属性值与定义不一致。');
    for(const slot of item.slots)if(!keys(slot,['slotId','name','allowedPointTypes','unit','required']) || !validId(slot.slotId) || !text(slot.name,128,true) || !Array.isArray(slot.allowedPointTypes) || !slot.allowedPointTypes.length || new Set(slot.allowedPointTypes).size!==slot.allowedPointTypes.length || slot.allowedPointTypes.some(type=>!Object.hasOwn(pointTypes,type)) || !text(slot.unit,64) || typeof slot.required!=='boolean')errors.push('设备点位槽定义无效。');
    for(const binding of item.pointBindings)if(!keys(binding,['bindingId','slotId','pointId'],['reportedName']) || !validId(binding.bindingId) || !slots.has(binding.slotId) || !validId(binding.pointId)
      || Object.hasOwn(binding,'reportedName')&&!text(binding.reportedName,128,true))errors.push('点位绑定或源上报名称无效。');
    errors.push(...templateDeviceErrors(item));
    errors.push(...runtimeStatisticsErrors(item));
    if(item.configurationStatus==='ready' && (item.attributeDefinitions.some(definition=>definition.required && !item.attributeValues.some(value=>value.attributeId===definition.attributeId)) || item.slots.some(slot=>slot.required && !item.pointBindings.some(binding=>binding.slotId===slot.slotId))))errors.push('标为已组态的设备须补齐必填属性与槽绑定。');
  }
  const bindingIds=equipment.flatMap(item=>item.pointBindings?.map(binding=>binding?.bindingId) || []);if(new Set(bindingIds).size!==bindingIds.length)errors.push('工程内设备绑定 ID 重复。');
  const normalized=value=>value.normalize('NFC').trim().toLowerCase();
  for(const [items,scope] of [[stations,()=> 'project'],[areas,item=>`${item.stationId}:${item.parentAreaId}`],[equipment,item=>item.stationId]]){const used=new Set();for(const item of items){if(!item.code?.trim())continue;const key=`${scope(item)}:${normalized(item.code)}`;if(used.has(key))errors.push('同一位置的编码重复。');used.add(key);}}
  return [...new Set([...errors,...primaryWiringErrors(directory),...validateMonitoringDirectory(directory),...spatialDirectoryErrors(equipment),...projectTemplateErrors(directory)])];
}
export function validateDirectory(directory){try{return validateDirectoryUnchecked(directory);}catch{return ['设备目录或属性结构无效。'];}}
export function createDirectory(projectId){return {schemaVersion:1,projectId,stations:[],areas:[],equipment:[]};}
export function newStableId(prefix){return `${prefix}-${globalThis.crypto.randomUUID()}`;}
export function createStation(){return {stationId:newStableId('station'),name:'新站点',code:'',description:''};}
export function createArea(stationId,parentAreaId=''){return {areaId:newStableId('area'),stationId,parentAreaId,type:'general',name:'新区域',code:'',description:'',sortOrder:0};}
export function createEquipment(stationId,areaId=''){return {equipmentId:newStableId('equipment'),stationId,areaId,name:'新设备',category:'general',code:'',description:'',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]};}
export function equipmentLocation(directory,item){const names=[];let current=directory.areas.find(area=>area.areaId===item.areaId),count=0;while(current && count++<8){names.unshift(current.name);current=directory.areas.find(area=>area.areaId===current.parentAreaId);}names.unshift(directory.stations.find(station=>station.stationId===item.stationId)?.name || '位置缺失');return names.join(' / ');}
export function compatiblePoints(slot,points){return points.filter(point=>slot.allowedPointTypes.includes(point.type) && point.unit===slot.unit);}
export function setAttributeValue(equipment,attributeId,value){return {...equipment,attributeValues:[...equipment.attributeValues.filter(item=>item.attributeId!==attributeId),...(value===undefined?[]:[{attributeId,value}])]};}
export function bindPoint(equipment,slotId,pointId){
  const old=equipment.pointBindings.find(item=>item.slotId===slotId);
  if(old?.pointId===pointId)return equipment;
  return {...equipment,pointBindings:[...equipment.pointBindings.filter(item=>item.slotId!==slotId),...(pointId?[{bindingId:old?.bindingId || newStableId('binding'),slotId,pointId}]:[])]};
}
