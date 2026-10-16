import {cardDefinitionForCategory} from './definitions.mjs';
const numericKinds=new Set(['float32','float64','int64','uint64','decimal']);
function typedValue(row,type){
 const value=row?.typedValue;
 if(type==='singlePoint')return value?.kind==='singlePoint'&&typeof value.value==='boolean'?value.value:null;
 if(!value||!numericKinds.has(value.kind))return null;
 if(typeof value.value==='number')return Number.isFinite(value.value)?value.value:null;
 return typeof value.value==='string'&&/^-?\d+(?:\.\d+)?$/.test(value.value)?value.value:null;
}
export function projectDeviceCard(device,rows,related=[],{preview=false,location=''}={}){
 const definition=cardDefinitionForCategory(device.category);
 if(!definition){
  const first=rows[0],current=!!first?.current&&rows.slice(0,4).every(row=>row.current)&&!preview&&!related.some(r=>!r.state.synchronized||r.state.indeterminate);
  return {type:{id:'generic',name:'通用设备',device:device.name,short:device.name,location,roles:[{id:'primary',name:first?.label||'主测点',unit:first?.unit||'',type:'analog',bound:!!first?.pointId,current,exactText:first?first.value+first.unit:'',sourceTime:first?.sourceTime,receivedTime:first?.receivedTime,quality:first?.quality}]},sample:{values:{primary:current?first.value:null},unknown:!current,tone:current?'normal':'unknown',status:preview?'草稿预览':current?'数据有效':'数据未知',thresholds:{}},pointIds:rows.slice(0,4).map(row=>row.pointId).filter(Boolean)};
 }
 const roles=definition.roles.map(role=>{
  const matches=rows.filter(row=>row.label===role.name),row=matches.length===1?matches[0]:null;
  const compatible=row&&row.allowedPointTypes?.includes(role.type==='analog'?'analog':'single_point')&&role.units.includes(row.unit);
  const bound=!!(compatible&&row.pointId),value=compatible?typedValue(row,role.type):null,current=bound&&row.current&&value!==null&&!preview;
  return {...role,bound,current,value:current?value:null,pointId:bound?row.pointId:'',unit:role.unit,exactText:row?row.value+row.unit:'',sourceTime:row?.sourceTime,receivedTime:row?.receivedTime,quality:row?.quality};
 });
 const values=Object.fromEntries(roles.map(role=>[role.id,role.value]));
 const missing=roles.some(role=>role.required&&!role.bound);
 const unknown=preview||missing||roles.some(role=>(role.required||['fault','tamper'].includes(role.id)&&role.bound)&&!role.current)||related.some(r=>!r.state.synchronized||r.state.indeterminate);
 const fault=values.fault===true||values.tamper===true;
 const signalAlarm=['alarm','high','low'].some(key=>values[key]===true),warning=values.timeout===true;
 const active=related.some(r=>r.state.active&&r.state.synchronized&&!r.state.indeterminate);
 const tone=unknown?'unknown':fault?'danger':signalAlarm?'danger':warning||active?'warning':'normal';
 const status=preview?'草稿预览':missing?'关键点未绑定':unknown?'数据未知':fault?values.tamper===true?'防拆报警':'设备故障':signalAlarm?'报警':warning?'开启超时':active?'活动告警':'数据有效';
 const thresholds={};
 for(const role of roles){const rules=related.filter(r=>r.rule.pointId===role.pointId&&r.rule.kind==='analogHigh'&&Number.isFinite(r.rule.threshold));if(rules.length===1)thresholds[role.id]={value:rules[0].rule.threshold,unit:role.unit};}
 const attributes=device.attributeDefinitions||[],attribute=name=>{const defs=attributes.filter(a=>a.name===name&&a.type==='decimal'&&a.unit==='m');if(defs.length!==1)return null;const raw=device.attributeValues?.find(v=>v.attributeId===defs[0].attributeId)?.value;return typeof raw==='string'&&/^-?\d+(?:\.\d+)?$/.test(raw)&&Number.isFinite(Number(raw))?Number(raw):null;};
 const minimum=attribute('液位量程下限'),maximum=attribute('液位量程上限');
 const range=definition.id==='level'&&minimum!==null&&maximum!==null&&minimum<maximum?[minimum,maximum]:undefined;
 return {type:{...definition,device:device.name,short:device.name,location,roles,range},sample:{values,unknown,tone,status,thresholds},pointIds:roles.filter(role=>role.bound).map(role=>role.pointId)};
}
