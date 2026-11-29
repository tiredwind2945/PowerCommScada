// Full views and the realtime portion of a large station have separate bounds.
export const auxiliaryPointBudget=2000;
export const auxiliaryHomeRealtimeBudget=1024;
export function auxiliaryPointIds(devices,{drawer=false,slotPage=0}={}){
 return [...new Set(devices.flatMap(device=>[
  ...(drawer?device.readings.slice(slotPage*32,slotPage*32+32):device.readings).map(row=>row.pointId),
  ...(drawer?(device.specialized?.roles||[]).filter(role=>role.configured).map(role=>role.pointId):[])
 ]).filter(Boolean))];
}
