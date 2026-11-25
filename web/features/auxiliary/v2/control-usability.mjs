// Review-only preferences and deterministic density fixtures. No runtime policy authority.
export const controlAreaKey=device=>`${device.floor}:${device.room}`;
export function filterControlDevices(devices,{search='',area='all',favoritesOnly=false,favorites=[]}={}){
 const term=search.trim().toLocaleLowerCase();
 return devices.filter(device=>(area==='all'||controlAreaKey(device)===area)&&(!favoritesOnly||favorites.includes(device.id))&&(!term||`${device.name} ${device.room} ${device.id} ${device.floor}F`.toLocaleLowerCase().includes(term)));
}
export function controlShortlist(devices,favorites,selectedId,limit=2,previousIds=[]){
 const current=new Map(devices.map(device=>[device.id,device]));
 const ids=[...new Set([...previousIds,...favorites])].filter(id=>current.has(id)).slice(0,limit);
 // Selecting a visible shortcut only changes its highlight. A directory selection
 // uses the last slot, preserving the other locations and current device values.
 if(current.has(selectedId)&&!ids.includes(selectedId)&&limit>0){
  if(ids.length<limit)ids.push(selectedId);else ids[ids.length-1]=selectedId;
 }
 return ids.map(id=>current.get(id));
}
export function unresolvedOperations(records){
 return records.map(record=>({...record,entries:record.entries.filter(entry=>['unanswered','failed'].includes(entry.outcome))})).filter(record=>record.entries.length);
}
export function controlModeExplanation(device,known=true){
 if(!known)return {source:'待同步',note:'数据未知，暂不可切换模式。'};
 return {source:device.controlSource||'设备快照',note:device.type==='pump'?'设备自动模式由本地控制器启停；切回自动只改变模式，不保证泵立即启停。':device.type==='air'?'空调“自动”是温控模式，不代表定时策略。人工操作只改变即时状态。':'设备自动模式由本地控制器管理；人工操作只改变即时状态。'};
}
export function expandControlDemoDevices(devices){
 const extra=[];
 const areas=[['控制室',1],['继保室',1],['通信室',1],['蓄电池室',1],['值班室',2],['资料室',2],['设备间',2],['门厅',1]];
 for(const [type,total] of [['light',30],['air',12]]){
  const existing=devices.filter(device=>device.type===type),sample=existing[0];if(!sample)continue;
  for(let index=existing.length;index<total;index++){
   const [room,floor]=areas[(index-existing.length)%areas.length];
   extra.push({...sample,id:`density-${type}-${index+1}`,name:`${room} ${index+1}# ${type==='light'?'照明回路':'空调'}`,room,floor,placed:false,status:'normal',quality:'good',dutyLighting:false,value:type==='light'?(index%3?'开启':'关闭'):(index%2?'运行':'待机'),secondary:type==='light'?'规模演示回路':'制冷 / 24℃',...(sample.control?{control:{...sample.control}}:{})});
  }
 }
 return [...devices,...extra];
}
