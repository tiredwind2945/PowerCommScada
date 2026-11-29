// Presentation receives only the published projection; no fixture data or control inference.
export function overviewAlarmsKnown(devices,{alarmReady=false,alarmUncertain=false,uncertainAlarmDeviceIds,preview=false}={}){
  const uncertain=uncertainAlarmDeviceIds?devices.some(device=>uncertainAlarmDeviceIds.has(device.id)):alarmUncertain;
  return alarmReady&&!uncertain&&!preview;
}

export const overviewAbnormalCount=devices=>devices.filter(device=>device.activeAlarm||['warning','danger'].includes(device.status)).length;

export function overviewInventory(devices,snapshot){
  const unknown=devices.filter(d=>d.dataSummary ? !d.dataSummary.total||d.dataSummary.unknown>0 : snapshot?.summaryMode||d.status==='offline'||d.card?.sample.unknown||!d.readings?.length||d.readings.some(row=>!row.current)).length;
  return {total:devices.length,unknown,current:devices.length-unknown,alarmsKnown:overviewAlarmsKnown(devices,snapshot)};
}
export function overviewPriority(devices){const rank={danger:0,warning:1,offline:2,normal:3};return [...devices].sort((a,b)=>(rank[a.status]??2)-(rank[b.status]??2));}
