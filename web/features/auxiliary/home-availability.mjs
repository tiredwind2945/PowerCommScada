import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {uniqueSource} from '../data/model.mjs';
import {templateRoleSlotId} from '../equipment/card-template-model.mjs';
import {cardDefinitionForCategory} from './device-cards/definitions.mjs';
import {cardRoleNeedsCurrent,cardRoleSlotCompatible,cardRoleTypes,invalidCardTemplate} from './device-cards/projection.mjs';
import {compatibleMonitoringSlot,monitoringProfile,monitoringRoleTypes} from './monitoring.mjs';
import {slotRows} from './model.mjs';
import {readCalculatedAvailability} from './summary-client.mjs';

function requirementsForDevice(device){
 const rows=slotRows(device);
 if(!rows.length||rows.some(row=>!row.pointId))return null;
 const checks=new Map(rows.map(row=>[row.pointId,null]));
 const requireKinds=(pointId,kinds)=>{
  const known=checks.get(pointId);
  const allowed=known?kinds.filter(kind=>known.includes(kind)):kinds;
  if(!allowed.length)return false;
  checks.set(pointId,allowed);return true;
 };
 const monitoring=device.auxiliaryMonitoring,profile=monitoringProfile(monitoring?.profileId);
 if(profile){
  let configured=false;
  for(const role of profile.roles){
   const signal=monitoring.signals.find(entry=>entry.role===role.id);
   if(!signal){if(role.required)return null;continue;}
   const row=rows.find(entry=>entry.slot.slotId===signal.slotId);
   if(!row||!compatibleMonitoringSlot(role,row.slot)||role.types.includes('single_point')&&typeof signal.activeValue!=='boolean'
      ||!requireKinds(row.pointId,monitoringRoleTypes(role)))return null;
   configured=true;
  }
  return configured?checks:null;
 }
 const definition=cardDefinitionForCategory(device.category);
 if(!definition)return checks;
 if(invalidCardTemplate(device,definition))return null;
 for(const role of definition.roles){
  const slotId=templateRoleSlotId(device,role);
  const row=rows.find(entry=>entry.slot.slotId===slotId);
  const bound=!!row?.pointId&&cardRoleSlotCompatible(role,row.slot);
  if(cardRoleNeedsCurrent(role,bound)&&(!bound||!requireKinds(row.pointId,cardRoleTypes(role))))return null;
 }
 return checks;
}

export async function readHomeAvailability({projectId,revisionId,csrfToken,directory,points,pointIds,signal},fetcher=globalThis.fetch){
 const metadata=new Map(points.map(point=>[point.pointId,point])),wanted=new Set(pointIds);
 const devices=new Map(),groups=[],calculationIds=new Set();
 for(const device of directory.equipment){
  const requirements=requirementsForDevice(device);
  if(!requirements)continue;
  const acquired=[],calculated=new Map();
  let eligible=true;
  for(const [pointId,kinds] of requirements){
   const point=metadata.get(pointId);
   if(!wanted.has(pointId)||!point?.canReadRealtime){eligible=false;break;}
   if(point.sourceStatus==='calculated'){calculated.set(pointId,kinds);continue;}
   const source=uniqueSource(point);
   if(!source){eligible=false;break;}
   const {nodeId,bindingId,channelId}=source;
   acquired.push({nodeId,pointId,bindingId,channelId,...(kinds?{kinds}:{})});
  }
  if(!eligible)continue;
  const key=device.equipmentId;
  devices.set(key,{acquired:acquired.length,calculated});
  if(acquired.length)groups.push({key,points:acquired});
  for(const pointId of calculated.keys())calculationIds.add(pointId);
 }
 const request=createScadaRequester(fetcher,{timeoutMs:10000});
 const [result,calculationStates]=await Promise.all([
  groups.length?request('/api/v1/realtime/points/summary',{method:'POST',signal,
   headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},
   body:JSON.stringify({schemaVersion:1,projectId,revisionId,groups})}):null,
  readCalculatedAvailability(projectId,revisionId,[...calculationIds],signal,request)
 ]);
 signal?.throwIfAborted();
 const current=new Map();
 if(groups.length){
  if(result?.schemaVersion!==1||result.projectId!==projectId||result.configRevision!==revisionId
     ||!Array.isArray(result.groups)||result.groups.length!==groups.length)throw Error('首页点组摘要范围或版本不匹配。');
  for(const group of result.groups){
   if(!group)throw Error('首页点组摘要无效。');
   const size=devices.get(group.key)?.acquired;
   if(!size||current.has(group.key)||group.total!==size||!Number.isInteger(group.current)
      ||group.current<0||group.current>size||group.unknown!==size-group.current)throw Error('首页点组摘要计数无效。');
   current.set(group.key,group.current===size);
  }
 }
 const available=new Set();
 for(const [key,device] of devices){
  if(device.acquired&&!current.get(key))continue;
  if([...device.calculated].every(([pointId,kinds])=>{
   const state=calculationStates.get(pointId);
   return state?.current&&(!kinds||kinds.includes(state.kind));
  }))available.add(key);
 }
 return available;
}
