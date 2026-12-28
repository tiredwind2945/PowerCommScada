import {cadToScene} from '../screens/cad-background.mjs';
import {locationRooms} from './overview-room-markers.mjs';

const collator=new Intl.Collator('zh-CN',{numeric:true});
export const locationAlarm=device=>device.activeAlarm||device.card?.sample?.tone==='danger';
export const locationPriority=device=>locationAlarm(device)?0:device.status==='warning'?1:device.status==='offline'?2:3;

function findDeviceArea(device,areas,matches){
  let area=areas.get(device?.areaId);
  for(let depth=0;area&&area.stationId===device.stationId&&depth<32;depth++){
    if(matches(area))return area;
    area=areas.get(area.parentAreaId);
  }
  return null;
}

function markerBounds(members){
  const xs=members.map(({marker})=>marker.x),ys=members.map(({marker})=>marker.y);
  return [Math.min(...xs),Math.min(...ys),Math.max(...xs),Math.max(...ys)];
}

export function moduleLocationRooms(scene,groups,equipment,areas){
  const devices=new Map(equipment.map(item=>[item.equipmentId,item]));
  const areasById=new Map(areas.map(area=>[area.areaId,area]));
  const rooms=new Map(),cell=Math.max(60,Math.min(scene.width,scene.height)/6);
  for(const group of groups)for(const member of group.members){
    const marker=member.marker,area=findDeviceArea(devices.get(marker.equipmentId),areasById,area=>area.type==='room');
    const unmatched=group.roomKey==='unmatched';
    const nearby=!unmatched&&!group.room&&!area;
    const key=unmatched?'unmatched':group.room?.key||(area?'area:'+area.areaId:`near:${Math.floor(marker.x/cell)}:${Math.floor(marker.y/cell)}`);
    const name=unmatched?'房间待匹配':group.room?.name||area?.name||'附近设备';
    if(!rooms.has(key))rooms.set(key,{key,name,nearby,room:group.room,areaId:!unmatched&&!group.room?area?.areaId:undefined,members:[]});
    rooms.get(key).members.push(member);
  }
  return [...rooms.values()].sort((a,b)=>collator.compare(a.name,b.name)||a.key.localeCompare(b.key)).map(describeRoom);
}

export function describeRoom(room){
    const devices=[...new Map(room.members.map(member=>[member.device.id,member])).values()];
    const byType=new Map();
    for(const member of devices){
      const {visualId,icon,typeLabel}=member.view;
      const key=JSON.stringify([visualId,icon]);
      if(!byType.has(key))byType.set(key,{key,icon,label:typeLabel||'其他设备',members:[]});
      byType.get(key).members.push(member);
    }
    return {...room,box:room.box||room.room?.box||markerBounds(room.members),equipmentIds:devices.map(member=>member.device.id),
      alarms:devices.filter(member=>locationAlarm(member.device)).length,
      types:[...byType.values()].sort((a,b)=>collator.compare(a.label,b.label)||a.key.localeCompare(b.key))};
}

export function moduleLocationSummary(scene,room,markers,devices,areas,models){
  const placed=new Set(room?room.equipmentIds:markers.map(marker=>marker.equipmentId));
  const ids=new Set(placed),areasById=new Map(areas.map(area=>[area.areaId,area]));
  const scope=areasById.get(room?room.areaId:scene.cadBackground?.areaId);
  if(scope)for(const device of devices){
    if(!ids.has(device.equipmentId)&&models.has(device.equipmentId)
      &&findDeviceArea(device,areasById,area=>area.areaId===scope.areaId))ids.add(device.equipmentId);
  }
  const scopeLabel=room?(room.nearby?'附近设备':room.key==='unmatched'?'待匹配设备':'房间设备')
    :scope?.type==='floor'?'本层设备':scope?'本区域设备':'本图关联设备';
  const summary={scopeLabel,placed:placed.size,total:ids.size,alarms:0,warnings:0,unknown:0};
  for(const id of ids){
    const device=models.get(id);
    if(!device)continue;
    if(locationAlarm(device))summary.alarms++;
    else if(device.status==='warning')summary.warnings++;
    if(device.status==='offline')summary.unknown++;
  }
  return summary;
}

const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));
const typeWidth=50,typeHeight=32,typeGap=7;

const roomNameKey=name=>name.normalize('NFKC').replace(/\s+/g,'').toLowerCase();

export function roomWalls(background,anchor,labels){
  const tolerance=2,vertical=[],horizontal=[];
  for(const segment of background.plan.segments){
    if(segment.layer!=='pdf:wall')continue;
    const a=cadToScene(segment.a,background.transform),b=cadToScene(segment.b,background.transform);
    const dx=Math.abs(a.x-b.x),dy=Math.abs(a.y-b.y);
    if(dx<=tolerance&&dy>tolerance*3)vertical.push({at:(a.x+b.x)/2,start:Math.min(a.y,b.y),end:Math.max(a.y,b.y)});
    if(dy<=tolerance&&dx>tolerance*3)horizontal.push({at:(a.y+b.y)/2,start:Math.min(a.x,b.x),end:Math.max(a.x,b.x)});
  }
  function wallPair(lines,position,crossing){
    let before=-Infinity,after=Infinity;
    for(const {at,start,end} of lines){
      if(crossing<start-tolerance||crossing>end+tolerance)continue;
      if(at<position-tolerance)before=Math.max(before,at);
      if(at>position+tolerance)after=Math.min(after,at);
    }
    return [before,after];
  }
  function coversSide(lines,at,start,end){
    const spans=lines.filter(line=>Math.abs(line.at-at)<=tolerance&&line.end>start&&line.start<end).sort((a,b)=>a.start-b.start);
    let covered=0,through=start;
    for(const span of spans){
      const stop=Math.min(end,span.end);
      covered+=Math.max(0,stop-Math.max(through,span.start));
      through=Math.max(through,stop);
    }
    return covered>=(end-start)*.65;
  }
  const [left,right]=wallPair(vertical,anchor.x,anchor.y),[top,bottom]=wallPair(horizontal,anchor.y,anchor.x);
  if(![left,top,right,bottom].every(Number.isFinite)||right-left<12||bottom-top<12)return null;
  if(labels.some(label=>label.name!==anchor.name&&label.x>left+tolerance&&label.x<right-tolerance
    &&label.y>top+tolerance&&label.y<bottom-tolerance))return null;
  if(![left,right].every(at=>coversSide(vertical,at,top,bottom))||![top,bottom].every(at=>coversSide(horizontal,at,left,right)))return null;
  return [left,top,right,bottom];
}

export function moduleRoomOutline(scene,room){
  if(!scene||!room||room.key==='unmatched')return null;
  if(room.room?.box)return {box:room.room.box};
  const [left,top,right,bottom]=room.box;
  const background=scene.cadBackground;
  if(background&&!room.nearby){
    const name=roomNameKey(room.name),x=(left+right)/2,y=(top+bottom)/2;
    const distance=point=>Math.hypot(point.x-x,point.y-y);
    const polygon=locationRooms(scene).filter(candidate=>candidate.sourceLabel&&roomNameKey(candidate.name)===name)
      .sort((a,b)=>distance(a.center)-distance(b.center))[0];
    if(polygon)return {box:polygon.box};
    const labels=background.plan.texts.filter(label=>label.layer==='pdf:room')
      .map(label=>({...cadToScene([label.x,label.y],background.transform),name:roomNameKey(label.text)}));
    const anchor=labels.filter(label=>label.name===name).sort((a,b)=>distance(a)-distance(b))[0];
    const walls=anchor&&roomWalls(background,anchor,labels);
    if(walls)return {box:walls};
  }
  return null;
}

function roomTypeColumns(typeCount,width,height){
  const columns=Math.min(typeCount,Math.floor((width+typeGap)/(typeWidth+typeGap)));
  if(columns<1)return 0;
  return Math.ceil(typeCount/columns)*(typeHeight+typeGap)-typeGap<=height?columns:0;
}

// Only touching hit targets belong together. Zooming in can split a cluster
// without affecting the room directory, saved positions or other types.
function markerClusters(members,zoom,width,height){
  const groups=[];
  for(const member of members){
    const {x,y}=member.marker;
    let group;
    for(let i=groups.length-1;i>=0;i--){
      if(!groups[i].some(({marker})=>Math.abs(x-marker.x)*zoom<width&&Math.abs(y-marker.y)*zoom<height))continue;
      if(group)group.push(...groups.splice(i,1)[0]);
      else group=groups[i];
    }
    if(group)group.push(member);
    else groups.push([member]);
  }
  return groups;
}

export function moduleRoomLayout(rooms,frame,zoom,selectedId,labels=[],showCodes=false){
  const individuals=[],typeGroups=[],clusters=[];
  const markerWidth=showCodes?72:44,markerHeight=showCodes?60:52;
  for(const room of rooms){
    if(room.key==='unmatched')continue;
    for(const members of markerClusters(room.members,zoom,markerWidth,markerHeight)){
      if(members.length===1){individuals.push(members[0].marker);continue;}
      const selected=members.find(({device})=>device.id===selectedId);
      if(selected)individuals.push(selected.marker);
      clusters.push(describeRoom({...room,box:markerBounds(members),members}));
    }
  }
  const occupied=individuals.map(({x,y})=>({x:x*zoom,y:y*zoom+(showCodes?10:0),w:markerWidth,h:markerHeight}));
  for(const {box:[left,top,right,bottom]} of labels)occupied.push({
    x:(left+right)*zoom/2,y:(top+bottom)*zoom/2,w:(right-left)*zoom,h:(bottom-top)*zoom
  });
  const planWidth=frame.width*zoom,planHeight=frame.height*zoom;
  for(const room of clusters.sort((a,b)=>b.alarms-a.alarms)){
    const [left,top,right,bottom]=room.box;
    const typeCount=room.types.length;
    const columns=roomTypeColumns(typeCount,Math.min(221,planWidth-8),planHeight-8)
      ||roomTypeColumns(typeCount,planWidth-8,planHeight-8);
    if(!columns){individuals.push(...room.members.filter(({device})=>device.id!==selectedId).map(m=>m.marker));continue;}
    const width=columns*(typeWidth+typeGap)-typeGap;
    const height=Math.ceil(typeCount/columns)*(typeHeight+typeGap)-typeGap;
    const dx=width/2+markerWidth/2+6,dy=height/2+(showCodes?46:34);
    const choices=[[0,0],[0,-dy],[0,dy],[-dx,0],[dx,0],[-dx,-dy],[dx,-dy],[-dx,dy],[dx,dy]].map(([sx,sy])=>({
      x:clamp((left+right)*zoom/2+sx,frame.x*zoom+width/2+4,(frame.x+frame.width)*zoom-width/2-4),
      y:clamp((top+bottom)*zoom/2+sy,frame.y*zoom+height/2+4,(frame.y+frame.height)*zoom-height/2-4)
    }));
    const point=choices.find(p=>!occupied.some(q=>Math.abs(p.x-q.x)<(width+q.w)/2+4&&Math.abs(p.y-q.y)<(height+q.h)/2+4))||choices[0];
    occupied.push({...point,w:width,h:height});
    typeGroups.push({key:JSON.stringify([room.key,room.members[0].marker.key]),room,x:point.x/zoom,y:(point.y-height/2)/zoom,width});
  }
  return {individuals,typeGroups};
}
