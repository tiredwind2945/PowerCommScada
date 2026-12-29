import {spatialCurrent} from '../equipment/auxiliary-spatial.mjs';
import {projectMonitoring} from './monitoring.mjs';
import {equipmentLocation} from '../equipment/model.mjs';
import {uniqueSource,formatPointTime,qualityLabel} from '../data/model.mjs';
import {auxiliaryModules,moduleFor,slotRows,slotReading,scopedAlarms,enabledModulesFor} from './model.mjs';
import {conditionNames,numericKind,severityLabel} from '../alarms/model.mjs';
import {compactSignalLabel,binarySignalPresentation} from './summary-presentation.mjs';
import {projectDeviceCard} from './device-cards/projection.mjs';
import {createLocationContext} from './environment-overview.mjs';
export function projectAuxiliarySnapshot({directory,revisionId,projectName='',points=[],readings={},summaries={},summaryMode=Object.keys(summaries).length>0,availabilityPending=false,initialAvailability=null,detail=null,alarms=null,alarmMessage='',message='',canRetryAlarms=false,canRetryData=false,preview=false}){
  const pointMap=new Map(points.map(point=>[point.pointId,point])),locate=createLocationContext(directory);
  const limitsByPoint=new Map();
  for(const {rule,enabled} of alarms||[]){
    if(!enabled||!numericKind(rule.kind)||!Number.isFinite(rule.threshold))continue;
    const limits=limitsByPoint.get(rule.pointId)||[];
    limits.push({kind:rule.kind,threshold:rule.threshold,nodeId:rule.nodeId});
    limitsByPoint.set(rule.pointId,limits);
  }
  const uncertainAlarmDeviceIds=new Set();
  const projectDevice=(device,pointMap,readings)=>{
    const values=slotRows(device).map(row=>{const value=slotReading(row,pointMap,readings,preview),point=pointMap.get(row.pointId),source=point&&uniqueSource(point);
      const limits=limitsByPoint.get(row.pointId)?.filter(limit=>!limit.nodeId||limit.nodeId===source?.nodeId);
      return {slotId:row.slot.slotId,allowedPointTypes:row.slot.allowedPointTypes,typedValue:value.state?.point?.value||null,label:row.slot.name,pointId:row.pointId,pointName:point?.name||'',nodeId:source?.nodeId||'',value:value.value,valueKind:value.state?.point?.value?.kind||'',unit:row.slot.unit||'',status:value.status,current:value.tone==='current',sourceInstant:value.state?.point?.sourceTime||null,sourceTime:value.state?formatPointTime(value.state.point.sourceTime):'未提供',receivedTime:value.state?formatPointTime(value.state.point.receivedTime):'—',quality:value.state?qualityLabel(value.state.point.quality):'待同步',analog:row.slot.allowedPointTypes?.includes('analog')===true,...(limits?.length?{measurementLimits:limits}:{})};});
    // The prototype's sensor layout is chosen by explicit slot units/types, never
    // by equipment names; point identity and raw typed-value formatting stay intact.
    const temperature=values.find(row=>row.analog&&['C','℃','°C'].includes(row.unit)),humidity=values.find(row=>row.analog&&row.unit==='%');
    const type=temperature&&humidity?'sensor':values.some(row=>row.analog)?'quantity':'status';
    const module=moduleFor(device),related=(alarms||[]).filter(record=>!['nodeConnectionLost','channelConnectionLost','crossPoint'].includes(record.rule.kind)&&device.pointBindings.some(binding=>binding.pointId===record.rule.pointId));
    const uncertain=related.some(record=>!record.state.synchronized||record.state.indeterminate),current=values.length>0&&values.every(row=>row.current)&&!uncertain;
    if(uncertain)uncertainAlarmDeviceIds.add(device.equipmentId);
    const triggered=related.filter(record=>record.state.active&&record.state.synchronized&&!record.state.indeterminate);
    const active=triggered.length>0;
    const rule=(triggered.find(record=>['critical','major'].includes(record.rule.severity))||triggered[0])?.rule;
    const activeCondition=rule?{pointId:rule.pointId,label:conditionNames[rule.kind]}:null;
    const specialized=projectMonitoring(device,values,directory,{preview});
    const displayedRows=specialized?values.filter(row=>specialized.roles.some(role=>role.slotId===row.slotId)):values;
    const clock=displayedRows.find(row=>row.current&&row.sourceInstant)
      ||displayedRows.find(row=>row.current)||displayedRows.find(row=>row.sourceInstant)||displayedRows[0];
    const card=projectDeviceCard(specialized?{...device,category:module}:device,displayedRows,related,{preview,location:equipmentLocation(directory,device)});
    if(specialized){
      const selected=specialized.roles.filter(role=>role.configured).slice(0,2);
      card.type.roles=selected.map((role,i)=>({...role,id:i?'secondary':'primary',name:role.label,type:role.isBoolean?'singlePoint':'analog',bound:!!role.pointId,required:true,exactText:values.find(row=>row.slotId===role.slotId)?.value||'—'}));
      card.sample.values=Object.fromEntries(selected.map((role,i)=>[i?'secondary':'primary',role.current?(role.isBoolean?role.active:role.value):null]));
      card.type.name=specialized.label;card.sample.unknown=!specialized.current||uncertain;card.sample.tone=card.sample.unknown?'unknown':specialized.tone==='normal'&&active?'warning':specialized.tone;card.sample.status=uncertain?'告警待同步':active&&specialized.tone==='normal'?'活动告警':specialized.status;}
    const locationContext=locate(device,card.type.naming);card.type.locationContext=locationContext;
    const fault=values.some(row=>{const signal=binarySignalPresentation(row,compactSignalLabel(device.name,row.label));return signal?.role==='fault'&&signal.active===true;});
    if(card.type.id==='generic'&&!specialized){card.sample.tone=current?(fault?'danger':active?'warning':'normal'):'unknown';card.sample.status=current?(fault?'故障':active?'告警':'数据有效'):preview?'草稿预览':'数据未知';}
    const spatial=!preview&&device.auxiliarySpatial
      ?spatialCurrent(device)?{spatialInstanceId:device.auxiliarySpatial.instanceId}:{spatialStale:true}
      :{};
    return {id:device.equipmentId,...spatial,dataSummary:preview?undefined:summaries[device.equipmentId],stationId:device.stationId,module,locationContext,specialized,name:device.name,displayName:card.type.naming.displayName,code:device.code,room:equipmentLocation(directory,device),floor:null,placed:false,type,icon:({monitoring:'chart',water:'drop',general:'devices'})[module]||module,activeAlarm:active,activeCondition,status:card.type.id==='generic'&&!specialized?(current?(fault?'danger':active?'warning':'normal'):'offline'):({normal:'normal',warning:'warning',danger:'danger',unknown:'offline'})[card.sample.tone],statusLabel:card.type.id==='generic'&&!specialized?(current?(fault?'故障':active?'告警':'当前有效'):preview?'草稿预览':'数据未知'):card.sample.status,temperature:temperature?.value,humidity:humidity?.value,value:values.map(row=>`${row.value}${row.unit?' '+row.unit:''}`).join(' · ')||'—',unit:'',secondary:values.map(row=>row.label).join(' · '),sourceTime:clock?.sourceTime||'未提供',receivedTime:clock?.receivedTime||'—',readings:values,card,attributes:(device.attributeDefinitions||[]).map(definition=>({name:definition.name,unit:definition.unit||'',value:String(device.attributeValues?.find(item=>item.attributeId===definition.attributeId)?.value??'未填写')})),description:device.description||'',configurationStatus:device.configurationStatus};
  };
  const devices=directory.equipment.map(device=>projectDevice(device,pointMap,readings))
    .sort((a,b)=>a.code.localeCompare(b.code,'zh-CN')||a.id.localeCompare(b.id));
  const drawerDevices=new Map();
  if(!preview&&detail?.points?.length){
    const detailPoints=new Map(detail.points.map(point=>[point.pointId,point]));
    const mergedPoints=new Map([...pointMap,...detailPoints]),mergedReadings={...readings,...detail.readings};
    for(const device of directory.equipment){
      if(device.pointBindings.some(binding=>detailPoints.has(binding.pointId))){
        drawerDevices.set(device.equipmentId,projectDevice(device,mergedPoints,mergedReadings));
      }
    }
  }
  const enabled=enabledModulesFor(directory);
  const sites=Object.fromEntries(directory.stations.map(station=>[station.stationId,{name:station.name,code:station.code,modules:auxiliaryModules.filter(module=>enabled.includes(module.id)&&(directory.auxiliaryPresentation||devices.some(device=>device.stationId===station.stationId&&device.module===module.id))).map(module=>module.id)}]));
  if(!Object.keys(sites).length)sites.empty={name:'未配置站点',code:'',modules:[]};
  const equipmentByPoint=new Map();
  for(const device of devices){
    if(!sites[device.stationId]?.modules.includes(device.module))continue;
    const points=new Set(device.readings.map(row=>row.pointId).filter(Boolean));
    for(const pointId of points){
      if(!equipmentByPoint.has(pointId))equipmentByPoint.set(pointId,[]);
      equipmentByPoint.get(pointId).push(device.id);
    }
  }
  const visible=scopedAlarms(alarms||[],directory.equipment).map(record=>({id:record.rule.ruleId,device:equipmentByPoint.get(record.rule.pointId)?.[0],equipmentIds:equipmentByPoint.get(record.rule.pointId)||[],title:conditionNames[record.rule.kind]||record.rule.ruleId,severity:record.state.synchronized&&!record.state.indeterminate?(['major','critical'].includes(record.rule.severity)?'danger':'warning'):'neutral',shelvingActive:record.state.shelvingActive===true,level:severityLabel(record.rule),guidance:record.rule.guidance||'',time:'时间见记录',state:record.state.active?'active':'recovered',ack:record.state.acknowledged,record})).filter(record=>record.device);
  return {projectId:directory.projectId,projectName,revisionId,preview,summaryMode:!preview&&summaryMode,availabilityPending:!preview&&availabilityPending,initialAvailability:preview?null:initialAvailability,sites,devices,drawerDevices,drawerMessage:detail?.message||'',alarms:visible,alarmReady:!preview&&alarms!==null,uncertainAlarmDeviceIds,alarmUncertain:(alarms||[]).some(record=>!record.state.synchronized||record.state.indeterminate),alarmMessage:preview?'草稿预览不读取运行告警':alarmMessage||((alarms||[]).some(record=>['nodeConnectionLost','channelConnectionLost','crossPoint'].includes(record.rule.kind)&&(record.state.active||record.state.occurrenceId&&!record.state.acknowledged))?'节点、通道连接及跨点组合告警需在告警中心核查，不等同设备单点告警。':''),message,canRetryAlarms:!preview&&canRetryAlarms,canRetryData:!preview&&canRetryData};
}
