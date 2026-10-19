import {monitoringProfiles} from './monitoring.mjs';

export const emptyTopologyFilters=()=>({controller:'',circuit:'',zone:'',role:'',signalState:'on'});
export const topologyEnabled=module=>['fire','security'].includes(module);
export const topologyToken=(...parts)=>JSON.stringify(parts);
const absent=topologyToken('missing');
const name=device=>`${device.name} · ${device.id}`;
const controllerKey=device=>device.specialized?.profileId==='fireController'?topologyToken('controller',device.id):device.specialized?.controller?topologyToken('controller',device.specialized.controller.id):absent;
const circuitKey=device=>device.specialized?.profileId==='fireDevice'&&device.specialized.controller&&device.specialized.circuit?topologyToken('circuit',device.specialized.controller.id,device.specialized.circuit):absent;
const zoneKey=device=>device.specialized?.zone?topologyToken('zone',device.specialized.zone.id):absent;
const optionList=map=>[...map].map(([value,label])=>({value,label})).sort((a,b)=>a.label.localeCompare(b.label,'zh-CN'));
const has=(options,value)=>!value||options.some(option=>option.value===value);
export function topologyRoleState(role){
  if(!role?.isBoolean)return null;
  if(!role.configured)return 'unconfigured';
  return role.current&&typeof role.active==='boolean'?(role.active?'on':'off'):'unknown';
}
// The scope deliberately excludes live values. A state filter must keep its own inputs subscribed.
export function auxiliaryTopology(devices,{stationId,module,filters=emptyTopologyFilters()}={}){
  const list=topologyEnabled(module)?devices.filter(device=>device.stationId===stationId&&device.module===module):[];
  const controllers=new Map(),circuits=new Map(),zones=new Map(),roles=new Map();
  for(const profile of monitoringProfiles.filter(profile=>profile.module===module))for(const role of profile.roles.filter(role=>role.types.includes('single_point'))){
    if(!roles.has(role.id))roles.set(role.id,{id:role.id,label:role.label,on:role.on,off:role.off});
  }
  for(const device of list){
    const m=device.specialized;
    if(m?.profileId==='fireController')controllers.set(controllerKey(device),name(device));
    if(m?.zone)zones.set(zoneKey(device),`${m.zone.name} · ${m.zone.id}`);
  }
  // Unassigned fire ends and legacy entries remain identifiable; independent water systems are not ends.
  if(list.some(device=>device.specialized?.profileId==='fireDevice'&&!device.specialized.controller))controllers.set(absent,'末端未归属主机');
  const controllerOptions=optionList(controllers),zoneOptions=optionList(zones);
  if(list.some(device=>!device.specialized?.zone))zoneOptions.push({value:absent,label:'未配置业务区域 / 防区'});
  for(const device of list){
    const m=device.specialized;
    if(m?.profileId!=='fireDevice'||filters.controller&&controllerKey(device)!==filters.controller)continue;
    const key=circuitKey(device);
    circuits.set(key,key===absent?'末端未配置回路':`${m.controller.name} · ${m.controller.id} / ${m.circuit}`);
  }
  const circuitOptions=optionList(circuits);
  const valid=has(controllerOptions,filters.controller)&&has(circuitOptions,filters.circuit)&&has(zoneOptions,filters.zone)&&(!filters.role||roles.has(filters.role))&&['on','off','unknown','unconfigured'].includes(filters.signalState);
  const scope=valid?list.filter(device=>(!filters.controller||(filters.controller===absent?device.specialized?.profileId==='fireDevice'&&!device.specialized.controller:controllerKey(device)===filters.controller))&&(!filters.circuit||device.specialized?.profileId==='fireDevice'&&circuitKey(device)===filters.circuit)&&(!filters.zone||zoneKey(device)===filters.zone)):[];
  const summaries=[...roles.values()].map(role=>{
    const counts={on:0,off:0,unknown:0,unconfigured:0};
    for(const device of scope){const state=topologyRoleState(device.specialized?.roles.find(item=>item.id===role.id));if(state)counts[state]++;}
    return {...role,counts,total:Object.values(counts).reduce((a,b)=>a+b,0)};
  }).filter(role=>role.total>0);
  const matches=scope.filter(device=>!filters.role||topologyRoleState(device.specialized?.roles.find(role=>role.id===filters.role))===filters.signalState);
  return {valid,list,scope,matches,controllerOptions,circuitOptions,zoneOptions,roleOptions:[...roles.values()],summaries,unclassified:scope.filter(device=>!device.specialized).length};
}
export function topologyPointIds(model,{open=false,filters=emptyTopologyFilters()}={}){
  if(!open&&!filters.role)return [];
  return [...new Set(model.scope.flatMap(device=>(device.specialized?.roles||[]).filter(role=>role.configured).map(role=>role.pointId)).filter(Boolean))];
}
