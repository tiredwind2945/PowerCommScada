import {binarySignalPresentation,compactSignalLabel} from '../summary-presentation.mjs';

const areaDefinitions=[
 {id:'lighting',label:'站区照明',x:16.5,y:45,outline:'163,428 298,445 268,582 123,581',
  names:/^(?:(?:站区|道路|室外|户外|场地)照明|(?:东侧|西侧)场地照明)$/u},
 {id:'transformers',label:'主变区',x:49.5,y:46.5,outline:'545,362 977,362 982,585 947,615 506,615',
  names:/^(?:(?:#?\d+\s*号?\s*)?主变(?:压器)?(?:设备区|区|场)?|主变消防区)$/u},
 {id:'drainage',label:'排水设施',x:30,y:69,outline:'372,624 505,625 529,748 421,786 337,759',
  names:/^(?:(?:室外|户外|站区|雨水|电缆沟)?(?:排水设施|排水区|排水泵房|集水井|集水坑)|(?:室外|户外)?电缆沟)$/u},
 {id:'perimeter',label:'周界安防',x:50,y:84,outline:'584,772 946,772 970,864 565,864',
  names:/^(?:出入口|(?:站区|变电站)?大门|站区出入口|门岗|电子围栏|围墙(?:周界)?|周界(?:安防|防区)?|[东西南北](?:侧)?(?:围墙|防区))$/u}
];
const outdoorNames=/^(?:室外|户外|站区室外|室外设备区|室外场地|站内道路)$/u;
const subsystemArea=new Map([['water','drainage'],['security','perimeter'],['lighting','lighting']]);
const namesMainTransformer=text=>/主\s*[变變]/u.test(text?.normalize('NFKC')||'');
const cn='一二三四五六七八九';
const buildingAsset='station-overview-control-building.webp';

function drawingFloor(drawing){
 const label=drawing.label.normalize('NFKC').trim().replace(/^(?:控制楼|主控通信楼|主控楼)\s*/u,'');
 const match=label.match(/^(B\s*[1-9]\d?|(?:地下|负)\s*(?:[1-9]\d?|[一二三四五六七八九十]{1,3})\s*[F层楼]?|[-−]\s*[1-9]\d?\s*[F层楼]?|[1-9]\d?\s*[F层楼]|[一二三四五六七八九十]{1,3}[层楼]|屋面|屋顶)(?=$|[\s·:（(—-]|平面|布置|分布|设备|照明|消防)/iu);
 if(!match)return null;
 const name=match[1].replace(/\s/gu,'').toUpperCase();
 if(name==='屋面'||name==='屋顶')return {label:'屋面',level:null};
 const prefix=/^(?:地下|负|B|[-−])/u;
 const underground=prefix.test(name);
 const raw=name.replace(prefix,'').replace(/[F层楼]$/u,''),[tens,ones]=raw.split('十');
 const level=/^\d+$/u.test(raw)?Number(raw):ones===undefined?cn.indexOf(raw)+1:
  (tens?cn.indexOf(tens)+1:1)*10+(ones?cn.indexOf(ones)+1:0);
 return level>0?underground?{label:'B'+level,level:-level}:{label:level+'F',level}:null;
}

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
 const measurements=rows.filter(row=>row.current&&row.analog&&row.valueKind!=='singlePoint'
  &&row.value!=null&&row.value!==''&&row.value!=='—').slice(0,2).map(row=>{
  const unit=['C','°C'].includes(row.unit)?'℃':row.unit;
  return `${compactSignalLabel(device.name,row.label)} ${row.value}${unit?' '+unit:''}`;
 });
 const event=signals.find(signal=>signal.active&&['fault','alarm'].includes(signal.kind));
 const signal=['operation','working','alarm','fault','mode','signal'].map(kind=>signals.find(item=>item.kind===kind)).find(Boolean);
 const known=!!signal||measurements.length>0;
 const partial=device.status==='offline'&&known;
 const readout=label=>measurements.join(' · ')||signals.find(item=>item.kind!=='signal'&&item.text!==label)?.text||'';
 if(device.status==='danger'||device.status==='warning'||activeAlarm||event){
  const tone=device.status==='danger'?'danger':'warning';
  const label=event?.text||(device.status==='danger'||device.status==='warning'?device.statusLabel:'活动告警');
  return {tone,label,detail:readout(label),partial};
 }
 if(signal){
  const {kind,active,text,label}=signal;
  const tone=['operation','working'].includes(kind)?active?'running':'idle':['signal','mode'].includes(kind)?'signal':'normal';
  return {tone,label:text,detail:readout(text),signalLabel:label,partial};
 }
 return {tone:device.status==='offline'&&!known?'unknown':'normal',
  label:partial?'量测有效':device.statusLabel||'数据未知',detail:measurements.join(' · '),partial};
}

export function stationBirdseyeModel(drawings,devices,alarms,{allowProjectReferences,alarmReady}){
 const active=new Set(alarms.filter(alarm=>alarm.state==='active'&&['danger','warning'].includes(alarm.severity)).map(alarm=>alarm.device));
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
  return {...area,members,deviceStates,subsystemOnly,summaryLabel,abnormalCount,mappedAbnormal,unknown,status:!members.length?'未接入':
   abnormalCount?'异常':!alarmReady||unknown?'待同步':'正常'};
 });
 const floorMap=new Map(),unclassified=[];
 for(const drawing of drawings){
  const floor=drawing.projectReference&&!allowProjectReferences?null:drawingFloor(drawing);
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
 return {areas,floors,unclassified,levelCount,alarmDestination,abnormalIds};
}

function floorKeys(floor){
 const enabled=floor.drawings.filter(drawing=>!drawing.disabled);
 if(enabled.length===1)return {scope:enabled[0].id};
 return {picker:floor.label,disabled:enabled.length===0};
}

export function renderBirdseyeTools({floors,unclassified},esc){
 if(!floors.length)return '';
 const option=drawing=>`<button type="button" data-overview-scope="${esc(drawing.id)}" ${drawing.disabled?'disabled':''} title="${esc(drawing.label)}">${esc(drawing.label)}</button>`;
 const picker=(label,drawings,key,abnormal=false)=>`<details class="station-drawing-picker birdseye-picker ${abnormal?'warning':''}" data-dom-key="birdseye-picker:${esc(key)}" data-birdseye-picker="${esc(key)}"><summary><span>${esc(label)}</span></summary><div class="station-drawing-options" role="group" aria-label="${esc(label)}">${drawings.map(option).join('')}</div></details>`;
 const shortcuts=floors.length>4?picker('楼层图',floors.flatMap(floor=>floor.drawings),'all',floors.some(floor=>floor.abnormal)):floors.map(floor=>{
  const target=floorKeys(floor);
  if(target.picker&&!target.disabled)return picker(floor.label,floor.drawings,floor.label,floor.abnormal);
  return `<button type="button" class="button birdseye-floor-tab ${floor.abnormal?'warning':''}" ${target.disabled?'disabled':`data-overview-scope="${esc(target.scope)}"`} title="${esc(target.disabled?floor.label+' · 图纸超过总览预算':floor.drawings[0].label)}">${esc(floor.label)}</button>`;
 }).join('');
 return `<div class="birdseye-tools" aria-label="控制楼楼层"><strong>控制楼</strong>${shortcuts}${unclassified.length?picker('其他图纸',unclassified,'other'):''}</div>`;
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

export function renderStationBirdseye(model,selectedArea,{asset,esc}){
 const {levelCount,floors,areas}=model;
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
 return `<div class="birdseye-scene"><div class="birdseye-stage" aria-label="站区鸟瞰示意，设备实际位置见工程底图">
   <img class="station-scene-bg" src="${asset(levelCount===3?buildingAsset:'station-overview-tech.png')}" alt="变电站站区鸟瞰示意图">
   <svg class="birdseye-graphics" viewBox="0 0 1536 1024" aria-hidden="true">${layers}${areas.map(area=>
    `<polygon class="birdseye-area-hit ${area.mappedAbnormal?'warning':''} ${selectedArea===area.id&&area.members.length>area.subsystemOnly.size?'active':''}" points="${area.outline}" data-birdseye-area="${area.id}"/>`).join('')}${floorShapes}${roofShape}</svg>
   ${basementButtons?`<div class="birdseye-basements" role="group" aria-label="控制楼地下楼层">${basementButtons}</div>`:''}
   ${areas.map(area=>{
    const status=area.abnormalCount?`${area.abnormalCount} 异常`:area.members.length===area.subsystemOnly.size?area.summaryLabel:area.status==='正常'?'0 异常':area.status;
    return `<button type="button" class="birdseye-area ${area.abnormalCount?'warning':''}" style="left:${area.x}%;top:${area.y}%" data-birdseye-area="${area.id}" aria-pressed="${selectedArea===area.id}" ${area.subsystemOnly.size?`title="${area.subsystemOnly.size} 台设备${esc(area.summaryLabel)}"`:''}><strong>${esc(area.label)}</strong><small>${area.members.length?`${area.members.length} 台 · ${esc(status)}`:'未接入'}</small></button>`;
   }).join('')}
 </div></div>`;
}

export function renderBirdseyeArea(area,focusId,abnormalIds,{esc,deviceName,icon=()=>''}){
 if(!area)return '';
 const members=area.members.slice().sort((a,b)=>Number(b.id===focusId)-Number(a.id===focusId)||Number(abnormalIds.has(b.id))-Number(abnormalIds.has(a.id)));
 const rows=members.map(device=>{
  const {tone,label,detail,signalLabel,partial}=area.deviceStates.get(device.id);
  const name=deviceName(device),stateHint=[signalLabel,partial?'部分数据待同步':''].filter(Boolean).join(' · ');
  return `<button type="button" class="birdseye-device ${focusId===device.id?'active':''}" data-device="${esc(device.id)}"><span class="birdseye-device-copy"><strong title="${esc(name)}">${esc(name)}</strong>${detail?`<small title="${esc(detail)}">${esc(detail)}</small>`:''}</span><span class="birdseye-device-state is-${tone}" ${stateHint?`title="${esc(stateHint)}"`:''}>${icon(statusIcons[tone])}<span>${esc(label)}</span></span></button>`;
 }).join('');
 const summary=members.length?`${members.length} 台设备${area.abnormalCount?` · ${area.abnormalCount} 台异常`:''}`:'暂无设备';
 return `<section class="panel birdseye-area-detail" aria-label="${esc(area.label)}设备"><div class="aux-home-panel-heading"><h2>${esc(area.label)}</h2><button type="button" class="link-button" data-birdseye-back>返回概况</button></div><div class="birdseye-area-members"><p>${summary}</p>${rows}</div></section>`;
}
