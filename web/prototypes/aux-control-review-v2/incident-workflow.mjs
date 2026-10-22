// Local review projections only: no command dispatch or inferred alarm recovery.
import {roomMeasurementSummary} from './station-workspace.mjs';
const severityRank={danger:0,warning:1,neutral:2};
const timeValue=alarm=>Number.isFinite(Date.parse(alarm.occurredAt))?Date.parse(alarm.occurredAt):String(alarm.time||'');
export function rankIncidentAlarms(alarms){
 return [...alarms].sort((a,b)=>Number(b.state==='active')-Number(a.state==='active')||
  (severityRank[a.severity]??2)-(severityRank[b.severity]??2)||Number(!!a.ack)-Number(!!b.ack)||
  String(timeValue(b)).localeCompare(String(timeValue(a)))||String(a.id).localeCompare(String(b.id)));
}
export const incidentForDevice=(alarms,id)=>rankIncidentAlarms(alarms.filter(alarm=>alarm.device===id))[0];

export function relatedIncidentDevices(source,devices){
 if(!source)return [];
 if(['door','light'].includes(source.type))return [source];
 const types=source.type==='sensor'?['air','fan','dehumidifier','heater']:
  source.type==='water'||source.module==='water'?['pump']:[];
 return devices.filter(device=>device.floor===source.floor&&device.room===source.room&&types.includes(device.type));
}

export function incidentDuration(alarm,device,known){
 if(!alarm)return '尚无关联告警记录';
 if(alarm.state!=='active')return '已恢复 · 保留原始告警记录';
 if(!known)return '当前持续时间待同步';
 const end=Date.parse(device.receivedTime),date=device.receivedTime?.slice(0,10);
 const start=Date.parse(alarm.occurredAt||`${date}T${alarm.time}+08:00`);
 if(!Number.isFinite(end)||!Number.isFinite(start)||end<start)return '持续时间待核查';
 const seconds=Math.floor((end-start)/1000),minutes=Math.floor(seconds/60),hours=Math.floor(minutes/60);
 return `持续 ${hours?hours+'小时':''}${minutes%60}分${seconds%60}秒 · 截至样本 ${device.receivedTime.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'—'}`;
}

export function densePlanGroups(devices,selectedId,statusOf){
 if(devices.length<12)return {individuals:devices,groups:[]};
 const candidates=new Map();
 for(const device of devices){
  const status=statusOf(device);
  if(device.type!=='sensor'||device.id===selectedId||!['normal','offline'].includes(status))continue;
  const key=`${device.floor}:${device.room}`;
  if(!candidates.has(key))candidates.set(key,[]);candidates.get(key).push(device);
 }
 const groups=[...candidates.entries()].filter(([,items])=>items.length>=3).map(([key,items])=>{
  const y=items.reduce((sum,item)=>sum+item.y,0)/items.length;
  const summary=roomMeasurementSummary(devices.filter(device=>device.floor===items[0].floor&&device.room===items[0].room),statusOf);
  return {key,devices:items,floor:items[0].floor,room:items[0].room,...summary,
   x:items.reduce((sum,item)=>sum+item.x,0)/items.length,y:Math.max(8,y-(y>50?12:5))};
 });
 const grouped=new Set(groups.flatMap(group=>group.devices.map(device=>device.id)));
 return {individuals:devices.filter(device=>!grouped.has(device.id)),groups};
}

export function incidentVerification(alarm,known,operations){
 if(!known)return {tone:'neutral',title:'数据待同步，暂不能核查',copy:'保留末次读数；不能据此判断现场是否恢复。'};
 const latest=new Map();
 for(const record of operations)for(const entry of record.entries)if(!latest.has(entry.id)&&!['kept','skipped'].includes(entry.outcome))latest.set(entry.id,entry);
 if(operations.some(record=>record.entries.some(entry=>entry.outcome==='unanswered')))return {tone:'warning',title:'存在未响应动作，执行结果待核查',copy:'未响应动作保留原状态，不自动重发，也不因其他操作成功而记为成功。'};
 if([...latest.values()].some(entry=>entry.outcome==='failed'))return {tone:'warning',title:'有动作执行失败，请核查设备',copy:'失败项未更新状态；相关告警仍以当前观测为准。'};
 if(alarm?.state==='active')return {tone:'warning',title:operations.length?'动作已有模拟反馈，告警仍在发生':'告警仍在发生，尚无关联操作',copy:'控制成功与异常恢复分别判断；请结合当前量测和现场核实。'};
 return {tone:'',title:alarm?'告警已恢复'+(alarm.ack?'':'，仍待确认'):'当前设备状态已读取',copy:'以当前数据质量、源时间和告警状态为核查依据。'};
}
