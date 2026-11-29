// Standalone review presentation; no device or service calls.
import {formatPointTime,validTime} from '../../data/model.mjs';

export const DEVICE_TYPE_LABELS={sensor:'温湿度传感器',air:'空调',fan:'排风机',water:'水浸探测器',smoke:'烟雾探测器',manual:'手动报警信号',door:'门禁',infrared:'红外探测器',ups:'不间断电源',quantity:'量测设备',light:'照明回路',pump:'排水泵'};

export function dataQuality(device,disconnected=false){
 const quality=disconnected||device.status==='offline'&&(!device.quality||device.quality==='good')?'stale':device.quality||'good';
 const labels={good:'良好',suspect:'可疑',bad:'无效',stale:'陈旧 / 待同步',unknown:'待同步'};
 return {code:quality,label:labels[quality]||labels.unknown,valid:quality==='good',tone:quality==='good'?'':quality==='suspect'?'warning':'neutral'};
}

export function measurementInsight(device,metric='value',disconnected=false){
 const quality=dataQuality(device,disconnected),value=Number(device[metric]);
 if(device.exactNumericOnly)return {available:false,label:'精确数值见设备详情',trend:'',upper:null,ratio:null};
 if(!quality.valid||device[metric]===null||device[metric]===undefined||device[metric]===''||!Number.isFinite(value))return {available:false,label:'数据待同步',trend:'',upper:null,ratio:null};
 const upper=device.limits?.[metric]?.upper,unit=metric==='temperature'?'℃':metric==='humidity'?'%':device.unit||'';
 const round=n=>Number(n.toFixed(1));
 const hasUpper=Number.isFinite(upper),excess=hasUpper?round(value-upper):null;
 const samples=(device.history||[]).filter(sample=>sample.quality==='good'&&Number.isFinite(sample[metric]));
 const latest=samples.at(-1),previous=latest&&samples.find(sample=>Date.parse(latest.time)-Date.parse(sample.time)===3600000);
 const delta=previous&&latest[metric]===value&&Date.parse(latest.time)===Date.parse(device.sourceTime)?round(value-previous[metric]):null;
 return {available:true,value,upper:hasUpper?upper:null,excess,unit,
  label:hasUpper?(excess>0?`超上限 ${excess}${unit}`:`距上限 ${round(upper-value)}${unit}`):'未配置阈值',
  trend:delta===null?'':delta===0?'近1h 持平':`近1h ${delta>0?'↑':'↓'}${Math.abs(delta)}${unit}`,
  ratio:hasUpper&&upper>0?Math.min(100,Math.max(0,value/upper*100)):null};
}

export function sourceTimeText(device){
 return device.sourceTime?.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'待同步';
}

export function latestSourceTimeText(devices){
 let latest=null,latestStamp=null,demoLatest=null,demoStamp=-Infinity;
 for(const device of devices){
  if(!Array.isArray(device.readings)){
   const stamp=Date.parse(device.sourceTime);
   if(dataQuality(device).valid&&Number.isFinite(stamp)&&stamp>demoStamp){demoLatest=device;demoStamp=stamp;}
   continue;
  }
  for(const row of device.readings){
   const time=row.sourceInstant;
   if(!row.current||!validTime(time)||time.trust==='untrusted')continue;
   const stamp=BigInt(time.seconds)*1000000000n+BigInt(time.nanos);
   if(latestStamp===null||stamp>latestStamp){latest=time;latestStamp=stamp;}
  }
 }
 if(latest){
  const text=formatPointTime(latest).match(/\d{2}:\d{2}:\d{2}/)?.[0];
  return text?`${text} UTC`:'待同步';
 }
 return demoLatest?sourceTimeText(demoLatest):'待同步';
}
