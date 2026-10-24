// Explicit isolated fixture; never imported by the production Web bundle.
import reference from '../../../config/examples/specialized-monitoring/reference.json' with {type:'json'};
import {monitoringProfile,createMonitoring} from '../../../web/features/auxiliary/monitoring.mjs';
export const revisionId='specialized-monitor-readonly-v1';
const booleanAlarmRoles=new Set(['intrusion','tamper','fault','timeout','groundFault','acLoss']);
export function catalog(){
  if(reference.schemaVersion!==1||reference.scenarioProfile!=='specialized-monitoring'||reference.purpose!=='simulation'||reference.readOnly!==true)throw Error('Specialized fixture must remain read-only simulation v1');
  const nextIoas=new Map(reference.channels.map(c=>[c.module,c.ioaBase]));
  const points=[];
  for(const device of reference.devices){
    const profile=monitoringProfile(device.profileId),channel=reference.channels.find(c=>c.module===device.module);
    if(!profile||profile.module!==device.module||!channel)throw Error('Unrecognized fixture profile or channel');
    for(const source of device.signals){
      const role=profile.roles.find(r=>r.id===source.role);if(!role)throw Error('Unknown fixture monitoring role');
      const type=role.types.includes('single_point')?'single_point':'analog',unit=source.unit||'';
      if(!role.types.includes(type)||!role.units.includes(unit)||(type==='single_point'?typeof source.activeValue!=='boolean'||typeof source.value!=='boolean':!Number.isFinite(source.value)))throw Error('Invalid fixture role type, unit or polarity');
      const ioa=nextIoas.get(device.module)+1;nextIoas.set(device.module,ioa);
      const alarm=type==='single_point'&&booleanAlarmRoles.has(source.role)?{kind:'booleanEquals',threshold:0,hysteresis:0}:source.alarm;
      points.push({...source,sourcePointId:`${device.id}.${source.role}`,key:source.role,label:role.label,name:`${device.name} · ${role.label}`,type,unit,
        deviceId:device.id,equipmentCode:device.id,equipmentName:device.name,category:device.module,profileId:device.profileId,
        propertyCode:source.role,channelId:channel.channelId,nodeId:reference.nodeId,ioa,typeId:type==='single_point'?30:36,
        alternateValue:type==='single_point'?!source.value:source.alternateValue,amplitude:0,
        ...(alarm?{alarm,alarmValue:type==='single_point'?source.activeValue:source.alternateValue}:{}),
        historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:type==='single_point'?'events':'realtime'}});
    }
  }
  if(points.length!==38||points.filter(p=>p.type==='single_point').length!==19||points.filter(p=>p.alarm).length!==17)throw Error('Specialized fixture budget changed');
  return {...structuredClone(reference),modules:{security:'安防',monitoring:'专业监测',power:'电源'},updateIntervalMs:200,points};
}
export function pointCsv(points){
  const fields=['sourcePointId','name','type','ioa','typeId','unit','equipmentCode','equipmentName','category','propertyCode'];
  const escape=value=>'"'+String(value??'').replaceAll('"','""')+'"';
  return fields.join(',')+'\n'+points.map(p=>fields.map(k=>escape(p[k])).join(',')).join('\n')+'\n';
}
// Generation supplies product identities and row versions. Its optional default
// historyPolicy must not erase the explicitly frozen acceptance input policy.
export function mergeGeneratedPoint(source,point){
  if(!source?.historyPolicy||point?.type!==source.type||point.unit!==source.unit||!Array.isArray(point.iec104Inputs)||point.iec104Inputs.length!==1||point.iec104Inputs[0].channelId!==source.channelId||point.iec104Inputs[0].ioa!==source.ioa)throw Error('Generated point differs from its frozen source or history policy');
  return {...source,...point,historyPolicy:structuredClone(source.historyPolicy)};
}
// Resolve generated stable IDs, never synthesize or guess product identities.
export function monitoringManifest(directory,points,fixture=catalog()){
  return {schemaVersion:1,kind:'auxiliaryMonitoringImport',projectId:directory.projectId,devices:fixture.devices.map(source=>{
    const configured=points.filter(p=>p.deviceId===source.id),codes=new Set(configured.map(p=>`${p.channelId}:${p.equipmentCode}`));
    const device=directory.equipment.find(e=>codes.has(e.code));if(!device)throw Error('Generated equipment not found: '+source.id);
    return {equipmentId:device.equipmentId,auxiliaryMonitoring:{...createMonitoring(source.profileId),zoneAreaId:source.zoneAreaId||'',signals:configured.map(p=>{
      const binding=device.pointBindings.find(b=>b.pointId===p.pointId),slot=binding&&device.slots.find(s=>s.slotId===binding.slotId);if(!slot)throw Error('Generated slot missing: '+p.sourcePointId);
      return {role:p.propertyCode,slotId:slot.slotId,pointId:p.pointId,unit:p.unit,...(p.type==='single_point'?{activeValue:p.activeValue}:{})};
    })}};
  })};
}
