import {monitoringProfiles} from './monitoring.mjs';
import {equipmentCategories} from './navigation.mjs';

export const professionalProfiles=Object.freeze(monitoringProfiles.filter(profile=>['transformer','gis','arrester','breaker','dcPower','acPower','ups'].includes(profile.id)));
export const emptyProfessionalFilters=()=>({profile:'',role:'',signalState:'unknown'});
export const professionalRoleKey=(profileId,roleId)=>JSON.stringify([profileId,roleId]);
const professional=device=>professionalProfiles.some(profile=>profile.id===device.specialized?.profileId);
const booleanRole=role=>role.types.length===1&&role.types[0]==='single_point';
const states=role=>role.isBoolean?['on','off','unknown','unconfigured']:['current','unknown','unconfigured'];
export function professionalRoleState(role,{preview=false}={}){
  if(!role)return null;
  if(!role.configured)return 'unconfigured';
  if(preview||!role.current)return 'unknown';
  return role.isBoolean?(typeof role.active==='boolean'?(role.active?'on':'off'):'unknown'):'current';
}
// Structural scope never depends on current values: a filtered-out signal must remain subscribed.
export function professionalOverview(devices,{stationId,category='all',filters=emptyProfessionalFilters(),preview=false}={}){
  const list=devices.filter(device=>device.stationId===stationId&&equipmentCategories.includes(device.module)&&(category==='all'||device.module===category));
  const profiles=professionalProfiles.filter(profile=>category==='all'||profile.module===category);
  const profileOptions=[...profiles.map(profile=>({value:profile.id,label:profile.label,total:list.filter(device=>device.specialized?.profileId===profile.id).length})),{value:'other',label:'其他设备',total:list.filter(device=>!professional(device)).length}];
  const profileValid=(category==='all'||equipmentCategories.includes(category))&&(!filters.profile||profileOptions.some(option=>option.value===filters.profile));
  const scope=profileValid?list.filter(device=>!filters.profile||(filters.profile==='other'?!professional(device):device.specialized?.profileId===filters.profile)):[];
  const roleOptions=profiles.filter(profile=>scope.some(device=>device.specialized?.profileId===profile.id)).flatMap(profile=>profile.roles.map(role=>({...role,id:professionalRoleKey(profile.id,role.id),roleId:role.id,profileId:profile.id,label:`${profile.label} / ${role.label}`,isBoolean:booleanRole(role)})));
  const selectedRole=roleOptions.find(role=>role.id===filters.role);
  const valid=profileValid&&(!filters.role||!!selectedRole&&states(selectedRole).includes(filters.signalState));
  const summaries=valid?roleOptions.map(role=>{
    const counts={current:0,on:0,off:0,unknown:0,unconfigured:0};
    for(const device of scope.filter(device=>device.specialized?.profileId===role.profileId)){
      const projected=device.specialized.roles.find(item=>item.id===role.roleId);
      const state=professionalRoleState(projected,{preview});
      if(state)counts[state]++;
    }
    return {...role,counts,total:Object.values(counts).reduce((sum,count)=>sum+count,0)};
  }):[];
  const effectiveScope=valid?scope:[];
  const matches=effectiveScope.filter(device=>!selectedRole||device.specialized?.profileId===selectedRole.profileId&&professionalRoleState(device.specialized.roles.find(role=>role.id===selectedRole.roleId),{preview})===filters.signalState);
  return {valid,list,scope:effectiveScope,matches,profileOptions,roleOptions,summaries,other:effectiveScope.filter(device=>!professional(device)).length};
}
export function professionalPointIds(model,{open=false,filters=emptyProfessionalFilters()}={}){
  if(!open&&!filters.role)return [];
  return [...new Set(model.scope.filter(professional).flatMap(device=>device.specialized.roles.filter(role=>role.configured).map(role=>role.pointId)).filter(Boolean))];
}
