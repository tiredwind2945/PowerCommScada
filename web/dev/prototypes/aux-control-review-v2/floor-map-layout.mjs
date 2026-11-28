import {stationRoomBounds} from './station-regions.mjs';
import {roomMeasurementSummary} from './station-workspace.mjs';

function markersOverlap(a, b, width, height){
 return Math.abs(a.x-b.x)*width/100<50&&Math.abs(a.y-b.y)*height/100<54;
}

function typeMarkerSlots(types, group, width, height){
 const {bounds}=group;
 const tileWidth=50,tileHeight=34,gap=7;
 const usableWidth=bounds.width*width/100-12;
 const top=group.y*height/100+28,bottom=(bounds.top+bounds.height)*height/100-7;
 const columns=Math.min(types.length,Math.floor((usableWidth+gap)/(tileWidth+gap)));
 if(columns<1)return [];
 const rows=Math.ceil(types.length/columns);
 if(rows*(tileHeight+gap)-gap>bottom-top)return [];
 return types.map((type,index)=>{
  const row=Math.floor(index/columns),column=index%columns;
  const rowCount=Math.min(columns,types.length-row*columns);
  return {...type,x:group.x+(column-(rowCount-1)/2)*(tileWidth+gap)*100/width,
   y:(top+row*(tileHeight+gap)+tileHeight/2)*100/height};
 });
}

export function floorMapLayout(devices, visible, {width, selectedId, isAlarm, statusOf}){
 const height=width*560/960;
 const visibleIds=new Set(visible.map(device=>device.id));
 const membersByRoom=new Map(), hidden=new Set(), groups=[],typeMarkers=[];
 for(const device of devices){
  if(!membersByRoom.has(device.room))membersByRoom.set(device.room,[]);
  membersByRoom.get(device.room).push(device);
 }
 for(const [room,members] of membersByRoom){
  const bounds=stationRoomBounds(members[0].floor,room);
  if(!bounds)continue;
  const located=members.filter(device=>device.placed!==false);
  const overlaps=(a,b)=>markersOverlap(a,b,width,height);
  const crowded=located.some((device,index)=>located.slice(index+1).some(other=>overlaps(device,other)));
  const shown=located.filter(device=>visibleIds.has(device.id));
  if(!crowded||!shown.length)continue;
  const {peak}=roomMeasurementSummary(members,statusOf);
  const group={room,bounds,peak,total:members.length,alarms:members.filter(isAlarm).length,
   unknown:members.filter(device=>statusOf(device)==='offline').length,
   x:bounds.left+bounds.width/2,y:bounds.top+Math.min(bounds.height/2, Math.max(5, 26*100/height))};
  const byType=new Map();
  for(const device of members){
   if(!byType.has(device.type))byType.set(device.type,[]);
   byType.get(device.type).push(device);
  }
  const types=[...byType].sort(([a],[b])=>a.localeCompare(b)).map(([type,devices])=>({type,devices}));
  const slots=typeMarkerSlots(types,group,width,height);
  const hitsTile=(device,tile)=>Math.abs(device.x-tile.x)*width/100<43&&Math.abs(device.y-tile.y)*height/100<36;
  const hitsHeader=device=>Math.abs(device.x-group.x)*width/100<(group.alarms?115:90)&&Math.abs(device.y-group.y)*height/100<40;
  const attention=shown.filter(device=>isAlarm(device)||statusOf(device)==='warning');
  const selected=shown.find(device=>device.id===selectedId);
  const kept=selected?[selected]:[];
  for(const device of shown){
   if(device===selected)continue;
   const alert=attention.includes(device);
   const singleton=slots.length&&byType.get(device.type).length===1;
   const sharesMarker=attention.some(other=>other!==device&&overlaps(device,other))||kept.some(other=>overlaps(device,other));
   const coversSummary=slots.length&&(hitsHeader(device)||slots.some(tile=>(tile.type!==device.type||!singleton)&&hitsTile(device,tile)));
   if((alert||singleton)&&!sharesMarker&&!coversSummary)kept.push(device);
   else hidden.add(device.id);
  }
  for(const tile of slots){
   const {devices}=tile;
   if(!devices.some(device=>visibleIds.has(device.id)&&device.placed!==false))continue;
   if(devices.length===1&&kept.includes(devices[0]))continue;
   typeMarkers.push({...tile,room,icon:devices[0].icon,total:devices.length,alarms:devices.filter(isAlarm).length});
  }
  groups.push(group);
 }
 return {groups,typeMarkers,individuals:visible.filter(device=>device.placed!==false&&!hidden.has(device.id))};
}
