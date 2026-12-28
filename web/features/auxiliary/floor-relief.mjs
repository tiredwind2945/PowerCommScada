import {sha256} from '@noble/hashes/sha256';
import {bytesToHex} from '@noble/hashes/utils';
import {floorArt} from './floor-art-regions.mjs';
import {cadToScene} from '../screens/cad-background.mjs';
import {insideRoom} from './floor-polygon.mjs';
import {locationRooms} from './overview-room-markers.mjs';
import {describeRoom,roomWalls} from './module-location-rooms.mjs';

// Coordinates in scene units. Calibrations contain only architectural details.
// A different page of the same PDF or any changed geometry must not reuse one.
function drawingKey({sourceSha256,transform:{scale,offsetX,offsetY},plan}){
  const geometry=[sourceSha256,scale,offsetX,offsetY,plan.bounds,plan.segments.map(({layer,a,b})=>[layer,a,b]),
    plan.polygons.map(({layer,points})=>[layer,points]),plan.texts.map(({layer,text,x,y})=>[layer,text,x,y])];
  const data=JSON.stringify(geometry,(_,v)=>typeof v==='number'?Math.round(v*1e5):v);
  return bytesToHex(sha256(new TextEncoder().encode(data)));
}

function row(top,bottom,x,names){
  return names.split(' ').map((name,i)=>({name,box:[x[i],top,x[i+1],bottom]}));
}

const drawings=new Map([
  ['85e416c04188cb8697c57c5488ea0378edadd5ecaa95ad7b7f388d2eaff6ba67',{image:floorArt.ground}],
  ['72353e925fc736df4324148c6230b1084c003b6c7f2b0314c9bc01d974792b9e',{image:floorArt.upper}],
  ['8b23ac604e8a02ee0bba059a87d86e2ad0d787f8f01268a39dbfe6ccdb6a8327',{image:floorArt.basement,zones:[
    ...row(54,150,[51,236],'1号楼梯间'),...row(54,150,[1135,1349],'2号楼梯间'),...row(54,200,[936,1092],'消防泵房'),
    ...row(201,394,[51,1349],'电缆层'),...row(396,667,[85,190],'1号主变油坑'),
    ...row(396,667,[427,530],'2号主变油坑'),...row(396,667,[770,870],'3号主变油坑'),
    ...row(151,201,[78,130],'1号集水坑'),...row(151,201,[1110,1160],'2号集水坑')
  ]}],
  ['2364e5ec10c416ba9cb437339e110e591ad3191490bd84d292dd3b859b689a1b',{image:floorArt.detail,zones:[
    ...row(57,180,[491,628],'成品卫生间'),...row(180,843,[572,900],'110kV配电装置室'),
    ...row(57,180,[709,900],'2号楼梯间')
  ]}]
]);

// The legacy SVG backgrounds are different buildings. Their exact drawing
// keys are resolved by floorArtwork; never use a CAD sheet for these plans.
const builtInRooms={
  floor1:[...row(64,250,[70,330,612,890],'控制室 继保室 通信室'),
    ...row(310,488,[70,330,612,890],'蓄电池室 消防泵房 门厅')],
  floor2:[...row(64,250,[70,330,612,890],'值班室 资料室 会议室'),
    ...row(310,488,[70,480,890],'设备间 休息室')]
};

const calibratedDrawings=new WeakMap();
function calibratedDrawing(background){
  if(!background)return undefined;
  if(!calibratedDrawings.has(background))calibratedDrawings.set(background,drawings.get(drawingKey(background)));
  return calibratedDrawings.get(background);
}

export function calibratedFloor(scene){
  return calibratedDrawing(scene?.cadBackground)?.image.file;
}

const interiors=[
  [/楼梯/,'stairs'],[/通讯|通信|机房|继保/,'racks'],[/运行分析/,'analysis'],[/主控|控制室|集控/,'control'],
  [/值班/,'duty'],[/办公/,'office'],[/会议/,'meeting'],[/档案|资料/,'files'],[/休息/,'lounge'],
  [/卫生间/,'bath'],[/备品|工具|库房|储藏/,'shelves'],[/门厅|大厅/,'lobby'],[/电池/,'battery'],
  [/开关室|配电|电源室/,'power']
];
const normalize=text=>text.normalize('NFKC').toUpperCase().replace(/\s+/g,'').replace(/(\d+)(?:号|#)/g,'#$1')
  .replace(/(\d+KV)开关室/g,'$1配电装置室').replace('消防设备房','消防设备室').replace('二次设备间','二次设备室')
  .replace('电缆夹层','电缆层').replace('集水井','集水坑');

function drawingRooms(scene){
  const background=scene.cadBackground;
  const polygons=locationRooms(scene);
  if(polygons.length){
    const shapes=background.plan.polygons.filter(p=>p.layer==='pdf:room-area');
    return polygons.filter(room=>{
      const {points}=shapes[Number(room.key.slice(5))];
      return room.sourceLabel&&new Set(points.map(p=>p[0])).size===2&&new Set(points.map(p=>p[1])).size===2&&points.length>=4;
    });
  }
  const labels=background.plan.texts.filter(label=>label.layer==='pdf:room')
    .map(label=>({...cadToScene([label.x,label.y],background.transform),name:label.text.replace(/\s/g,'')}));
  if(labels.length>100)return [];
  return labels.flatMap(label=>{
    if(!/^.{1,18}(室|间|房|厅|库|走廊)$/.test(label.name)||/桥架|引至|敷设|图例/.test(label.name))return [];
    const box=roomWalls(background,label,labels);
    return box?[{name:label.name,box}]:[];
  });
}

export function floorRelief(scene,art){
  if(!scene)return null;
  const preset=calibratedDrawing(scene.cadBackground);
  const image=preset?.image;
  const zones=image?.rooms||preset?.zones||(scene.cadBackground?drawingRooms(scene):builtInRooms[art?.scope]||[]);
  if(!zones.length||zones.length>100)return null;
  const rooms=zones.map(({box,name,key},i)=>({box,name,key:key||'zone-'+i,void:name.endsWith('上空'),
    interior:interiors.find(([pattern])=>pattern.test(name))?.[1]}));
  const bounds=[Math.min(...zones.map(z=>z.box[0])),Math.min(...zones.map(z=>z.box[1])),
    Math.max(...zones.map(z=>z.box[2])),Math.max(...zones.map(z=>z.box[3]))];
  if(preset)return {zones:rooms.map(room=>({...room,drawing:image.file,
    ...(image.rooms?{room:{key:room.key,name:room.name,box:room.box}}:{})})),bounds,image};
  const bg=scene.cadBackground;
  const walls=bg?.plan.segments.filter(s=>s.layer==='pdf:wall').map(segment=>{
    const points=[segment.a,segment.b].map(p=>cadToScene(p,bg.transform));
    for(const {x,y} of points){
      bounds[0]=Math.min(bounds[0],x);bounds[1]=Math.min(bounds[1],y);
      bounds[2]=Math.max(bounds[2],x);bounds[3]=Math.max(bounds[3],y);
    }
    return 'M'+points.map(p=>p.x+','+p.y).join('L');
  }).join('');
  return {zones:rooms,bounds,walls};
}

// On this B1 drawing the southwest and northwest sumps sit beside stairwells
// 1 and 2. Only split the cable room for explicit sump or adjacent water labels.
function sumpRoom(device){
  const name=normalize(device.name||'');
  const numbered=name.match(/#([12])集水坑/);
  if(numbered)return numbered[1]+'号集水坑';
  const adjacent=name.match(/水浸传感器\d*[_·-]?电缆层西([南北])角$/);
  return adjacent?(adjacent[1]==='南'?'1号集水坑':'2号集水坑'):null;
}

// Map only the visible, subscribed members of this drawing. Distinct directory
// rooms with equal names and provisional coordinates are not position evidence.
export function reliefDirectory(zones,groups){
  const result=zones.map(zone=>({...zone,members:[]}));
  const {drawing}=zones[0]||{};
  const other={key:'unassigned',name:'未分房设备',members:[]};
  const unmatched=groups.filter(group=>group.key==='unmatched');
  const available=result.filter(zone=>!zone.void);
  for(const group of groups){
    if(group.key==='unmatched')continue;
    const name=normalize(group.name);
    const uniqueArea=group.areaId&&groups.filter(item=>item.areaId&&normalize(item.name)===name).length===1;
    const known=available.filter(zone=>group.room&&!drawing?group.room.key===zone.key:
      (group.room||uniqueArea)&&normalize(zone.name)===name);
    for(const member of group.members){
      const {x,y,placementStatus,label}=member.marker;
      let matches=known;
      const contains=({box:[l,t,r,b],points})=>x>l&&x<r&&y>t&&y<b&&(!points||insideRoom([x,y],points));
      if(group.room&&known[0]?.points&&placementStatus!=='provisional'&&!contains(known[0])){
        matches=available.filter(contains);
      }else if((drawing==='1F'||drawing==='2F')&&known.length!==1){
        // Room names may repeat. A provisional point cannot disambiguate
        // the two AC rooms. Do not assign equipment to a double-height void.
        const named=available.filter(zone=>normalize(zone.name)===normalize(group.areaId?group.name:label||''));
        const candidates=group.areaId||named.length?named:available;
        matches=placementStatus==='provisional'?named:candidates.filter(contains);
      }else if(!group.areaId&&!group.room){
        matches=placementStatus!=='provisional'?available.filter(contains)
          :available.filter(zone=>label&&normalize(label)===normalize(zone.name));
      }
      let target=matches.length===1?matches[0]:other;
      if(drawing==='cables'&&target.name==='电缆层'){
        const sump=sumpRoom(member.device);
        if(sump)target=available.find(zone=>zone.name===sump)||target;
      }
      target.members.push(member);
    }
  }
  if(other.members.length)result.push(other);
  return [...result.filter(room=>!room.void).map(describeRoom),...unmatched];
}
