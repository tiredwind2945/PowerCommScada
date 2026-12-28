import {locationDevicePresentation} from './location-presentation.mjs';
import {auxiliaryModules} from './model.mjs';

const compact=value=>String(value||'').replace(/\s+/g,'').toLowerCase();
const roomName=value=>compact(value).replace(/安全工具室/g,'安全工器具室').replace(/二次设备间/g,'二次设备室')
  .replace(/(?:[一二三四五六七八九十]+|\d+)(?:楼|层)/g,'');
const contains=(b,p)=>p.x>=b[0]&&p.x<=b[2]&&p.y>=b[1]&&p.y<=b[3];
const priority={danger:4,warning:3,offline:2,normal:1};

function compactBounds(scene){
  const background=scene.cadBackground;
  if(!background?.plan?.layers?.some(layer=>layer.name==='pdf:compact-v1'))return null;
  const t=background.transform;
  const points=background.plan.segments.filter(line=>line.layer==='pdf:wall').flatMap(line=>[line.a,line.b]).map(([x,y])=>({x:x*t.scale+t.offsetX,y:t.offsetY-y*t.scale}));
  if(!points.length)return null;
  return [Math.min(...points.map(p=>p.x)),Math.min(...points.map(p=>p.y)),Math.max(...points.map(p=>p.x)),Math.max(...points.map(p=>p.y))];
}

// Display-only groups. Persisted locations, equipment identities and the full
// point subscription set remain unchanged. Arbitrary provisional coordinates
// never establish a room association: use source room names or mark unmatched.
export function locationRoomLabels(scene){
  const t=scene.cadBackground?.transform,plan=scene.cadBackground?.plan;
  const compactPlan=plan?.layers?.some(layer=>layer.name==='pdf:compact-v1');
  const font=plan?.layers?.some(layer=>layer.name==='pdf:source-v3')?12:compactPlan?14:18;
  return (plan?.texts||[]).filter(v=>v.layer==='pdf:room').map(v=>{
    const x=v.x*t.scale+t.offsetX,y=t.offsetY-v.y*t.scale,lines=v.text.split('\n');
    const width=Math.max(...lines.map(line=>[...line].reduce((n,c)=>n+(/[\x00-\x7f]/.test(c)?.55:1),0)))*font;
    return {name:v.text.replace(/\n/g,''),x,y,box:[x-width/2,y-font,x+width/2,y+(lines.length-1)*(compactPlan?20:22)+3]};
  });
}

export function locationRooms(scene){
  const t=scene.cadBackground?.transform,plan=scene.cadBackground?.plan,labels=locationRoomLabels(scene);
  const rooms=(plan?.polygons||[]).filter(p=>p.layer==='pdf:room-area').map((p,index)=>{
    const points=p.points.map(([x,y])=>({x:x*t.scale+t.offsetX,y:t.offsetY-y*t.scale}));
    const box=[Math.min(...points.map(p=>p.x)),Math.min(...points.map(p=>p.y)),Math.max(...points.map(p=>p.x)),Math.max(...points.map(p=>p.y))];
    const center={x:(box[0]+box[2])/2,y:(box[1]+box[3])/2};
    const label=labels.filter(p=>contains(box,p)).sort((a,b)=>Math.hypot(a.x-center.x,a.y-center.y)-Math.hypot(b.x-center.x,b.y-center.y))[0];
    return {key:'room-'+index,name:label?.name||'图内房间',sourceLabel:label,box,center,area:(box[2]-box[0])*(box[3]-box[1])};
  }).sort((a,b)=>a.area-b.area||a.key.localeCompare(b.key));
  return rooms;
}

export function overviewRoomMarkers(scene,markers,models){
  // Source-derived coordinates have label evidence, unlike the legacy random
  // provisional layout. Keep each device at that coordinate even before an
  // engineer confirms it; do not hide it in the unmatched-room bucket.
  if(scene.cadBackground?.plan.layers?.some(layer=>layer.name==='pdf:source-v3'))return markers.flatMap(marker=>{
    const device=models.get(marker.equipmentId);if(!device)return [];
    const view=locationDevicePresentation(device);
    return [{...marker,key:'source-'+marker.equipmentId,roomKey:'source-positions',roomName:'图纸位置',
      members:[{marker,device,view}],memberCount:1,alarmCount:device.activeAlarm||view.tone==='danger'?1:0,
      label:marker.label||view.code,groupLabel:device.name}];
  });
  const rooms=locationRooms(scene);
  const labels=rooms.map(room=>room.sourceLabel||room.center);
  const groups=new Map();
  for(const marker of markers){
    const device=models.get(marker.equipmentId);if(!device)continue;
    const name=roomName(device.name),directoryRoom=roomName(device.room?.split(' / ').at(-1));
    const candidates=rooms.map(room=>{
      const normalized=roomName(room.name),aliases=[normalized];
      // A combined room can be named for just one of its explicitly listed
      // functions in a point table. Avoid generic/fuzzy substring matching.
      if(normalized==='配电装置及消弧线圈室')aliases.push('消弧线圈室');
      const score=Math.max(0,...aliases.filter(alias=>alias.length>1&&(name.includes(alias)||directoryRoom===alias)).map(alias=>alias.length));
      return {room,score};
    });
    const best=Math.max(0,...candidates.map(c=>c.score)),named=candidates.filter(c=>best>0&&c.score===best).map(c=>c.room);
    // Random temporary coordinates cannot distinguish two equally named rooms.
    // Only an explicit manual placement or a unique name supplies that evidence.
    const confirmed=marker.placementStatus!=='provisional';
    const room=confirmed?rooms.find(r=>contains(r.box,marker))
      :named.length===1?named[0]:undefined;
    const view=locationDevicePresentation(device),type=view.visualId;
    const category=JSON.stringify([device.module,type,view.icon]);
    // An explicit directory location is usable on older plans without room
    // geometry; a provisional point with no matching room stays unmatched.
    const roomKey=room?.key||(!rooms.length&&confirmed?device.room:'unmatched');
    const key=JSON.stringify([roomKey,category]);
    if(!groups.has(key))groups.set(key,{...marker,key,roomKey,room,roomName:room?.name||(!rooms.length&&confirmed?device.room:'房间待匹配'),members:[]});
    groups.get(key).members.push({marker,device,view});
  }
  const used=[];
  return [...groups.values()].sort((a,b)=>Number(!a.room)-Number(!b.room)||a.key.localeCompare(b.key)).map(group=>{
    group.members.sort((a,b)=>(priority[b.view.tone]||0)-(priority[a.view.tone]||0)||a.device.id.localeCompare(b.device.id));
    const representative=group.members[0],box=group.room?.box||compactBounds(scene)||[scene.width*.08,scene.height*.13,scene.width*.92,scene.height*.87];
    const center=group.room?.center||{x:Math.max(box[0]+20,Math.min(box[2]-20,group.x)),y:Math.max(box[1]+20,Math.min(box[3]-20,group.y))};let position=center,best=-Infinity;
    const candidates=[center];
    const step=(box[2]-box[0])*(box[3]-box[1])<16000?8:24;
    if(group.room)for(let y=box[1]+12;y<=box[3]-12;y+=step)for(let x=box[0]+12;x<=box[2]-12;x+=step)candidates.push({x,y});
    for(const p of candidates){
      const gap=Math.min(10000,...used.map(q=>Math.hypot(p.x-q.x,p.y-q.y)));
      const labelGap=Math.min(10000,...labels.map(q=>Math.hypot((p.x-q.x)*.55,p.y-q.y)));
      const overlap=labels.reduce((area,label)=>{const b=label.box;return area+Math.max(0,Math.min(p.x+11,b[2])-Math.max(p.x-11,b[0]))*Math.max(0,Math.min(p.y+25,b[3])-Math.max(p.y-11,b[1]));},0);
      const score=Math.min(110,gap)*20+Math.min(35,labelGap)*3-overlap*100-Math.hypot(p.x-center.x,p.y-center.y)*.1;
      if(score>best){best=score;position=p;}
    }
    used.push(position);
    const typeLabel=representative.view.typeLabel||auxiliaryModules.find(m=>m.id===representative.device.module)?.label||'其他设备';
    return {...group,...position,equipmentId:representative.marker.equipmentId,
      placementStatus:group.members.some(m=>m.marker.placementStatus==='provisional')?'provisional':'manual',
      label:typeLabel,memberCount:group.members.length,alarmCount:group.members.filter(m=>m.device.activeAlarm||m.view.tone==='danger').length,groupLabel:group.roomName+' · '+typeLabel};
  });
}

// Unmatched groups belong in a separate list, never at their random coordinates
// inside a real room. This does not remove their subscriptions or saved points.
export function locationMarkerPresentation(groups,markers,room,grouped){
  const unmatched=groups.filter(group=>group.roomKey==='unmatched');
  return {unmatched,unmatchedCount:unmatched.reduce((n,group)=>n+group.memberCount,0),
    displayed:grouped?groups.filter(group=>group.roomKey!=='unmatched'):room?.key==='unmatched'?[]:markers};
}

// These scopes affect presentation only. Keep every saved marker and binding.
export function locationRoomGroups(groups){
  const rooms=new Map();
  for(const group of groups){
    const key=group.roomKey||group.room?.key||'unmatched';
    if(!rooms.has(key))rooms.set(key,{key,name:group.roomName,room:group.room,equipmentIds:[]});
    rooms.get(key).equipmentIds.push(...group.members.map(m=>m.device.id));
  }
  const list=[...rooms.values()];
  return list.map(room=>({...room,name:list.filter(r=>r.name===room.name).length>1?`${room.name}（${list.filter(r=>r.name===room.name).indexOf(room)+1}）`:room.name,equipmentIds:[...new Set(room.equipmentIds)]}));
}

export function roomLocationFrame(scene,room,markers){
  const bounds=room?.box||compactBounds(scene);
  if(!bounds)return {x:0,y:0,width:scene.width,height:scene.height};
  // Temporary positions can lie outside the named source room. Include them
  // instead of silently moving a saved point or clipping it out of the view.
  const xs=[bounds[0],bounds[2],...markers.map(m=>m.x)],ys=[bounds[1],bounds[3],...markers.map(m=>m.y)];
  const padding=room?32:18,left=Math.max(0,Math.min(...xs)-padding),top=Math.max(0,Math.min(...ys)-padding);
  return {x:left,y:top,width:Math.min(scene.width,Math.max(...xs)+padding)-left,height:Math.min(scene.height,Math.max(...ys)+padding)-top};
}
