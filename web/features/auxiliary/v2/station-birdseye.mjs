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
 const match=label.match(/^(地下\s*[1-9]\d?|B[1-9]\d?|[1-9]\d?\s*[F层楼]|[一二三四五六七八九十]{1,3}[层楼]|屋面|屋顶)(?=$|[\s·:（(—-]|平面|布置|分布|设备|照明|消防)/iu);
 if(!match)return null;
 const name=match[1].replace(/\s/gu,'').toUpperCase();
 if(name==='屋面'||name==='屋顶')return {label:'屋面',level:null};
 if(/^(地下|B)/u.test(name))return {label:'B'+name.match(/\d+/u)[0],level:-Number(name.match(/\d+/u)[0])};
 const raw=name.slice(0,-1),[tens,ones]=raw.split('十');
 const level=/^\d+$/u.test(raw)?Number(raw):ones===undefined?cn.indexOf(raw)+1:
  (tens?cn.indexOf(tens)+1:1)*10+(ones?cn.indexOf(ones)+1:0);
 return level>0?{label:level+'F',level}:null;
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

export function stationBirdseyeModel(drawings,devices,alarms,{allowProjectReferences,alarmReady}){
 const active=new Set(alarms.filter(alarm=>alarm.state==='active'&&['danger','warning'].includes(alarm.severity)).map(alarm=>alarm.device));
 const abnormal=device=>active.has(device.id)||['danger','warning'].includes(device.status)||device.activeAlarm===true;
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
  return {...area,members,subsystemOnly,summaryLabel,abnormalCount,mappedAbnormal,unknown,status:!members.length?'未接入':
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
 return `<div class="birdseye-scene"><div class="birdseye-stage" aria-label="站区鸟瞰示意，设备实际位置见工程底图">
   <img class="station-scene-bg" src="${asset(levelCount===3?buildingAsset:'station-overview-tech.png')}" alt="变电站站区鸟瞰示意图">
   <svg class="birdseye-graphics" viewBox="0 0 1536 1024" aria-hidden="true">${layers}${areas.map(area=>
    `<polygon class="birdseye-area-hit ${area.mappedAbnormal?'warning':''} ${selectedArea===area.id&&area.members.length>area.subsystemOnly.size?'active':''}" points="${area.outline}" data-birdseye-area="${area.id}"/>`).join('')}${floorShapes}${roofShape}</svg>
   ${areas.map(area=>{
    const status=area.abnormalCount?`${area.abnormalCount} 异常`:area.members.length===area.subsystemOnly.size?area.summaryLabel:area.status==='正常'?'0 异常':area.status;
    return `<button type="button" class="birdseye-area ${area.abnormalCount?'warning':''}" style="left:${area.x}%;top:${area.y}%" data-birdseye-area="${area.id}" aria-pressed="${selectedArea===area.id}" ${area.subsystemOnly.size?`title="${area.subsystemOnly.size} 台设备${esc(area.summaryLabel)}"`:''}><strong>${esc(area.label)}</strong><small>${area.members.length?`${area.members.length} 台 · ${esc(status)}`:'未接入'}</small></button>`;
   }).join('')}
 </div></div>`;
}

export function renderBirdseyeArea(area,focusId,abnormalIds,{esc,deviceName,reading}){
 if(!area)return '';
 const members=area.members.slice().sort((a,b)=>Number(abnormalIds.has(b.id))-Number(abnormalIds.has(a.id)));
 const rows=members.map(device=>{
  const location=area.subsystemOnly.has(device.id)
   ?device.locationContext?.source==='directory'?device.locationContext.path:'区域待配置':'';
  return `<button type="button" class="birdseye-device ${focusId===device.id?'active':''} ${abnormalIds.has(device.id)?'warning':''}" data-device="${esc(device.id)}"><span>${esc(deviceName(device))}</span><small>${esc(device.statusLabel)}${device.status!=='offline'?' · '+esc(reading(device)):''}</small>${location?`<small>${esc(location)}</small>`:''}</button>`;
 }).join('');
 return `<section class="panel birdseye-area-detail" aria-label="${esc(area.label)}设备"><div class="aux-home-panel-heading"><h2>${esc(area.label)}</h2><button type="button" class="link-button" data-birdseye-back>返回概况</button></div><div class="birdseye-area-members"><p>${members.length?`${members.length} 台设备 · ${area.abnormalCount} 台异常${area.unknown?' · '+area.unknown+' 台数据未知':''}${area.subsystemOnly.size?' · '+area.subsystemOnly.size+' 台'+esc(area.summaryLabel):''}`:'尚未配置该区域的监测设备'}</p>${rows}</div></section>`;
}
