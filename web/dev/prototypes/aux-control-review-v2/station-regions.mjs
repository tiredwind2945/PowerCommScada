// Review-only spatial projection. Geometry follows the existing 960×560 floor
// illustrations; it is not surveyed geometry or a second engineering authority.
import {dataQuality,measurementInsight,sourceTimeText} from './measurement-presentation.mjs';
import {rankIncidentAlarms} from './incident-workflow.mjs';
import {isPendingAlarm} from './alarm-summary.mjs';

const FLOOR_ROOMS={
 1:[['控制室',70,64,330,250],['继保室',330,64,612,250],['通信室',612,64,890,250],['走廊',70,250,890,310],['蓄电池室',70,310,330,488],['消防泵房',330,310,612,488],['门厅',612,310,890,488]],
 2:[['值班室',70,64,330,250],['资料室',330,64,612,250],['会议室',612,64,890,250],['走廊',70,250,890,310],['设备间',70,310,480,488],['休息室',480,310,890,488]]
};
const OUTDOOR_AREAS=[
 {key:'yard',label:'室外配电区',sceneClass:'scene-switchyard'},
 {key:'transformers',label:'主变设备区',sceneClass:'scene-transformers',objectIds:['oil1','pd1']},
 {key:'annex',label:'附属用房',sceneClass:'scene-service-building'},
 {key:'entrance',label:'站区出入口',sceneClass:'scene-entrance'},
 {key:'perimeter',label:'围墙周界',sceneClass:'scene-perimeter'}
];
const collator=new Intl.Collator('zh-CN');
const round=value=>Number(value.toFixed(1));
const numberValue=device=>device.value!==null&&device.value!==undefined&&device.value!==''&&Number.isFinite(Number(device.value))?Number(device.value):null;
export const stationRoomKey=(floor,room)=>`${floor}:${room}`;

export function stationRoomBounds(floor, room){
 const bounds=FLOOR_ROOMS[floor]?.find(([label])=>label===room);
 if(!bounds)return null;
 const [,left,top,right,bottom]=bounds;
 return {left:left/9.6,top:top/5.6,width:(right-left)/9.6,height:(bottom-top)/5.6};
}

function roomPosition(floor,room){
 const bounds=FLOOR_ROOMS[floor]?.find(([label])=>label===room);
 if(!bounds)return null;
 const [,left,top,right,bottom]=bounds;
 return {x:(left+right)/19.2,y:top>=310?bottom/5.6-11:top/5.6+1,width:(right-left)/9.6,bottom:bottom/5.6};
}

export function summarizeStationRegion(definition,devices,alarms,{statusOf,qualityOf}={}){
 qualityOf ||= device=>dataQuality(device);
 statusOf ||= device=>qualityOf(device).valid?device.status:'offline';
 const unique=[...new Map(devices.map(device=>[device.id,device])).values()];
 const ids=new Set(unique.map(device=>device.id));
 const known=device=>qualityOf(device).valid&&statusOf(device)!=='offline';
 const unknown=unique.filter(device=>!known(device));
 const records=rankIncidentAlarms(alarms.filter(alarm=>ids.has(alarm.device)&&(alarm.state==='active'||isPendingAlarm(alarm))));
 const active=records.filter(alarm=>alarm.state==='active');
 // Business severity is retained independently of current measurement quality.
 const businessAlarms=active.filter(alarm=>['danger','warning'].includes(alarm.severity));
 const faults=unique.filter(device=>known(device)&&['danger','warning'].includes(statusOf(device)));
 const severity=businessAlarms.some(alarm=>alarm.severity==='danger')||faults.some(device=>statusOf(device)==='danger')?'danger':businessAlarms.length||faults.length?'warning':null;
 const primary=businessAlarms.find(alarm=>alarm.severity===severity);
 const primaryFault=faults.find(device=>statusOf(device)===severity)||faults[0];
 const primaryDevice=primary&&unique.find(device=>device.id===primary.device);
 const lastAlarm=!!primaryDevice&&!known(primaryDevice);
 const pending=records.filter(isPendingAlarm),recoveredPending=pending.filter(alarm=>alarm.state==='recovered');
 const tone=severity||(!unique.length?'unbound':unknown.length||active.some(alarm=>alarm.severity==='neutral')?'unknown':recoveredPending.length?'pending':'normal');
 const headline=primary?(lastAlarm?'末次 · ':'')+primary.title:primaryFault?(primaryFault.issue||primaryFault.value||'设备异常'):!unique.length?'未接入':unknown.length?'数据待同步':active.length?'通信告警':recoveredPending.length?'已恢复待确认':definition.membership==='monitored-object'?'关联量测有效':'正常';
 const sensors=unique.filter(device=>device.type==='sensor');
 const temperatures=sensors.filter(known).map(device=>({device,insight:measurementInsight(device,'temperature')})).filter(item=>item.insight.available);
 const humidities=sensors.filter(known).map(device=>({device,insight:measurementInsight(device,'humidity')})).filter(item=>item.insight.available);
 const peak=temperatures.reduce((peak,item)=>!peak||item.insight.value>peak.insight.value?item:peak,null);
 const humidPeak=humidities.reduce((peak,item)=>!peak||item.insight.value>peak.insight.value?item:peak,null);
 const humidityRange=humidities.length?[Math.min(...humidities.map(item=>item.insight.value)),Math.max(...humidities.map(item=>item.insight.value))]:null;
 const waters=unique.filter(device=>device.type==='water'),knownWaters=waters.filter(known);
 const wet=knownWaters.some(device=>['检出','有水','水浸告警'].includes(device.value));
 const smokes=unique.filter(device=>device.type==='smoke'||device.type==='manual');
 const smokeAlarms=businessAlarms.filter(alarm=>smokes.some(device=>device.id===alarm.device));
 const smokeSeverity=smokeAlarms.some(alarm=>alarm.severity==='danger')||smokes.some(device=>known(device)&&statusOf(device)==='danger')?'danger':smokeAlarms.length||smokes.some(device=>known(device)&&statusOf(device)==='warning')?'warning':null;
 const metrics=[];
 if(sensors.length){
  metrics.push({key:'temperature',label:'最高温度',value:peak?String(round(peak.insight.value)):'—',unit:peak?'℃':'',detail:peak?`${peak.insight.label} · ${peak.device.room}`:'数据待同步',tone:peak?.insight.excess>0?'warning':'',trend:peak?.insight.trend||''});
  metrics.push({key:'humidity',label:'相对湿度',value:humidityRange?(round(humidityRange[0])===round(humidityRange[1])?String(round(humidityRange[0])):`${Math.round(humidityRange[0])}–${Math.round(humidityRange[1])}`):'—',unit:humidityRange?'%':'',detail:humidPeak?humidPeak.insight.label:'数据待同步',tone:humidPeak?.insight.excess>0?'warning':''});
 }
 if(waters.length)metrics.push({key:'water',label:'水浸',value:wet?'有水':!knownWaters.length?'待同步':'未检出',unit:'',detail:!knownWaters.length?'当前状态未知':waters.length!==knownWaters.length?`${waters.length-knownWaters.length}台数据未知`:'有效观测',tone:wet?'danger':''});
 if(smokes.length)metrics.push({key:'smoke',label:'消防探测',value:smokeSeverity?(smokeAlarms.length&&smokeAlarms.every(alarm=>!known(unique.find(device=>device.id===alarm.device)))?'末次告警':smokeSeverity==='danger'?'告警':'故障'):smokes.every(device=>!known(device))?'待同步':'未触发',unit:'',detail:smokeAlarms[0]?.title||`${smokes.filter(known).length}/${smokes.length}台数据有效`,tone:smokeSeverity||''});
 // Explicit demo point metadata only; no name-based guessing or fake zeroes.
 for(const device of unique){
  const kind=device.id==='sf6'?'sf6':device.environmentMetric;
  const objectMetric=definition.membership==='monitored-object'&&['oil1','pd1'].includes(device.id);
  if(!['sf6','oxygen'].includes(kind)&&!objectMetric)continue;
  const valid=known(device)&&numberValue(device)!==null,insight=measurementInsight(device,'value',!valid);
  metrics.push({key:device.id,label:objectMetric?(device.id==='oil1'?'主变油温':'局部放电'):kind==='sf6'?'关联 SF₆':'氧气浓度',value:valid?device.value:'—',unit:valid?device.unit||'':'',detail:device.id==='sf6'?'GIS室监测点 · 采集于继保室':insight.available?insight.label:'数据待同步',tone:insight.available&&insight.excess>0?'warning':''});
 }
 const latest=unique.filter(known).filter(device=>Number.isFinite(Date.parse(device.sourceTime))).sort((a,b)=>Date.parse(b.sourceTime)-Date.parse(a.sourceTime))[0];
 return {...definition,devices:unique,total:unique.length,unknown,knownCount:unique.length-unknown.length,records,active,pending,recoveredPending,businessAlarms,severity,tone,headline,primary,lastAlarm,metrics,
  sensors:sensors.length,validSensors:temperatures.length,peak:peak?.insight||null,humidityRange,wet,
  unplaced:unique.filter(device=>device.placed===false||!roomPosition(device.floor,device.room)),sourceTime:latest?sourceTimeText(latest):'待同步'};
}

export function buildStationRegions(devices,alarms,options={}){
 const unique=[...new Map(devices.map(device=>[device.id,device])).values()];
 const summarize=(definition,members)=>summarizeStationRegion(definition,members,alarms,options);
 const floors=[...new Set(unique.map(device=>device.floor).filter(floor=>Number.isInteger(floor)&&floor>0))].sort((a,b)=>a-b).map(floor=>summarize({key:`floor${floor}`,label:`控制楼 ${floor}F`,kind:'floor',floor,parentKey:'building',path:'站区 / 控制楼'},unique.filter(device=>device.floor===floor)));
 const roomGroups=new Map();
 for(const device of unique){
  const key=Number.isInteger(device.floor)&&device.floor>0&&device.room?stationRoomKey(device.floor,device.room):'unassigned';
  if(!roomGroups.has(key))roomGroups.set(key,[]);roomGroups.get(key).push(device);
 }
 const rooms=[...roomGroups.entries()].map(([key,members])=>{
  const floor=key==='unassigned'?null:members[0].floor,room=key==='unassigned'?'位置待配置':members[0].room;
  return summarize({key,label:room,kind:'room',floor,parentKey:floor?`floor${floor}`:'building',path:floor?`控制楼 / ${floor}F`:'站区',position:roomPosition(floor,room)},members);
 }).sort((a,b)=>({danger:0,warning:1,unknown:2,pending:3,normal:4,unbound:5}[a.tone]-{danger:0,warning:1,unknown:2,pending:3,normal:4,unbound:5}[b.tone])||(a.floor||0)-(b.floor||0)||collator.compare(a.label,b.label));
 const building=summarize({key:'building',label:'控制楼',kind:'building',path:'站区'},unique);
 const outdoor=OUTDOOR_AREAS.map(area=>summarize({...area,kind:'outdoor',path:'站区',membership:area.objectIds?'monitored-object':'unbound'},area.objectIds?unique.filter(device=>area.objectIds.includes(device.id)&&device.module==='monitoring'&&device.type==='quantity'):[]));
 const regions=[building,...floors,...rooms,...outdoor];
 return {building,floors,rooms,outdoor,regions,byKey:new Map(regions.map(region=>[region.key,region]))};
}
