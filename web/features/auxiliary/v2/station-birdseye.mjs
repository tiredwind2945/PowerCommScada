import {binarySignalPresentation,compactSignalLabel} from '../summary-presentation.mjs';
import {controlBuildingFloorName,locationDrawingFloor,locationFloorTitle} from '../location-floor-title.mjs';
import {compareIntegerBoundary,integerKind} from '../../alarms/model.mjs';
import {normalizePointName,recognizePointName} from '../../../shared/point-recognition/index.mjs';
import {rankIncidentAlarms} from './incident-workflow.mjs';

const areaDefinitions=[
 {id:'lighting',label:'站区照明',icon:'lighting',x:16.5,y:45,outline:'163,428 298,445 268,582 123,581',
  names:/^(?:(?:站区|道路|室外|户外|场地)照明|(?:东侧|西侧)场地照明)$/u},
 {id:'transformers',label:'主变区',icon:'power',x:49.5,y:46.5,outline:'545,362 977,362 982,585 947,615 506,615',
  names:/^(?:(?:#?\d+\s*号?\s*)?主变(?:压器)?(?:设备区|区|场)?|主变消防区)$/u},
 {id:'drainage',label:'排水设施',icon:'drop',x:30,y:69,outline:'372,624 505,625 529,748 421,786 337,759',
  names:/^(?:(?:室外|户外|站区|雨水|电缆沟)?(?:排水设施|排水区|排水泵房|集水井|集水坑)|(?:室外|户外)?电缆沟)$/u},
 {id:'perimeter',label:'周界安防',icon:'security',x:50,y:84,outline:'584,772 946,772 970,864 565,864',
  names:/^(?:出入口|(?:站区|变电站)?大门|站区出入口|门岗|电子围栏|围墙(?:周界)?|周界(?:安防|防区)?|[东西南北](?:侧)?(?:围墙|防区))$/u}
];
const outdoorNames=/^(?:室外|户外|站区室外|室外设备区|室外场地|站内道路)$/u;
const subsystemArea=new Map([['water','drainage'],['security','perimeter'],['lighting','lighting']]);
const namesMainTransformer=text=>/主\s*[变變]/u.test(text?.normalize('NFKC')||'');
const cn='一二三四五六七八九';
const buildingAsset='station-overview-control-building.webp';
const areaStatusTone={未接入:'unbound',异常:'warning',待同步:'pending',正常:'normal'};

function equipmentArea(device){
 if(device.locationContext?.source!=='directory')return '';
 const names=(device.locationContext.path||'').normalize('NFKC').split('/').map(name=>name.trim()).reverse();
 for(const name of names){
  const area=areaDefinitions.find(area=>area.names.test(name)&&(area.id!=='lighting'||device.module==='lighting'));
  if(area)return area.id;
 }
 if(names.some(name=>outdoorNames.test(name))){
  if(device.module==='lighting')return 'lighting';
  if(device.module==='water')return 'drainage';
 }
 return '';
}

const operatingRoles=new Set(['running','state','open','armed']);
const alarmRoles=new Set(['alarm','high','low','fault','tamper','timeout','communicationFault']);
const signalDescriptions=[
 [/(?:故障状态|设备故障|设备运行异常)$/u,'fault','设备故障','未报故障'],
 [/(?:通信|通讯)(?:中断|异常(?:报警)?)$/u,'fault','通信异常','未报通信异常'],
 [/(?:开灯状态)$/u,'operation','已开灯','已关灯'],
 [/(?:开门状态)$/u,'operation','门已开','门已关'],
 [/(?:运行状态)$/u,'operation','运行中','已停止'],
 [/(?:工作状态)$/u,'working','工作中','未工作'],
 [/(?:防拆报警)$/u,'alarm','防拆报警','未报警'],
 [/(?:入侵报警)$/u,'alarm','入侵报警','未报警'],
 [/(?:水浸报警)$/u,'alarm','水浸报警','未报警'],
 [/(?:报警|告警)(?:状态)?$/u,'alarm','报警','未报警'],
 [/(?:屏蔽)$/u,'mode','已屏蔽','未屏蔽']
];
const statusIcons={danger:'alarm',warning:'warning',unknown:'offline',running:'power',idle:'minus',normal:'check',signal:'signal'};
const measurementPriority={
 water:[/水位|液位/u,/电流/u,/流量|压力/u],
 environment:[/温度/u,/湿度/u,/浓度/u],
 monitoring:[/密度|铁芯|油温|局部放电|局放/u,/压力|电流|温度/u],
 lighting:[/电流/u,/电压|功率/u]
};
const numericValues=new Set(['float64','int64','uint64','decimal']);
const areaFeedback={
 light:{card:'light',role:'state',label:/(?:^|[_#·:\s])(?:照明(?:开关)?(?:状态|反馈)|开灯(?:状态|反馈))$/u},
 pump:{card:'pump',role:'running',label:/(?:^|[_#·:\s])(?:运行反馈|运行状态|启停状态|工作状态)$/u},
 intrusion:{card:'infrared',role:'alarm',profile:'intrusion',profileRole:'intrusion',label:/(?:^|[_#·:\s])入侵(?:报警|告警)$/u},
 door:{card:'door',role:'open',profile:'access',profileRole:'open',label:/(?:^|[_#·:\s])(?:门开启(?:状态|反馈)?|开门(?:状态|反馈))$/u}
};
const levelSignal=/(?:^|[_#·:\s])(?:(?:关联)?液位(?:值)?|水位(?:值)?)$/u;
const levelUnits=new Map([['m',1],['米',1],['cm',.01],['厘米',.01],['mm',.001],['毫米',.001]]);
const measurementValue=({value,valueKind})=>valueKind==='float64'?String(Number(Number(value).toPrecision(5))):value;

function keyMeasurements(device,rows){
 const priorities=measurementPriority[device.module]||[];
 return rows.filter(row=>row.current&&row.analog&&numericValues.has(row.valueKind)&&row.value!=null&&row.value!=='—').map(row=>{
  const label=compactSignalLabel(device.name,row.label);
  const rawUnit=(row.unit||'').replace(/^\s*单位\s*[:：]\s*/u,'').trim();
  const unit=['C','°C'].includes(rawUnit)?'℃':rawUnit;
  const index=priorities.findIndex(pattern=>pattern.test(label));
  const limits=(row.measurementLimits||[]).filter(limit=>integerKind(limit.kind)?row.valueKind==='int64':row.valueKind==='float64');
  const exceeded=limits.find(limit=>{
   let comparison;
   if(integerKind(limit.kind)){
    if(!/^[-]?\d+$/u.test(row.value))return false;
    comparison=compareIntegerBoundary(row.value,limit.threshold);
   }else{
    if(!Number.isFinite(Number(row.value)))return false;
    comparison=Number(row.value)-limit.threshold;
   }
   return limit.kind.endsWith('High')?comparison>=0:comparison<=0;
  });
  const limitText=exceeded?`${exceeded.kind.endsWith('High')?'上限':'下限'} ${exceeded.threshold}${unit?' '+unit:''}`:'';
  const upper=limits.reduce((lowest,limit)=>limit.kind.endsWith('High')?Math.min(lowest,limit.threshold):lowest,Infinity);
  return {label,value:row.value,valueKind:row.valueKind,pointId:row.pointId,pointName:row.pointName,
   unit,priority:index<0?priorities.length:index,limitText,upper:Number.isFinite(upper)?upper:null};
 }).sort((a,b)=>Number(!!b.limitText)-Number(!!a.limitText)||a.priority-b.priority).slice(0,2);
}

function signalMatches(device,row,pattern){
 return [row.label,row.pointName].some(label=>pattern.test(normalizePointName(compactSignalLabel(device.name,label))));
}

function feedbackState(device,{card,role,profile,profileRole,label}){
 const typed=device.card?.type;
 const specialized=device.specialized;
 if(profile&&specialized?.profileId===profile){
  const signal=specialized.roles.find(item=>item.id===profileRole);
  return {key:signal?.pointId||device.id,pointId:signal?.pointId,active:signal?.current?signal.active:null};
 }
 if(typed?.id===card){
  const signal=typed.roles.find(item=>item.id===role);
  return {key:signal?.pointId||device.id,pointId:signal?.pointId,active:signal?.current?device.card.sample.values[role]:null};
 }
 if(specialized||(typed&&typed.id!=='generic'))return null;
 if(card==='pump'&&recognizePointName({name:device.name}).device.id!=='pump')return null;
 const rows=(device.readings||[]).filter(row=>row.pointId&&(row.valueKind==='singlePoint'||row.allowedPointTypes?.includes('single_point'))&&signalMatches(device,row,label));
 const points=new Map(rows.map(row=>[row.pointId,row]));
 if(!points.size)return null;
 if(points.size>1)return {key:device.id,active:null};
 const row=points.values().next().value;
 const active=row.current&&row.valueKind==='singlePoint'?(row.typedValue?.value??(row.value==='true'?true:row.value==='false'?false:null)):null;
 return {key:row.pointId,pointId:row.pointId,active};
}

function areaFeedbackStates(devices,feedback){
 const states=new Map();
 for(const device of devices){
  const state=feedbackState(device,feedback);
  if(!state)continue;
  const active=typeof state.active==='boolean'?state.active:null;
  states.set(state.key,states.has(state.key)&&states.get(state.key)!==active?null:active);
 }
 return [...states.values()];
}

function countMetric(label,unit,states,active=true){
 const pending=states.filter(value=>value===null).length;
 const count=states.filter(value=>value===active).length;
 return {label,unit,value:count>0||states.length>0&&pending===0?count:null,
  detail:pending?`${pending} ${unit}待同步`:states.length?'':'暂无反馈'};
}

function levelRows(device){
 const levelRole=({level:'level',levelMm:'level',pump:'associatedLevel'})[device.card?.type?.id];
 const pointId=levelRole&&device.card.type.roles.find(role=>role.id===levelRole)?.pointId;
 return (device.readings||[]).filter(row=>pointId?row.pointId===pointId:signalMatches(device,row,levelSignal));
}

function levelMetric(devices){
 const readings=new Map();
 for(const device of devices){
  for(const reading of keyMeasurements(device,levelRows(device))){
   const key=reading.pointId||device.id;
   if(!readings.has(key))readings.set(key,{...reading,name:device.displayName||device.name});
  }
 }
 const levels=[...readings.values()];
 if(!levels.length)return {label:'液位',value:null,unit:'',detail:'暂无有效读数'};
 const height=reading=>Number(reading.value)*levelUnits.get(reading.unit);
 const canCompare=levels.length>1&&levels.every(reading=>Math.abs(Number(reading.value))<=Number.MAX_SAFE_INTEGER&&Number.isFinite(height(reading)));
 const reading=canCompare?levels.reduce((highest,level)=>height(level)>height(highest)?level:highest):levels[0];
 return {label:canCompare?'最高液位':'液位',unit:reading.unit,value:measurementValue(reading),detail:reading.limitText,
  hint:[reading.name,reading.label,`${reading.value} ${reading.unit}`.trim()].filter(Boolean).join(' · '),abnormal:!!reading.limitText};
}

export function stationBirdseyeRealtimePoints(model){
 const areas=new Map((model?.areas||[]).map(area=>[area.id,area.members]));
 const members=id=>areas.get(id)||[];
 const transformers=members('transformers').filter(device=>device.module==='monitoring');
 const water=members('drainage').filter(device=>device.module==='water');
 const security=members('perimeter').filter(device=>device.module==='security');
 return [
  ...transformers.flatMap(device=>(device.readings||[]).filter(row=>row.analog).map(row=>row.pointId)),
  ...water.flatMap(device=>[feedbackState(device,areaFeedback.pump)?.pointId,...levelRows(device).map(row=>row.pointId)]),
  ...security.flatMap(device=>[feedbackState(device,areaFeedback.intrusion)?.pointId,feedbackState(device,areaFeedback.door)?.pointId]),
  ...members('lighting').map(device=>feedbackState(device,areaFeedback.light)?.pointId),
 ].filter(Boolean);
}

function stationAreaMetrics(id,members){
 if(!members.length)return [];
 if(id==='lighting'){
  const states=areaFeedbackStates(members,areaFeedback.light);
  return [countMetric('已开启','路',states),{...countMetric('已关闭','路',states,false),detail:''}];
 }
 if(id==='drainage'){
  const water=members.filter(device=>device.module==='water');
  return [levelMetric(water),countMetric('水泵运行','台',areaFeedbackStates(water,areaFeedback.pump))];
 }
 if(id==='perimeter'){
  const security=members.filter(device=>device.module==='security');
  const intrusion=countMetric('入侵触发','台',areaFeedbackStates(security,areaFeedback.intrusion));
  return [{...intrusion,abnormal:intrusion.value>0},countMetric('门开启','扇',areaFeedbackStates(security,areaFeedback.door))];
 }
 return [];
}

function transformerNumber(device){
 const path=device.locationContext?.source==='directory'?device.locationContext.path:'';
 const number=/(?:#\s*([1-9]\d?)|(?<!\d)([1-9]\d?)\s*[#号]|([一二三四五六七八九])号)\s*主\s*[变變]|主\s*[变變](?:压器)?\s*#\s*([1-9]\d?)(?!\d)/gu;
 const names=[device.name,path].filter(Boolean).join(' ').normalize('NFKC');
 const ids=new Set([...names.matchAll(number)].map(([,prefix,before,chinese,after])=>Number(prefix||before||after||cn.indexOf(chinese)+1)));
 return ids.size===1?[...ids][0]:null;
}

function transformerReadout({members,deviceStates}){
 const primary=/铁芯(?:夹件|接地)?电流|夹件电流|(?:顶层)?油温|局部放电|局放/u;
 const genericLabel=/^(?:量测(?:值)?|测量(?:值)?|测值|实测值|当前值|实时值|遥测(?:值)?|模拟量|数值|)$/u;
 const candidates=members.filter(device=>device.module==='monitoring').flatMap(device=>{
  const number=transformerNumber(device);
  return deviceStates.get(device.id).measurements.map(reading=>{
   const pointLabel=compactSignalLabel(device.name,reading.pointName);
   const sourceLabel=genericLabel.test(reading.label)?(genericLabel.test(pointLabel)?device.name||'量测值':pointLabel):reading.label;
   const metric=sourceLabel.match(primary)?.[0]||reading.pointName?.match(primary)?.[0];
   return {...reading,label:metric||sourceLabel,number,deviceId:device.id,primary:!!metric};
  });
 }).sort((a,b)=>Number(!!b.limitText)-Number(!!a.limitText)||Number(b.primary)-Number(a.primary)
  ||(a.number??100)-(b.number??100)||a.priority-b.priority);
 const first=candidates[0];
 if(!first)return null;
 const readings=new Map();
 for(const reading of candidates){
  if(first.number===null?reading.deviceId!==first.deviceId:reading.number!==first.number)continue;
  const key=reading.pointId||reading.label;
  if(!readings.has(key))readings.set(key,reading);
  if(readings.size===2)break;
 }
 return {label:first.number===null?'主变区量测':`${first.number}# 主变`,readings:[...readings.values()]};
}

function deviceState(device,activeAlarm){
 const rows=device.readings||[],card=device.card;
 const mapped=device.specialized?device.specialized.roles.map(role=>({...role,current:role.current&&role.isBoolean,
  type:'singlePoint',value:role.active})):card?.type?.id!=='generic'
  ?(card?.type.roles||[]).map(role=>({...role,value:card.sample.values[role.id]})):[];
 const mappedPoints=new Set(mapped.filter(role=>role.pointId).map(role=>role.pointId));
 const signals=mapped.filter(role=>role.type==='singlePoint'&&role.current&&typeof role.value==='boolean').map(role=>({
  kind:alarmRoles.has(role.id)?'alarm':operatingRoles.has(role.id)?'operation':'mode',
  active:role.value,text:(role.value?role.on:role.off)||'状态有效'
 }));
 for(const row of rows){
  if(!row.current||row.valueKind!=='singlePoint'||mappedPoints.has(row.pointId))continue;
  const label=compactSignalLabel(device.name,row.label).normalize('NFKC').trim();
  const active=row.typedValue?.value??(row.value==='true'?true:row.value==='false'?false:null);
  if(typeof active!=='boolean')continue;
  const existing=binarySignalPresentation(row,label);
  const description=signalDescriptions.find(([pattern])=>pattern.test(label));
  if(existing)signals.push({kind:existing.role,active,text:existing.text});
  else if(description)signals.push({kind:description[1],active,text:description[active?2:3]});
  else signals.push({kind:'signal',active,text:active?'已置位':'未置位',label});
 }
 const measurements=keyMeasurements(device,rows);
 const event=signals.find(signal=>signal.active&&['fault','alarm'].includes(signal.kind));
 const signal=['operation','working','alarm','fault','mode','signal'].map(kind=>signals.find(item=>item.kind===kind)).find(Boolean);
 const known=!!signal||measurements.length>0;
 const partial=device.status==='offline'&&known;
 const readout=label=>signals.find(item=>item.kind!=='signal'&&item.text!==label)?.text||'';
 if(device.status==='danger'||device.status==='warning'||activeAlarm||event){
  const tone=device.status==='danger'?'danger':'warning';
  const label=event?.text||(device.status==='danger'||device.status==='warning'?device.statusLabel:'活动告警');
  return {tone,label,detail:readout(label),measurements,partial};
 }
 if(signal){
  const {kind,active,text,label}=signal;
  const tone=['operation','working'].includes(kind)?active?'running':'idle':['signal','mode'].includes(kind)?'signal':'normal';
  return {tone,label:text,detail:readout(text),measurements,signalLabel:label,partial};
 }
 return {tone:device.status==='offline'&&!known?'unknown':'normal',
  label:partial?'量测有效':device.statusLabel||'数据未知',measurements,partial};
}

export function stationBirdseyeModel(drawings,devices,alarms,{allowProjectReferences,alarmReady}){
 const activeAlarms=alarms.filter(alarm=>alarm.state==='active'&&['danger','warning'].includes(alarm.severity));
 const active=new Set(activeAlarms.map(alarm=>alarm.device));
 const deviceStates=new Map(devices.map(device=>[device.id,deviceState(device,active.has(device.id)||device.activeAlarm===true)]));
 const abnormal=device=>['danger','warning'].includes(deviceStates.get(device.id).tone);
 const outdoorByDevice=new Map(devices.map(device=>[device.id,equipmentArea(device)]));
 const subsystemAreaByDevice=new Map(devices.map(device=>[device.id,subsystemArea.get(device.module)]));
 const transformerDevices=new Set(devices.filter(device=>namesMainTransformer(device.name)
  ||device.locationContext?.source==='directory'&&namesMainTransformer(device.locationContext.path)
  ||device.specialized?.related?.some(related=>namesMainTransformer(related.name))).map(device=>device.id));
 const areas=areaDefinitions.map(area=>{
  const members=devices.filter(device=>outdoorByDevice.get(device.id)===area.id
   ||subsystemAreaByDevice.get(device.id)===area.id
   ||area.id==='transformers'&&transformerDevices.has(device.id));
  const subsystemOnly=new Set(members.filter(device=>outdoorByDevice.get(device.id)!==area.id).map(device=>device.id));
  const abnormalCount=members.filter(abnormal).length,unknown=members.filter(device=>device.status==='offline').length;
  const mappedAbnormal=members.some(device=>!subsystemOnly.has(device.id)&&abnormal(device));
  const summaryLabel=area.id==='transformers'?'按主变关联汇总':'按业务汇总';
  return {...area,members,deviceStates,subsystemOnly,summaryLabel,abnormalCount,mappedAbnormal,unknown,metrics:stationAreaMetrics(area.id,members),status:!members.length?'未接入':
   abnormalCount?'异常':!alarmReady||unknown?'待同步':'正常'};
 });
 const floorMap=new Map(),unclassified=[];
 for(const drawing of drawings){
  const floor=drawing.projectReference&&!allowProjectReferences?null:locationDrawingFloor(drawing.label);
  if(!floor){unclassified.push(drawing);continue;}
  if(!floorMap.has(floor.label))floorMap.set(floor.label,{...floor,drawings:[],abnormal:false});
  floorMap.get(floor.label).drawings.push(drawing);
 }
 const floors=[...floorMap.values()].sort((a,b)=>(a.level??Infinity)-(b.level??Infinity));
 const abnormalIds=new Set(devices.filter(abnormal).map(device=>device.id));
 for(const floor of floors)floor.abnormal=floor.drawings.some(drawing=>drawing.equipmentIds?.some(id=>abnormalIds.has(id)));
 const levelCount=Math.max(0,...floors.map(floor=>floor.level??0));
 function alarmDestination(equipmentId){
  const area=outdoorByDevice.get(equipmentId);
  if(area)return {area};
  const matches=drawings.filter(drawing=>!drawing.disabled&&drawing.equipmentIds?.includes(equipmentId));
  if(matches.length===1)return {scope:matches[0].id};
  const fallback=subsystemAreaByDevice.get(equipmentId)||(transformerDevices.has(equipmentId)?'transformers':'');
  return fallback?{area:fallback}:null;
 }
 const transformer=transformerReadout(areas.find(area=>area.id==='transformers'));
 let buildingFocus=null;
 if(alarmReady&&floors.length){
  const floorByDrawing=new Map(floors.flatMap(floor=>floor.drawings.map(drawing=>[drawing.id,floor.label])));
  for(const alarm of rankIncidentAlarms(activeAlarms)){
   if(alarm.equipmentIds?.length>1)continue;
   const floor=floorByDrawing.get(alarmDestination(alarm.device)?.scope);
   const device=floor&&devices.find(device=>device.id===alarm.device);
   if(!device)continue;
   buildingFocus={alarm,floor,name:device.displayName||device.name};
   break;
  }
 }
 return {areas,floors,unclassified,levelCount,alarmDestination,abnormalIds,transformer,buildingFocus};
}

function floorKeys(floor){
 const enabled=floor.drawings.filter(drawing=>!drawing.disabled);
 if(enabled.length===1)return {scope:enabled[0].id};
 return {picker:floor.label,disabled:enabled.length===0};
}

export function renderBirdseyeTools({floors,unclassified},esc,selectedScope='station',showOtherDrawings=false){
 if(!floors.length&&!(showOtherDrawings&&unclassified.length))return '';
 const floorsByDrawing=new Map(floors.flatMap(floor=>floor.drawings.map(drawing=>[drawing.id,floor])));
 const drawingTitle=drawing=>locationFloorTitle(drawing.label,floorsByDrawing.get(drawing.id));
 const option=drawing=>`<button type="button" data-overview-scope="${esc(drawing.id)}" aria-pressed="${drawing.id===selectedScope}" ${drawing.disabled?'disabled':''} title="${esc(drawingTitle(drawing))}">${esc(drawing.label)}</button>`;
 const picker=(label,drawings,key,abnormal=false,hint=label)=>{
  const selected=drawings.find(drawing=>drawing.id===selectedScope);
  return `<details class="station-drawing-picker birdseye-picker ${abnormal?'warning':''}" data-dom-key="birdseye-picker:${esc(key)}" data-birdseye-picker="${esc(key)}"><summary${selected?' aria-current="true"':''} title="${esc(selected?drawingTitle(selected):hint)}"><span>${esc(label)}</span></summary><div class="station-drawing-options" role="group" aria-label="${esc(label)}">${drawings.map(option).join('')}</div></details>`;
 };
 const shortcuts=floors.length>4?picker('选择楼层',floors.flatMap(floor=>floor.drawings),'all',floors.some(floor=>floor.abnormal),'控制楼楼层图'):floors.map(floor=>{
  const target=floorKeys(floor);
  const floorName=controlBuildingFloorName(floor.level);
  if(target.picker&&!target.disabled)return picker(floor.label,floor.drawings,floor.label,floor.abnormal,floorName);
  const title=target.disabled?`${floorName} · 图纸超过总览预算`:drawingTitle(floor.drawings.find(drawing=>drawing.id===target.scope));
  return `<button type="button" class="birdseye-floor-tab ${floor.abnormal?'warning':''}" aria-pressed="${target.scope===selectedScope}" ${target.disabled?'disabled':`data-overview-scope="${esc(target.scope)}"`} title="${esc(title)}">${esc(floor.label)}</button>`;
 }).join('');
 return `<div class="birdseye-tools location-floor-tabs" role="group" aria-label="控制楼楼层"><span class="location-floor-label" aria-hidden="true">楼层图</span>${shortcuts}${unclassified.length?picker('其他图纸',unclassified,'other'):''}</div>`;
}

function buildingFaces(levelCount,roofFloor,asset){
 if(!levelCount)return {layers:'',faces:[],roofPoints:'988,550 1374,550 1408,664 997,664',roofTarget:roofFloor};
 const groundTop=levelCount===1?664:680,bottom=747;
 const rowHeight=levelCount===3?49:Math.min(51,(groundTop-425)/Math.max(1,levelCount-1));
 const roofBottom=levelCount===3?582:groundTop-(levelCount-1)*rowHeight;
 const roofTop=levelCount===1?550:roofBottom-97;
 const faces=Array.from({length:levelCount},(_,index)=>({level:index+1,
  top:groundTop-index*rowHeight,bottom:index===0?bottom:groundTop-(index-1)*rowHeight}));
 if(levelCount===3){faces[1].top=633;faces[2].bottom=633;}
 const layers=levelCount===1||levelCount===3?'':`<defs><image id="birdseye-building-photo" href="${asset(buildingAsset)}" width="1536" height="1024"/><clipPath id="birdseye-roof-crop"><polygon points="985,485 1362,485 1400,581 997,581"/></clipPath></defs>${
  faces.map(({level,top,bottom})=>`<svg x="995" y="${top}" width="411" height="${bottom-top}" viewBox="${level===1?'995 680 405 67':'997 633 398 47'}" preserveAspectRatio="none"><use href="#birdseye-building-photo"/></svg>`).join('')
 }<svg x="985" y="${roofTop}" width="420" height="97" viewBox="985 485 415 96" preserveAspectRatio="none"><use href="#birdseye-building-photo" clip-path="url(#birdseye-roof-crop)"/></svg>`;
 const roofPoints=levelCount===1?'988,550 1374,550 1408,664 997,664':`985,${roofTop} 1364,${roofTop} 1406,${roofBottom} 997,${roofBottom}`;
 return {layers,faces,roofPoints,roofTarget:roofFloor||null};
}

function renderTransformerReadout(transformer,selectedArea,{esc,icon}){
 if(!transformer)return '';
 const readings=transformer.readings.map(({label,value,valueKind,unit,upper,limitText})=>{
  const numeric=Number(value);
  const display=measurementValue({value,valueKind});
  const suffix=unit?' '+unit:'';
  const limit=limitText||(upper===null?'':`上限 ${upper}${suffix}`);
  const percent=upper>0&&Number.isFinite(numeric)&&numeric>=0&&!limitText.startsWith('下限')?Math.min(100,numeric/upper*100):null;
  return `<span class="birdseye-card-reading${limitText?' is-limit':''}" title="${esc(`${label} ${value}${suffix}${limit?' · '+limit:''}`)}">
    <span>${esc(label)}</span><b>${esc(display)}${unit?` <small>${esc(unit)}</small>`:''}</b>${limit?`<small>${esc(limit)}</small>`:''}
    ${percent===null?'':`<span class="birdseye-transformer-meter" aria-hidden="true"><i style="width:${percent}%"></i></span>`}
   </span>`;
 }).join('');
 return `<button type="button" class="birdseye-transformer-card" data-dom-key="birdseye-transformer-readout" data-birdseye-area="transformers" aria-pressed="${selectedArea==='transformers'}">
   <span class="birdseye-transformer-heading"><span class="birdseye-card-icon" aria-hidden="true">${icon('chart')}</span><strong>${esc(transformer.label)}</strong><small>在线监测</small></span>
   <span class="birdseye-card-readings">${readings}</span>
   <span class="birdseye-transformer-link">查看设备 <span aria-hidden="true">${icon('arrow')}</span></span>
  </button>`;
}

function renderAreaCard(area,selectedArea,aboveTransformer,{esc,icon}){
 const count=area.members.length;
 const status=area.abnormalCount?`${area.abnormalCount} 台异常`:area.status;
 const metrics=area.metrics||[];
 const position=aboveTransformer||metrics.length?'':`style="left:${area.x}%;top:${area.y}%"`;
 const hint=area.subsystemOnly.size?`title="${area.subsystemOnly.size} 台设备${esc(area.summaryLabel)}"`:'';
 const iconHTML=`<span class="birdseye-card-icon" aria-hidden="true">${icon(area.icon)}</span>`;
 const title=`<strong>${esc(area.label)}</strong>`;
 const body=metrics.length?`
  <span class="birdseye-area-heading">${iconHTML}${title}${area.abnormalCount?`<small>${esc(status)}</small>`:''}</span>
  <span class="birdseye-card-readings">${metrics.map(metric=>`<span class="birdseye-card-reading${metric.value===null?' is-pending':''}${metric.abnormal?' is-limit':''}" ${metric.hint?`title="${esc(metric.hint)}"`:''}>
   <span>${esc(metric.label)}</span><b>${esc(metric.value??'—')}${metric.value!==null&&metric.unit?` <small>${esc(metric.unit)}</small>`:''}</b>
   ${metric.detail?`<small>${esc(metric.detail)}</small>`:''}
  </span>`).join('')}</span>`: `${iconHTML}<span class="birdseye-card-copy">${title}<span class="birdseye-area-meta">
   ${count?`<span>${count} 台</span>`:''}<span class="birdseye-area-status">${esc(status)}</span>
  </span></span>`;
 return `<button type="button" class="birdseye-area is-${areaStatusTone[area.status]}${metrics.length?' is-metrics':''}" ${position} data-birdseye-area="${area.id}" aria-pressed="${selectedArea===area.id}" ${hint}>${body}</button>`;
}

function renderBuildingFocus(focus,{esc,icon}){
 if(!focus)return '';
 const {alarm,floor,name}=focus;
 const description=`${alarm.title} · ${name}`;
 const location=`${floor} · ${description}`;
 return `<button type="button" class="birdseye-building-focus is-${alarm.severity}" data-dom-key="birdseye-building-focus" data-birdseye-alarm="${esc(alarm.id)}" title="${esc(location)}" aria-label="${esc('定位控制楼告警 '+location)}">
   <span class="birdseye-card-icon" aria-hidden="true">${icon('alarm')}</span>
   <span class="birdseye-card-copy"><strong>当前关注 <small>${esc(floor)}</small></strong><span class="birdseye-focus-description">${esc(description)}</span></span>
   <span class="birdseye-focus-link">定位 <span aria-hidden="true">${icon('arrow')}</span></span>
  </button>`;
}

export function renderStationBirdseye(model,selectedArea,{asset,esc,icon=()=>''}){
 const {levelCount,floors,areas,transformer,buildingFocus}=model;
 const roof=floors.find(floor=>floor.level===null);
 const {layers,faces,roofPoints,roofTarget}=buildingFaces(levelCount,roof,asset);
 const byLevel=new Map(floors.filter(floor=>floor.level>0).map(floor=>[floor.level,floor]));
 const floorShape=(floor,points,position=null)=>{
  if(!floor)return '';
  const target=floorKeys(floor);
  if(target.disabled)return '';
  const action=target.scope?`data-overview-scope="${esc(target.scope)}"`:`data-birdseye-floor="${esc(floor.label)}"`;
  return `<g class="birdseye-floor ${floor.abnormal?'warning':''}" ${action}><title>${esc(floor.label)}平面图</title><polygon points="${points}" class="birdseye-floor-hit"/>${position===null?'':`<g class="birdseye-floor-label"><rect x="918" y="${position-17}" width="59" height="34" rx="8"/><path d="M977,${position}H997"/><text x="947" y="${position}" text-anchor="middle" dominant-baseline="central">${esc(floor.label)}</text></g>`}</g>`;
 };
 const floorShapes=faces.map(face=>floorShape(byLevel.get(face.level),`997,${face.top} 1398,${face.top} 1398,${face.bottom} 997,${face.bottom}`,
  face.bottom-face.top>=36?(face.top+face.bottom)/2:null)).join('');
 const roofShape=roofPoints?floorShape(roofTarget||byLevel.get(levelCount),roofPoints):'';
 const basements=floors.filter(floor=>floor.level<0).reverse();
 const basementButtons=basements.map(floor=>{
  const target=floorKeys(floor),label=`地下 ${-floor.level} 层`;
  const action=target.disabled?'disabled':target.scope?`data-overview-scope="${esc(target.scope)}"`:`data-birdseye-floor="${esc(floor.label)}"`;
  return `<button type="button" class="birdseye-basement-button ${floor.abnormal?'warning':''}" ${action} aria-label="${label} ${floor.label}，${target.disabled?'图纸超过总览预算':'查看平面图'}">${basements.length===1?label+' · ':''}${floor.label}</button>`;
 }).join('');
 const transformerCard=renderTransformerReadout(transformer,selectedArea,{esc,icon});
 const areaButtons=areas.map(area=>{
  const nextToTransformer=!!transformerCard&&area.id==='lighting';
  const aboveCard=nextToTransformer&&!area.metrics?.length;
  const button=renderAreaCard(area,selectedArea,aboveCard,{esc,icon});
  if(!nextToTransformer)return button;
  return `${aboveCard?'':button}<div class="birdseye-transformer-callout">${aboveCard?button:''}${transformerCard}</div>`;
 }).join('');
 return `<div class="birdseye-scene"><div class="birdseye-stage" aria-label="站区鸟瞰示意，设备实际位置见工程底图">
   <img class="station-scene-bg" src="${asset(levelCount===3?buildingAsset:'station-overview-tech.png')}" alt="变电站站区鸟瞰示意图">
   <svg class="birdseye-graphics" viewBox="0 0 1536 1024" aria-hidden="true">${layers}${areas.map(area=>
    `<polygon class="birdseye-area-hit ${area.mappedAbnormal?'warning':''} ${selectedArea===area.id&&area.members.length>area.subsystemOnly.size?'active':''}" points="${area.outline}" data-birdseye-area="${area.id}"/>`).join('')}${floorShapes}${roofShape}</svg>
   ${basementButtons?`<div class="birdseye-basements" role="group" aria-label="控制楼地下楼层">${basementButtons}</div>`:''}
   ${areaButtons}
   ${renderBuildingFocus(buildingFocus,{esc,icon})}
 </div></div>`;
}

export function renderBirdseyeArea(area,focusId,abnormalIds,{esc,deviceName,icon=()=>'',filter='all'}){
 if(!area)return '';
 const members=area.members.filter(device=>filter==='abnormal'?abnormalIds.has(device.id):filter==='unknown'?device.status==='offline':true)
  .sort((a,b)=>Number(b.id===focusId)-Number(a.id===focusId)||Number(abnormalIds.has(b.id))-Number(abnormalIds.has(a.id)));
 const rows=members.map(device=>{
  const {tone,label,detail,measurements,signalLabel,partial}=area.deviceStates.get(device.id);
  const name=deviceName(device),stateHint=[signalLabel,partial?'部分数据待同步':''].filter(Boolean).join(' · ');
  const measurementText=measurements.map(({label,value,unit,limitText})=>`${label} ${value}${unit?' '+unit:''}${limitText?'（'+limitText+'）':''}`).join(' · ');
  const values=measurements.map(({label,value,unit,limitText})=>
   `<span class="birdseye-measurement"><span>${esc(label)}</span><b${limitText?' class="is-limit"':''}>${esc(value)}${unit?' '+esc(unit):''}</b></span>`).join('');
  const secondary=values||esc(detail||'');
  return `<button type="button" class="birdseye-device ${focusId===device.id?'active':''}" data-device="${esc(device.id)}"><span class="birdseye-device-copy"><strong title="${esc(name)}">${esc(name)}</strong>${secondary?`<small class="${values?'birdseye-measurements':''}" title="${esc(measurementText||detail)}">${secondary}</small>`:''}</span><span class="birdseye-device-state is-${tone}" ${stateHint?`title="${esc(stateHint)}"`:''}>${icon(statusIcons[tone])}<span>${esc(label)}</span></span></button>`;
 }).join('');
 const filters=area.members.length?`<div class="birdseye-device-filters" role="group" aria-label="筛选区域设备">${[
  ['all','全部',area.members.length],['abnormal','异常',area.abnormalCount],['unknown','待同步',area.unknown]
 ].map(([id,label,count])=>`<button type="button" data-birdseye-filter="${id}" aria-pressed="${id===filter}">${label} ${count}</button>`).join('')}</div>`:'';
 const empty=filter==='abnormal'?'当前没有异常设备':filter==='unknown'?'当前没有待同步设备':'暂无设备';
 return `<section class="panel birdseye-area-detail" aria-label="${esc(area.label)}设备"><div class="aux-home-panel-heading"><h2>${esc(area.label)}</h2><button type="button" class="link-button" data-birdseye-back>返回概况</button></div>${filters}<div class="birdseye-area-members">${rows||`<p role="status">${empty}</p>`}</div></section>`;
}
