// One station may span several authenticated 32-reference subscriptions.
// Reject an oversized set as a whole; never silently omit equipment from health.
export const auxiliaryPointBudget=1024;
export function auxiliaryPointIds(devices,{drawer=false,slotPage=0}={}){
 return [...new Set(devices.flatMap(device=>[
  ...(drawer?device.readings.slice(slotPage*32,slotPage*32+32):device.readings).map(row=>row.pointId),
  ...(drawer?(device.specialized?.roles||[]).filter(role=>role.configured).map(role=>role.pointId):[])
 ]).filter(Boolean))];
}
