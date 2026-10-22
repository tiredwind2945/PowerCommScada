// Local review projections. Floor membership is not a surveyed site position.
export function stationFloorSummaries(devices,statusOf){
 return [...new Set(devices.map(device=>device.floor))].filter(floor=>[1,2].includes(floor)).sort().map(floor=>{
  const members=devices.filter(device=>device.floor===floor);
  return {floor,total:members.length,abnormal:members.filter(device=>['warning','danger'].includes(statusOf(device))).length,
   unknown:members.filter(device=>statusOf(device)==='offline').length,unplaced:members.filter(device=>device.placed===false).length};
 });
}

export function roomMeasurementSummary(devices,statusOf){
 const sensors=devices.filter(device=>device.type==='sensor');
 const available=sensors.filter(device=>statusOf(device)!=='offline'&&Number.isFinite(device.temperature));
 const peakDevice=available.reduce((peak,device)=>!peak||device.temperature>peak.temperature?device:peak,null);
 const upper=peakDevice?.limits?.temperature?.upper,peak=peakDevice?.temperature??null;
 const unknown=sensors.filter(device=>statusOf(device)==='offline').length;
 const abnormal=sensors.filter(device=>['warning','danger'].includes(statusOf(device))).length;
 return {total:sensors.length,valid:available.length,unknown,abnormal,peak,
  excess:peak!==null&&Number.isFinite(upper)?Number((peak-upper).toFixed(1)):null,
  status:sensors.length&&unknown===sensors.length?'offline':sensors.some(device=>statusOf(device)==='danger')?'danger':abnormal?'warning':'normal'};
}

// Explicit bindings for this concept scene only. The monitored object is the
// illustrated transformer; sensor cabinet floor/room coordinates stay intact.
const SCENE_MEASUREMENTS=[{id:'oil1',label:'顶层油温'},{id:'pd1',label:'局部放电'}];
export function stationSceneMeasurements(devices){
 return SCENE_MEASUREMENTS.flatMap(binding=>{
  const device=devices.find(device=>device.id===binding.id&&device.module==='monitoring'&&device.type==='quantity');
  return device?[{device,label:binding.label}]:[];
 });
}
