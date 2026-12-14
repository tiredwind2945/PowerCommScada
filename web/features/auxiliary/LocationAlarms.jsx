import React,{useState} from 'react';
import {alarmLocationReference} from '../alarms/location-reference.mjs';
import {isPendingAlarm,moduleAlarms,moduleAlarmState} from './alarm-summary.mjs';

const labels={active:'发生中',recovered:'已恢复未确认',unknown:'状态待同步'};
const priority={active:0,unknown:1,recovered:2};

// Map each record to the same station device as the navigation badge. Apply
// view filters only afterwards so a shared point cannot move between modules.
export function locationAlarms(alarms,models,visible,context,catalog){
  const floors=new Map(),unplaced=[],byDevice=new Map();
  const station=models.filter(d=>d.stationId===context.stationId);
  for(const alarm of moduleAlarms(alarms,station,context.module)){
    if(!visible.has(alarm.device))continue;
    if(!byDevice.has(alarm.device))byDevice.set(alarm.device,[]);
    byDevice.get(alarm.device).push(alarm);
  }
  const placed=new Set();
  for(const entry of catalog){
    const records=[];
    for(const id of entry.equipmentIds)placed.add(id);
    for(const id of new Set([...entry.equipmentIds,...(entry.sf6References||[])])){
      if(byDevice.has(id))records.push(...byDevice.get(id));
    }
    if(records.length)floors.set(entry.screenId,records);
  }
  for(const [id,records] of byDevice)if(!placed.has(id))unplaced.push(...records);
  return {floors,unplaced};
}

function countStates(records){
  const counts={active:0,recovered:0,unknown:0};
  for(const alarm of records)counts[moduleAlarmState(alarm)]++;
  return Object.entries(counts).filter(([,count])=>count>0);
}

export function floorAlarmLabel(records){
  return countStates(records).map(([key,count])=>labels[key]+' '+count+' 条').join(' · ');
}

export function FloorAlarmCounts({records}){
  if(!records?.length)return null;
  return countStates(records).map(([key,count])=><span key={key} className="aux-floor-count" data-phase={key}
    aria-label={labels[key]+' '+count+' 条'}>{key==='active'?'':key==='recovered'?'已恢复 ':'待同步 '}{count}</span>);
}

export function LocationAlarmGroup({title,records,models,selectedId,onSelect,expanded=false,located=false}){
  const [open,setOpen]=useState(expanded);
  const rows=[...records].sort((a,b)=>priority[moduleAlarmState(a)]-priority[moduleAlarmState(b)]
    ||Number(isPendingAlarm(b))-Number(isPendingAlarm(a)));
  return <details className="aux-directory-room aux-location-alarms" open={open}
    onToggle={event=>setOpen(event.currentTarget.open)}>
    <summary>{title}<span>{countStates(rows).map(([key,count])=>
      <b key={key} data-phase={key}>{labels[key]} {count} 条</b>)}</span></summary>
    {open&&rows.map(alarm=>{
      const device=models.get(alarm.device),phase=moduleAlarmState(alarm);
      const point=device.readings.find(item=>item.pointId===alarm.record?.rule.pointId)?.label;
      const label=labels[phase]+(phase==='recovered'?'':isPendingAlarm(alarm)?' · 待确认':alarm.ack?' · 已确认':'');
      const name=device.displayName||device.name;
      return <div className="aux-alarm-entry" key={alarm.id}>
        <button type="button" className="aux-location-alarm" data-phase={phase}
          aria-pressed={selectedId===device.id} onClick={()=>onSelect(device.id)}>
          <strong>{name}</strong>
          <small>{point||alarm.title}</small><span>{label}</span>
        </button>
        {located&&alarm.record&&alarmLocationReference(alarm.record)&&
          <button type="button" className="link-button" data-alarm-location={alarm.id}
            aria-label={'定位'+name+'的'+(point||alarm.title)}>定位</button>}
      </div>;
    })}
  </details>;
}
