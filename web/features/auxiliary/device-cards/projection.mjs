import {cardDefinitionForCategory} from './definitions.mjs';
import {templateRoleSlotId,templateDeviceErrors} from '../../equipment/card-template-model.mjs';
import {equipmentCardVisual} from './visuals.mjs';
import {equipmentNamePresentation} from '../../../shared/point-recognition/presentation.mjs';
import {compactSignalLabel} from '../summary-presentation.mjs';
const numericKinds=new Set(['float32','float64','int64','uint64','decimal']);
// Cards read the value field, while wire decimals use coefficient and scale.
export const cardRoleTypes=role=>role.type==='singlePoint'?['singlePoint']:['float64','int64','uint64'];
export const cardRoleNeedsCurrent=(role,bound)=>role.required||bound&&['fault','tamper','communicationFault'].includes(role.id);
export const cardRoleSlotCompatible=(role,row)=>!!row&&row.allowedPointTypes?.includes(role.type==='analog'?'analog':'single_point')&&role.units.includes(row.unit);
export const invalidCardTemplate=(device,definition)=>device.cardTemplate?templateDeviceErrors(device).length>0:definition.version>=2;
function typedValue(row,type){
 const value=row?.typedValue;
 if(type==='singlePoint')return value?.kind==='singlePoint'&&typeof value.value==='boolean'?value.value:null;
 if(!value||!numericKinds.has(value.kind))return null;
 if(typeof value.value==='number')return Number.isFinite(value.value)?value.value:null;
 return typeof value.value==='string'&&/^-?\d+(?:\.\d+)?$/.test(value.value)?value.value:null;
}
export function projectDeviceCard(device,rows,related=[],{preview=false,location=''}={}){
 const naming=equipmentNamePresentation(device,rows);
 const definition=cardDefinitionForCategory(device.category);
 if(!definition){
  const measurements=rows.filter(row=>row.allowedPointTypes?.includes('analog'));
  const selected=measurements.length?measurements.slice(0,2):rows.slice(0,1);
  const current=rows.length>0&&rows.every(row=>row.current)&&!preview&&!related.some(r=>!r.state.synchronized||r.state.indeterminate);
  const roles=selected.map((row,i)=>{const bit=row.allowedPointTypes?.length===1&&row.allowedPointTypes[0]==='single_point'||row.typedValue?.kind==='singlePoint';return {id:i?'secondary':'primary',name:compactSignalLabel(device.name,row.label),unit:row.unit||'',type:bit?'singlePoint':row.allowedPointTypes?.includes('analog')?'analog':'text',required:true,bound:!!row.pointId,current:row.current&&!preview,on:'已置位',off:'未置位',exactText:row.value+(row.unit||''),sourceTime:row.sourceTime,receivedTime:row.receivedTime,quality:row.quality};});
  const values=Object.fromEntries(selected.map((row,i)=>[i?'secondary':'primary',current?(typedValue(row,roles[i].type)??row.value):null]));
  return {type:{id:'generic',name:'通用设备',device:device.name,short:naming.shortName,naming,location,roles,visual:equipmentCardVisual(device,rows)},sample:{values,unknown:!current,tone:current?'normal':'unknown',status:preview?'草稿预览':current?'数据有效':'数据未知',thresholds:{}},pointIds:rows.map(row=>row.pointId).filter(Boolean)};
 }
 const invalidTemplate=invalidCardTemplate(device,definition);
 const roles=definition.roles.map(role=>{
  const mapping=device.cardTemplate?.roles.find(r=>r.roleId===role.id);
  const matches=rows.filter(row=>device.cardTemplate?row.slotId===templateRoleSlotId(device,role):row.label===role.name),row=matches.length===1?matches[0]:null;
  const compatible=cardRoleSlotCompatible(role,row);
  const bound=!!(compatible&&row.pointId),raw=compatible?typedValue(row,role.type):null;
  const value=role.type==='singlePoint'&&raw!==null&&mapping?raw===mapping.activeValue:raw,current=bound&&row.current&&value!==null&&!preview&&!invalidTemplate;
  return {...role,...(mapping&&role.type==='singlePoint'?{activeValue:mapping.activeValue}:{}),bound,current,value:current?value:null,pointId:bound?row.pointId:'',unit:role.unit,exactText:row?row.value+row.unit:'',sourceTime:row?.sourceTime,receivedTime:row?.receivedTime,quality:row?.quality};
 });
 const values=Object.fromEntries(roles.map(role=>[role.id,role.value]));
 const missing=roles.some(role=>role.required&&!role.bound);
 const unknown=preview||invalidTemplate||missing||roles.some(role=>cardRoleNeedsCurrent(role,role.bound)&&!role.current)||related.some(r=>!r.state.synchronized||r.state.indeterminate);
 const fault=values.fault===true||values.tamper===true||values.communicationFault===true;
 const signalAlarm=['alarm','high','low'].some(key=>values[key]===true),warning=values.timeout===true;
 const active=related.some(r=>r.state.active&&r.state.synchronized&&!r.state.indeterminate);
 const tone=unknown?'unknown':fault?'danger':signalAlarm?'danger':warning||active?'warning':'normal';
 const status=preview?'草稿预览':missing?'关键点未绑定':unknown?'数据未知':fault?values.tamper===true?'防拆报警':values.fault===true?'设备故障':'通信异常':signalAlarm?'报警':warning?'开启超时':active?'活动告警':'数据有效';
 const thresholds={};
 for(const role of roles){const rules=related.filter(r=>r.rule.pointId===role.pointId&&r.rule.kind==='analogHigh'&&Number.isFinite(r.rule.threshold));if(rules.length===1)thresholds[role.id]={value:rules[0].rule.threshold,unit:role.unit};}
 const attributes=device.attributeDefinitions||[],attribute=name=>{const defs=attributes.filter(a=>a.name===name&&a.type==='decimal'&&a.unit===(definition.id==='levelMm'?'mm':'m'));if(defs.length!==1)return null;const raw=device.attributeValues?.find(v=>v.attributeId===defs[0].attributeId)?.value;return typeof raw==='string'&&/^-?\d+(?:\.\d+)?$/.test(raw)&&Number.isFinite(Number(raw))?Number(raw):null;};
 const minimum=attribute('液位量程下限'),maximum=attribute('液位量程上限');
 const range=['level','levelMm'].includes(definition.id)&&minimum!==null&&maximum!==null&&minimum<maximum?[minimum,maximum]:undefined;
 return {type:{...definition,device:device.name,short:naming.shortName,naming,location,roles,range},sample:{values,unknown,tone,status,thresholds},pointIds:roles.filter(role=>role.bound).map(role=>role.pointId)};
}
