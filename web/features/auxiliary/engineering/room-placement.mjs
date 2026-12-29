import {auxiliaryMarkerSize} from '../../screens/engineering/cad-engineering.mjs';
import {locationRoomLabels,locationRooms} from '../overview-room-markers.mjs';
import {roomWalls} from '../module-location-rooms.mjs';
import {locationDrawingFloor} from '../location-floor-title.mjs';

const key=value=>String(value||'').normalize('NFKC').replace(/\s+/gu,'').toLowerCase();
const center=element=>({x:element.x+element.width/2,y:element.y+element.height/2});
const distance=(a,b)=>Math.hypot(a.x-b.x,a.y-b.y);

function floorFor(room,areas){
 let area=room;
 for(let i=0;area&&i<8;i++){
  if(area.type==='floor')return area;
  area=areas.find(item=>item.areaId===area.parentAreaId&&item.stationId===room.stationId);
 }
 return null;
}

// The device is assigned to the room, not to an exact physical coordinate.
// Keep the symbol close to the room label, or cluster it with an existing
// device in the same room when the source drawing has no usable labels.
function symbolPosition(scene,origin,box){
 const half=auxiliaryMarkerSize/2,occupied=scene.elements.filter(e=>e.equipmentId).map(center);
 const within=p=>p.x>=half&&p.x<=scene.width-half&&p.y>=half&&p.y<=scene.height-half;
 const inside=p=>!box||p.x>=box[0]+half&&p.x<=box[2]-half&&p.y>=box[1]+half&&p.y<=box[3]-half;
 const point=p=>({x:p.x-half,y:p.y-half});
 if(!within(origin))return null;
 if(box){
  const candidates=[];
  for(let dx=-3;dx<=3;dx++)for(let dy=-3;dy<=3;dy++){
   if(!dx&&!dy)continue;
   const p={x:origin.x+dx*27,y:origin.y+dy*27};
   if(inside(p)&&within(p)&&occupied.every(other=>distance(p,other)>=25))candidates.push(p);
  }
  candidates.sort((a,b)=>distance(a,origin)-distance(b,origin));
  if(candidates.length)return point(candidates[0]);
 }
 // Small rooms intentionally share an anchor. The map groups overlapping
 // symbols by type and keeps every equipment ID available for selection.
 return point(origin);
}

export function roomPlacement(scenes,directory,device,room){
 if(!room||room.stationId!==device.stationId||room.type==='floor')return null;
 const floor=floorFor(room,directory.areas);
 const peers=new Set(directory.equipment.filter(d=>d.stationId===room.stationId&&d.areaId===room.areaId).map(d=>d.equipmentId));
 let choices=scenes.filter(s=>s.cadBackground?.stationId===device.stationId);
 if(floor){
  const exact=choices.filter(s=>key(s.name)===key(floor.name)||s.cadBackground.areaId===floor.areaId);
  const level=locationDrawingFloor(floor.name)?.label;
  choices=exact.length?exact:choices.filter(s=>level&&locationDrawingFloor(s.name)?.label===level);
 }
 const matches=[];
 for(const scene of choices){
  const labels=locationRoomLabels(scene),named=labels.filter(label=>key(label.name)===key(room.name));
  const neighbors=scene.elements.filter(e=>peers.has(e.equipmentId)&&e.placementStatus!=='provisional');
  const sameRoom=scene.cadBackground.areaId===room.areaId;
  if(!named.length&&!neighbors.length&&!sameRoom)continue;
  matches.push({scene,labels,named,neighbors,sameRoom});
 }
 if(matches.length!==1)return null;
 const {scene,labels,named,neighbors,sameRoom}=matches[0];
 let origin,box;
 if(named.length===1){
  const label=named[0];
  const polygon=locationRooms(scene).find(r=>r.sourceLabel&&distance(r.sourceLabel,label)<1);
  box=polygon?.box||roomWalls(scene.cadBackground,label,labels);
  origin=polygon?.center||label;
 }else if(neighbors.length){
  const first=neighbors.find(e=>e.placementStatus==='automatic')||neighbors[0];
  origin=center(first);
 }else if(sameRoom){
  origin={x:scene.width/2,y:scene.height/2};
 }else return null;
 const point=symbolPosition(scene,origin,box);
 return point?{screenId:scene.screenId,point}:null;
}
