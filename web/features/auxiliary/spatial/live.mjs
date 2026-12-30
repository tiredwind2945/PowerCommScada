import {moduleAlarms,moduleAlarmState} from '../alarm-summary.mjs';
import {locationDevicePresentation} from '../location-presentation.mjs';
import {sectionForDevice} from '../v2/navigation.mjs';
import {sceneModel} from './scene-placements.mjs';

const rank={normal:1,unknown:2,warning:3,danger:4};
function highest(items){
  return items.reduce((tone,item)=>!tone||rank[item.tone]>rank[tone]?item.tone:tone,'');
}

function describe(device,records,snapshot){
  const active=records.filter(alarm=>moduleAlarmState(alarm)==='active');
  const recovered=records.some(alarm=>moduleAlarmState(alarm)==='recovered'&&!alarm.ack);
  const uncertain=!snapshot.alarmReady||snapshot.uncertainAlarmDeviceIds.has(device.id);
  const unknown=device.status==='offline'||device.card.sample.unknown;
  const tone=device.status==='danger'||active.some(alarm=>alarm.severity==='danger')?'danger':
    active.length||device.status==='warning'?'warning':unknown||uncertain?'unknown':'normal';
  const info=[];
  if(!unknown){
    const paired=device.specialized||['sensor','sf6','gasDensity'].includes(device.card.type.id);
    for(const field of locationDevicePresentation(device,{fieldLimit:paired?2:1}).fields){
      if(field.value&&field.value!=='—')info.push(field.value);
    }
  }
  if(unknown||!info.length&&device.status==='normal'
    ||device.status==='danger'&&!info.some(text=>text.includes(device.statusLabel)))info.push(device.statusLabel);
  if(active.length)info.push('告警发生中');
  else if(device.status==='warning')info.push(device.statusLabel);
  if(recovered)info.push('已恢复未确认');
  if(uncertain)info.push(snapshot.alarmReady?'告警待同步':'告警不可用');
  return {device,tone,status:[...new Set(info)].join(' · '),instanceId:device.spatialInstanceId};
}

// Keep identity scoped to a scene. Assign a shared alarm to its existing
// station owner before applying this view's filters or the model association.
export function spatialProjection(snapshot,context,kind=context?.module,{automatic=false}={}){
  const items=[],records=[],tones={};
  const result={items,records,tones,stale:0,aggregate:''};
  if(!snapshot||snapshot.preview||!context||kind!==context.module)return result;
  const enabled=new Set(snapshot.sites[context.stationId]?.modules);
  const station=snapshot.devices.filter(d=>d.stationId===context.stationId&&enabled.has(d.module));
  const visible=new Set(context.equipmentIds);
  const scenes=new Map();
  for(const device of station){
    if(!visible.has(device.id))continue;
    const section=sectionForDevice(device);
    if(kind!=='overview'&&kind!==section)continue;
    if(device.spatialStale){result.stale++;continue;}
    const model=automatic&&sceneModel(device);
    if(!device.spatialInstanceId&&!model)continue;
    if(!scenes.has(section))scenes.set(section,new Map());
    const linked=scenes.get(section),id=device.spatialInstanceId||'device:'+device.id;
    if(linked.has(id)){
      result.stale+=linked.get(id)?2:1;
      linked.set(id,null);
    }else linked.set(id,{device,model,instanceId:id});
  }
  for(const [section,linked] of scenes){
    const devices=[...linked.values()].filter(Boolean);
    const byId=new Map(devices.map(({device})=>[device.id,[]]));
    if(snapshot.alarmReady&&byId.size){
      for(const alarm of moduleAlarms(snapshot.alarms,station,section)){
        const target=byId.get(alarm.device);
        if(target){target.push(alarm);records.push(alarm);}
      }
    }
    for(const {device,model,instanceId} of devices){
      const item=describe(device,byId.get(device.id),snapshot);
      if(model){item.model=model;item.instanceId=instanceId;}
      items.push(item);
      if(kind!=='overview')tones[item.instanceId]=item.tone;
    }
  }
  result.aggregate=highest(items);
  return result;
}

// These groups are subsystem shortcuts, not surveyed equipment positions.
// Both transformers lead to the same area, with a single count for the pair.
const stationGroups=[
  ['controlBuilding','环境',['environment']],
  ['lamps','照明',['lighting']],
  ['perimeter','安防',['security']],
  ['pumpHouse','泵房',['water']],
  ['transformerWest','在线监测 / 消防',['monitoring','fire'],'transformerEast'],
];
export function stationDisplay({items,records}){
  const tones={},badges=[];
  for(const [id,label,sections,peer] of stationGroups){
    const members=items.filter(item=>sections.includes(sectionForDevice(item.device)));
    if(!members.length)continue;
    const tone=highest(members);
    tones[id]=tone;
    if(peer)tones[peer]=tone;
    const ids=new Set(members.map(item=>item.device.id));
    const related=records.filter(alarm=>ids.has(alarm.device));
    const ongoing=related.filter(alarm=>moduleAlarmState(alarm)==='active');
    const active=ongoing.length;
    const simulated=new Set(members.filter(item=>item.device.name.startsWith('【模拟】')).map(item=>item.device.id));
    const simulatedActive=ongoing.filter(alarm=>simulated.has(alarm.device)).length;
    const recovered=related.filter(alarm=>moduleAlarmState(alarm)==='recovered'&&!alarm.ack).length;
    const summary=simulatedActive===active?'模拟告警 '+active+' 条':
      '发生中 '+active+' 条'+(simulatedActive?'（含模拟 '+simulatedActive+' 条）':'');
    const status=[active?summary:'',recovered?'恢复待确认 '+recovered+' 条':'',
      tone==='unknown'?'状态待核实':!active&&tone!=='normal'?'设备异常':''].filter(Boolean).join(' · ');
    const present=new Set(members.map(item=>sectionForDevice(item.device)));
    const name=peer&&present.size===1?(present.has('fire')?'消防':'在线监测'):label;
    badges.push({instanceId:id,peer,tone,name:name+' · '+members.length+' 台',status});
  }
  return {tones,badges};
}

// Assign shared alarms at station scope before filtering by the visible layer.
export function stationFloorStatus(snapshot,context,entries){
  const {stationId,equipmentIds}=context;
  const enabled=new Set(snapshot.sites[stationId]?.modules);
  const station=new Map(snapshot.devices.filter(d=>d.stationId===stationId&&enabled.has(d.module)).map(d=>[d.id,d]));
  const visible=new Set(equipmentIds),counts=new Map(),uncertain=new Set(),recovered=new Set();
  for(const alarm of snapshot.alarmReady?snapshot.alarms:[]){
    const id=alarm.equipmentIds?alarm.equipmentIds.find(key=>station.has(key)):alarm.device;
    const state=moduleAlarmState(alarm);
    if(state==='unknown')uncertain.add(id);
    if(state==='recovered'&&!alarm.ack)recovered.add(id);
    if(state==='active')counts.set(id,(counts.get(id)||0)+1);
  }
  const status=new Map();
  for(const entry of entries){
    let count=0,unknown=!snapshot.alarmReady,abnormal=false,pending=false,total=0;
    for(const id of new Set(entry.equipmentIds)){
      const device=station.get(id);
      if(!device||!visible.has(id))continue;
      total++;
      count+=counts.get(id)||0;
      pending||=recovered.has(id);
      unknown||=uncertain.has(id)||snapshot.uncertainAlarmDeviceIds.has(id)
        ||device.status==='offline'||device.card.sample.unknown;
      abnormal||=device.status==='warning'||device.status==='danger';
    }
    const tone=count?'danger':abnormal||pending?'warning':!total||unknown?'unknown':'normal';
    const text=!total?'无可见设备':count?count+' 条告警':abnormal?'设备异常':unknown?'待同步':pending?'恢复待确认':'正常';
    status.set(entry.screenId,{tone,text});
  }
  return status;
}

export function siteProjection(snapshot,context,model){
  if(!model||!context||!snapshot||snapshot.preview||model.stationId!==context.stationId)return [];
  const enabled=new Set(snapshot.sites[model.stationId]?.modules);
  const visible=new Set(context.equipmentIds);
  const station=snapshot.devices.filter(d=>d.stationId===model.stationId&&enabled.has(d.module));
  const devices=new Map(station.filter(d=>visible.has(d.id)).map(d=>[d.id,d]));
  const byDevice=new Map();
  if(snapshot.alarmReady){
    for(const section of new Set(station.map(sectionForDevice))){
      for(const alarm of moduleAlarms(snapshot.alarms,station,section)){
        if(!devices.has(alarm.device))continue;
        if(!byDevice.has(alarm.device))byDevice.set(alarm.device,[]);
        byDevice.get(alarm.device).push(alarm);
      }
    }
  }
  return model.anchors.flatMap(({equipmentId:id,point})=>{
    const device=devices.get(id);
    if(!device)return [];
    const {tone,status}=describe(device,byDevice.get(id)||[],snapshot);
    return [{id,point,tone,status,label:device.name}];
  });
}
