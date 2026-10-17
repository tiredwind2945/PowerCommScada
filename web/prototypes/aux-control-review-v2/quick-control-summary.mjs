export const QUICK_CONTROL_GROUPS = [
 {type:'light',icon:'lighting',title:'全站灯光',unit:'回路',on:'开启',off:'关闭',open:'全部开灯',close:'全部关灯'},
 {type:'air',icon:'air-conditioner',title:'全站空调',unit:'台',on:'运行',off:'待机',open:'全部开空调',close:'全部关空调'}
];

export function controlState(device,getStatus=device=>device.status){
 const status=getStatus(device);
 if(status==='offline')return 'unknown';
 if(status!=='normal')return 'abnormal';
 if(['开启','运行'].includes(device.value))return 'on';
 if(['关闭','待机'].includes(device.value))return 'off';
 return 'unknown';
}

export function summarizeQuickControl(devices,getStatus){
 const counts={on:0,off:0,abnormal:0,unknown:0},areas=new Map(),eligible=[];
 for(const device of devices){
  const state=controlState(device,getStatus),key=`${device.floor}:${device.room}`;
  counts[state]++;
  if(state==='on'||state==='off')eligible.push(device);
  if(!areas.has(key))areas.set(key,{key,floor:device.floor,room:device.room,devices:[],on:0,off:0,abnormal:0,unknown:0});
  const area=areas.get(key);area.devices.push(device);area[state]++;
 }
 const priority=area=>area.abnormal?0:area.unknown?1:2;
 return {counts,eligible,regions:[...areas.values()].sort((a,b)=>priority(a)-priority(b)||a.floor-b.floor||a.room.localeCompare(b.room,'zh-CN'))};
}
