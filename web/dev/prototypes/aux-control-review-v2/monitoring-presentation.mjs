import {dataQuality,measurementInsight} from './measurement-presentation.mjs';

// Explicit demo associations, separate from the collection device's floor/room.
const bindings={
 oil1:{object:'1# 主变',metric:'顶层油温',order:0,region:'transformers'},
 pd1:{object:'1# 主变',metric:'局部放电',order:1,region:'transformers'},
 sf6:{object:'GIS 室',metric:'SF₆浓度',order:2,note:'房间气体量测；GIS室空间关联尚未配置'},
 ups1:{object:'通信 UPS 01',metric:'供电模式',order:3}
};
const number=value=>!['number','string'].includes(typeof value)||typeof value==='string'&&!value.trim()?null:Number.isFinite(Number(value))?Number(value):null;
const hasTime=value=>typeof value==='string'&&Number.isFinite(Date.parse(value));
export function monitoringTime(value,clock=false){
 if(!hasTime(value))return '时标待同步';
 return clock?value.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'时标待同步':value.replace('T',' ').replace(/(?:Z|[+-]\d{2}:\d{2})$/,'');
}
export function monitoringHistory(device){
 const raw=(Array.isArray(device.history)?device.history:[]).slice(-120),invalidTime=raw.some(sample=>!hasTime(sample.time));
 const samples=raw.filter(sample=>hasTime(sample.time)).map(sample=>({time:sample.time,ms:Date.parse(sample.time),value:number(sample.value),quality:sample.quality||'unknown'})).sort((a,b)=>a.ms-b.ms);
 const segments=[];let segment=[];
 for(const sample of samples){
  sample.valid=sample.quality==='good'&&sample.value!==null;
  if(sample.valid){if(invalidTime&&segment.length){segments.push(segment);segment=[];}segment.push(sample);}
  else if(segment.length){segments.push(segment);segment=[];}
 }
 if(segment.length)segments.push(segment);
 return {samples,segments,validCount:samples.filter(sample=>sample.valid).length,invalidTime};
}
export function monitoringItem(device,{statusOf=d=>d.status,qualityOf=dataQuality,signalOf=d=>d.value,alarms=[]}={}){
 const descriptor=bindings[device.id]||{object:device.name,metric:device.type==='ups'?'供电模式':'在线量测',order:99};
 const status=statusOf(device),quality=qualityOf(device),signal=signalOf(device),value=number(device.value);
 const known=quality.valid&&status!=='offline'&&(device.type==='ups'?typeof signal==='string'&&signal.trim()!=='':value!==null);
 const active=alarms.filter(alarm=>alarm.device===device.id&&alarm.state==='active');
 const records=alarms.filter(alarm=>alarm.device===device.id&&(alarm.state==='active'||!alarm.ack));
 const severity=active.some(alarm=>alarm.severity==='danger')||status==='danger'?'danger':active.some(alarm=>alarm.severity==='warning')||status==='warning'?'warning':null;
 const insight=measurementInsight(device,'value',!known),upper=Number.isFinite(device.limits?.value?.upper)?device.limits.value.upper:null;
 const tone=severity||(!known?'offline':'normal');
 const hint=!known?'当前数据待同步':device.type==='ups'?(signal==='电池供电'?'续航数据未接入':active.length?'存在活动告警':'无活动告警'):insight.label;
 const priority=severity==='danger'?0:severity==='warning'?1:!known?2:insight.available&&insight.excess>0?3:4;
 return {device,...descriptor,status,quality,known,value,signal,active,records,severity,tone,insight,upper,hint,priority,history:monitoringHistory(device),
  reading:!known?'—':device.type==='ups'?signal:String(device.value),unit:known&&device.type!=='ups'?device.unit||'':'',
  qualityLabel:known?quality.label:quality.valid?'量测缺失':quality.label,
  sourceTime:monitoringTime(device.sourceTime),receivedTime:monitoringTime(device.receivedTime),
  collectionLocation:`${device.floor}F / ${device.room}`};
}
export function monitoringOverview(devices,context={}){
 const items=devices.map(device=>monitoringItem(device,context));
 items.sort((a,b)=>a.priority-b.priority||a.order-b.order||a.device.name.localeCompare(b.device.name,'zh-CN'));
 return {total:items.length,abnormal:items.filter(item=>item.severity).length,unknown:items.filter(item=>!item.known).length,items:items.slice(0,4),hidden:Math.max(0,items.length-4)};
}
