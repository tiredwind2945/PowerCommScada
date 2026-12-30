import {insideRoom,roomAnchor} from '../floor-polygon.mjs';
import {cadToScene} from '../../screens/cad-background.mjs';
import {cadDxfLimits} from '../../screens/cad-layout.mjs';

// Per drawing. Never render a partial building when its line budget is exceeded.
// Room colouring is optional and has a separate triangulation budget.
const maxWalls=2048,maxOpenings=4096,maxRooms=128,maxRoomVertices=4096;
const sceneCoordinate=n=>Number.isFinite(n)&&Math.abs(n)<=1e6;
const validPoint=p=>Array.isArray(p)&&p.length===2&&p.every(Number.isFinite);
const same=(a,b)=>a[0]===b[0]&&a[1]===b[1];
function project(point,transform){
  const {x,y}=cadToScene(point,transform);
  return [x,y];
}
function extend(box,[x,y]){
  box[0]=Math.min(box[0],x);box[1]=Math.min(box[1],y);
  box[2]=Math.max(box[2],x);box[3]=Math.max(box[3],y);
}

function outline(scene){
  const {plan,transform:t}=scene?.cadBackground||{};
  if(!Array.isArray(plan?.segments)||plan.segments.length>cadDxfLimits.maxSegments
    ||(plan.layers!==undefined&&(!Array.isArray(plan.layers)||plan.layers.length>cadDxfLimits.maxLayers))
    ||!Number.isFinite(t?.scale)||t.scale<=0||!Number.isFinite(t.offsetX)||!Number.isFinite(t.offsetY))return null;
  const bounds=[Infinity,Infinity,-Infinity,-Infinity];
  let walls=0,openings=0;
  for(const segment of plan.segments){
    const {layer,a,b}=segment||{};
    if(layer!=='pdf:wall'&&layer!=='pdf:window'&&layer!=='pdf:door')continue;
    if(!validPoint(a)||!validPoint(b))return null;
    if(same(a,b))continue;
    if(layer==='pdf:wall')walls++;else openings++;
    if(walls>maxWalls||openings>maxOpenings)return null;
    extend(bounds,a);extend(bounds,b);
  }
  if(!walls)return null;
  const [l,b,r,tMax]=bounds;
  const box=[...project([l,tMax],t),...project([r,b],t)];
  if(!box.every(sceneCoordinate)||box[2]<=box[0]||box[3]<=box[1])return null;
  return {bounds:box,plan,transform:t};
}

export function supportsFloor3D(scene){
  return !!outline(scene);
}

// Group only nearby parallel faces on source drawings, then union overlapping
// spans along the wall. Compare with the first axis in each band so a run of
// close lines cannot drag the centre across the building. Leave openings open.
function mergeWalls(lines,span,source){
  const tolerance=span*1e-6,band=source?span*.007:tolerance;
  const axes=[[],[]],walls=[];
  for(const line of lines){
    const {a,b}=line,dx=Math.abs(a[0]-b[0]),dy=Math.abs(a[1]-b[1]);
    if(Math.min(dx,dy)>tolerance){walls.push(line);continue;}
    const axis=dx>dy?0:1;
    axes[axis].push({fixed:(a[1-axis]+b[1-axis])/2,start:Math.min(a[axis],b[axis]),end:Math.max(a[axis],b[axis])});
  }
  axes.forEach((runs,axis)=>{
    runs.sort((a,b)=>a.fixed-b.fixed);
    for(let i=0;i<runs.length;){
      const first=i++;
      while(i<runs.length&&runs[i].fixed-runs[first].fixed<=band)i++;
      const group=runs.slice(first,i).sort((a,b)=>a.start-b.start);
      for(let j=0;j<group.length;){
        let {start,end,fixed}=group[j++],min=fixed,max=fixed;
        while(j<group.length&&group[j].start<=end+tolerance){
          const next=group[j++];
          end=Math.max(end,next.end);min=Math.min(min,next.fixed);max=Math.max(max,next.fixed);
        }
        const mid=(min+max)/2;
        walls.push(axis===0?{a:[start,mid],b:[end,mid]}:{a:[mid,start],b:[mid,end]});
      }
    }
  });
  return walls;
}

function boxZones(zones){
  if(!Array.isArray(zones)||zones.length>maxRooms)return [];
  return zones.flatMap((zone,index)=>{
    const {key,name,box,void:isVoid}=zone||{};
    if(!Array.isArray(box)||box.length!==4||!box.every(sceneCoordinate)||typeof name!=='string')return [];
    const [l,t,r,b]=box;
    if(r<=l||b<=t)return [];
    return [{key:key||'zone-'+index,name,box:[...box],points:[[l,t],[r,t],[r,b],[l,b]],void:isVoid??name.endsWith('上空')}];
  });
}

function roomZones({plan,transform},relief){
  if(relief?.image)return boxZones(relief.zones);
  const polygons=plan.polygons||[],texts=plan.texts||[];
  if(!Array.isArray(polygons)||polygons.length>cadDxfLimits.maxPolygons)return [];
  const rooms=polygons.filter(item=>item?.layer==='pdf:room-area');
  if(!rooms.length)return boxZones(relief?.zones);
  if(rooms.length>maxRooms||!Array.isArray(texts)||texts.length>cadDxfLimits.maxTexts)return [];
  const labels=texts.filter(item=>item?.layer==='pdf:room'&&Number.isFinite(item.x)&&Number.isFinite(item.y)
    &&typeof item.text==='string'&&item.text.length<=cadDxfLimits.maxTextLength&&item.text.trim());
  if(labels.length>maxRooms*2)return [];
  const names=labels.map(({x,y,text})=>({at:project([x,y],transform),name:text.replace(/\n/g,'').trim()}));
  const zones=[];
  let vertices=0;
  for(const [index,room] of rooms.entries()){
    if(!Array.isArray(room.points)||room.points.length>256)return [];
    vertices+=room.points.length;
    if(vertices>maxRoomVertices)return [];
    const points=[],box=[Infinity,Infinity,-Infinity,-Infinity];
    for(const p of room.points){
      if(!validPoint(p))return [];
      const point=project(p,transform);
      if(!point.every(sceneCoordinate))return [];
      if(points.length&&same(points.at(-1),point))continue;
      extend(box,point);points.push(point);
    }
    if(points.length>1&&same(points[0],points.at(-1)))points.pop();
    const [l,t,r,b]=box;
    if(points.length<3||l>=r||t>=b)continue;
    const area2=points.reduce((sum,[x,y],i)=>{
      const [u,v]=points[(i+1)%points.length];
      return sum+(x-l)*(v-t)-(y-t)*(u-l);
    },0);
    if(!area2)continue;
    let name='图内房间',distance=Infinity,labelAt;
    for(const label of names){
      const [x,y]=label.at;
      if(x<l||x>r||y<t||y>b||!insideRoom(label.at,points))continue;
      const d=Math.hypot(x-(l+r)/2,y-(t+b)/2);
      if(d<distance){name=label.name;distance=d;labelAt=label.at;}
    }
    zones.push({key:'room-'+index,name,box,points,anchor:roomAnchor(points,box,labelAt),void:name.endsWith('上空')});
  }
  return zones;
}

// All returned coordinates use the saved scene plane. Never substitute the
// illustrated image's pixels or derive walls from a room's display box.
export function buildFloorGeometry(scene,plan){
  const drawing=outline(scene);
  if(!drawing)return null;
  const {bounds,transform}=drawing;
  const lines=[],doors=[],windows=[],seen=new Set();
  for(const segment of drawing.plan.segments){
    const {layer,a,b}=segment||{};
    const target=layer==='pdf:wall'?lines:layer==='pdf:door'?doors:layer==='pdf:window'?windows:null;
    if(!target||same(a,b))continue;
    const reverse=a[0]>b[0]||a[0]===b[0]&&a[1]>b[1];
    const key=layer+':'+(reverse?[...b,...a]:[...a,...b]).join(',');
    if(seen.has(key))continue;
    seen.add(key);
    target.push({a:project(a,transform),b:project(b,transform)});
  }
  const span=Math.max(bounds[2]-bounds[0],bounds[3]-bounds[1]);
  const source=drawing.plan.layers?.some(layer=>layer?.name==='pdf:source-v3');
  const walls=mergeWalls(lines,span,source);
  const zones=roomZones(drawing,plan);
  for(const {box:[l,t,r,b]} of zones){extend(bounds,[l,t]);extend(bounds,[r,b]);}
  // Only the calibrated control building plans describe the cutouts and
  // furnishings used in the station assembly. Share them with the floor view.
  const cutaway=['cables','1F','2F'].includes(plan?.image?.file);
  return {bounds,walls,doors,windows,zones,cutaway};
}

// The old importer placed temporary symbols at arbitrary coordinates.
// Keep these in the directory only. Source-v3 retains PDF position evidence.
export function floorDeviceMarkers(scene,groups){
  const source=scene?.cadBackground?.plan.layers?.some(layer=>layer.name==='pdf:source-v3');
  return groups.flatMap(group=>group.roomKey==='unmatched'?[]:group.members
    .map(member=>member.marker).filter(marker=>source||marker.placementStatus!=='provisional'));
}
