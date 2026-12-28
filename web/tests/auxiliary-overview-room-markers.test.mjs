import test from 'node:test';
import assert from 'node:assert/strict';
import {overviewRoomMarkers,locationRoomGroups,roomLocationFrame,locationMarkerPresentation,locationRoomLabels} from '../features/auxiliary/overview-room-markers.mjs';
import {equipmentCardVisual} from '../features/auxiliary/device-cards/visuals.mjs';
import {describeRoom,moduleRoomLayout} from '../features/auxiliary/module-location-rooms.mjs';

const room=(x,name)=>({polygon:{layer:'pdf:room-area',points:[[x,0],[x+200,0],[x+200,-200],[x,-200]]},label:{layer:'pdf:room',x:x+100,y:-30,text:name}});
const rooms=[room(0,'控制室'),room(220,'设备室')];
const scene={width:960,height:560,elements:[],cadBackground:{transform:{scale:1,offsetX:0,offsetY:0},plan:{polygons:rooms.map(r=>r.polygon),texts:rooms.map(r=>r.label)}}};
const device=(id,name,module='fire',tone='normal')=>({id,name,module,code:id,room:'站点',sourceTime:'—',readings:[],card:{type:{id:'generic',name:'通用设备',roles:[]},sample:{tone,unknown:tone==='unknown',status:tone,values:{}}}});
const marker=(id,x=80,y=90,status='provisional')=>({key:id,equipmentId:id,x,y,placementStatus:status});

test('map density follows zoom and keeps coincident alarms selectable at the saved point',()=>{
  const members=[80,105,240,240,360,470,580,690,800].map((x,i)=>({
    marker:marker(String(i),x),device:{id:String(i),activeAlarm:i===3},view:{visualId:'smoke',icon:'fire'}
  }));
  const room=describeRoom({key:'r',members}),frame={x:0,y:0,width:960,height:560};
  const overview=moduleRoomLayout([room],frame,1);
  assert.equal(overview.individuals.length,5);
  assert.equal(new Set(overview.typeGroups.map(g=>g.key)).size,2);
  assert.deepEqual(overview.typeGroups[0].room.types[0].members.map(m=>m.device.id),['2','3']);
  const detail=moduleRoomLayout([room],frame,3,'3');
  assert.equal(detail.individuals.length,8);
  assert.ok(detail.individuals.includes(members[3].marker));
  assert.equal(detail.typeGroups.length,1);
  assert.equal(detail.typeGroups[0].room.alarms,1);
  assert.equal(room.members.length,9);
});

test('group counts clear the floor label without changing equipment coordinates',()=>{
  const members=['a','b'].map(id=>({marker:marker(id,100,26),device:{id},view:{visualId:'air',icon:'air'}}));
  const labels=locationRoomLabels(scene);
  const {typeGroups}=moduleRoomLayout([describeRoom({key:'control',members})],{x:0,y:0,width:960,height:560},1,null,labels);
  assert.ok(typeGroups[0].y>labels[0].box[3]);
  assert.deepEqual(members.map(m=>m.marker.y),[26,26]);
});

test('source-derived provisional locations remain individually visible at exact PDF coordinates',()=>{
  const source={...scene,cadBackground:{...scene.cadBackground,plan:{layers:[{name:'pdf:source-v3'}],polygons:[],texts:[]}}};
  const devices=[device('TT09','TT09'),device('HT09','HT09')],markers=[marker('TT09',65,470),marker('HT09',370,80,'manual')];
  const groups=overviewRoomMarkers(source,markers,new Map(devices.map(d=>[d.id,d])));
  assert.deepEqual(groups.map(g=>[g.equipmentId,g.x,g.y,g.memberCount]),markers.map(m=>[m.equipmentId,m.x,m.y,1]));
  const shown=locationMarkerPresentation(groups,markers,null,true);assert.equal(shown.unmatchedCount,0);assert.equal(shown.displayed.length,2);
  assert.deepEqual(locationRoomGroups(groups)[0].equipmentIds,['TT09','HT09']);
});

test('overview groups one icon per room and explicit device type, retaining all members and worst status',()=>{
  const devices=[device('a','控制室烟感1'),device('b','控制室烟感2','fire','danger'),device('c','控制室传感器','environment'),device('d','设备室烟感')];
  const markers=devices.map((d,i)=>marker(d.id,i===3?300:80));
  const before=structuredClone({scene,devices,markers});
  const groups=overviewRoomMarkers(scene,markers,new Map(devices.map(d=>[d.id,d])));
  assert.equal(groups.length,3);assert.equal(groups.reduce((n,g)=>n+g.memberCount,0),4);
  const fire=groups.find(g=>g.roomName==='控制室'&&g.memberCount===2);
  assert.equal(fire.equipmentId,'b');assert.equal(fire.members[0].view.tone,'danger');
  assert.equal(fire.alarmCount,1);
  assert.equal(fire.label,'消防系统');assert.deepEqual({scene,devices,markers},before);
});
test('room drill-down retains all types and counts active alarms even when a card uses warning tone',()=>{
  const devices=[device('a','控制室烟感1','fire','warning'),device('b','控制室传感器','environment'),device('c','设备室烟感')];
  devices[0].activeAlarm=true;
  const groups=overviewRoomMarkers(scene,devices.map(d=>marker(d.id)),new Map(devices.map(d=>[d.id,d])));
  const rooms=locationRoomGroups(groups),control=rooms.find(r=>r.name==='控制室');
  assert.deepEqual(new Set(control.equipmentIds),new Set(['a','b']));
  assert.equal(groups.find(g=>g.equipmentId==='a').alarmCount,1);
  assert.equal(rooms.flatMap(r=>r.equipmentIds).length,3);
});
test('room focus includes temporary points outside their named room without moving saved coordinates',()=>{
  const room={box:[10,20,210,220]};
  const markers=[marker('a',800,450),marker('b',80,90,'manual')],before=structuredClone(markers);
  const frame=roomLocationFrame(scene,room,markers);
  assert.ok(frame.x<=10&&frame.y<=20);
  assert.ok(frame.x+frame.width>=800&&frame.y+frame.height>=450);
  assert.deepEqual(markers,before);
  assert.deepEqual(roomLocationFrame(scene,null,markers),{x:0,y:0,width:960,height:560});
});
test('compact overview fits actual wall content and keeps visible manual outliers',()=>{
  const drawing={...scene,cadBackground:{transform:{scale:1,offsetX:0,offsetY:0},plan:{layers:[{name:'pdf:compact-v1'}],segments:[{layer:'pdf:wall',a:[100,-100],b:[800,-400]}]}}};
  const frame=roomLocationFrame(drawing,null,[]);
  assert.deepEqual(frame,{x:82,y:82,width:736,height:336});
  const withMarker=roomLocationFrame(drawing,null,[marker('manual',40,480,'manual')]);
  assert.ok(withMarker.x<=40&&withMarker.y+withMarker.height>=480);
  assert.deepEqual(drawing.cadBackground.transform,{scale:1,offsetX:0,offsetY:0});
});
test('older plans retain distinct explicit directory rooms without source polygons',()=>{
  const devices=[device('a','烟感1'),device('b','烟感2')];
  devices[0].room='站 / 一层 / 控制室';devices[1].room='站 / 二层 / 设备室';
  const groups=overviewRoomMarkers({...scene,cadBackground:undefined},[marker('a',80,90,'manual'),marker('b',300,90,'manual')],new Map(devices.map(d=>[d.id,d])));
  const rooms=locationRoomGroups(groups);
  assert.equal(rooms.length,2);
  assert.deepEqual(rooms.map(r=>r.name).sort(),devices.map(d=>d.room).sort());
});
test('arbitrary temporary coordinates do not assign a room, while manual coordinates do',()=>{
  const devices=[device('a','未识别烟感1'),device('b','未识别烟感2'),device('c','已移动烟感')];
  const groups=overviewRoomMarkers(scene,[marker('a'),marker('b',300),marker('c',80,90,'manual')],new Map(devices.map(d=>[d.id,d])));
  assert.equal(groups.length,2);assert.equal(groups.find(g=>g.roomName==='房间待匹配').memberCount,2);
  assert.equal(groups.find(g=>g.roomName==='控制室').placementStatus,'manual');
});
test('equal room names remain ambiguous until manually placed; quality does not change that evidence',()=>{
  const other=structuredClone(scene);other.cadBackground.plan.texts[1].text='控制室';
  const devices=[device('a','控制室烟感1'),device('b','控制室烟感2')];
  const markers=[marker('a'),marker('b',300)];
  const group=()=>overviewRoomMarkers(other,markers,new Map(devices.map(d=>[d.id,d])));
  const before=group();assert.equal(before.length,1);assert.equal(before[0].roomKey,'unmatched');assert.equal(before[0].memberCount,2);
  devices[0].card.sample.tone='danger';
  assert.deepEqual(group().map(g=>[g.key,g.x,g.y]),before.map(g=>[g.key,g.x,g.y]));
  markers[1].placementStatus='manual';
  const placed=group();assert.equal(placed.length,2);assert.equal(placed.find(g=>g.roomKey!=='unmatched').equipmentId,'b');
});
test('explicit room aliases and floor words match without confusing voltages or inventing positions',()=>{
  const source=[room(0,'安全工器具室'),room(220,'220kVGIS室'),room(440,'二次设备室'),room(660,'配电装置及消弧线圈室')];
  const plan={...scene,cadBackground:{...scene.cadBackground,plan:{polygons:source.map(r=>r.polygon),texts:source.map(r=>r.label)}}};
  const devices=[device('a','海湾消防主机##安全工具室烟感'),device('b','海湾消防主机##220kV二楼GIS室手报'),device('c','220kV二层二次设备间声光'),device('d','110kV一楼35kV消弧线圈室烟感'),device('wrong','110kV二楼GIS室烟感')];
  const groups=overviewRoomMarkers(plan,devices.map(d=>marker(d.id)),new Map(devices.map(d=>[d.id,d])));
  assert.equal(groups.find(g=>g.equipmentId==='a').roomName,'安全工器具室');
  assert.equal(groups.find(g=>g.equipmentId==='b').roomName,'220kVGIS室');
  assert.equal(groups.find(g=>g.equipmentId==='c').roomName,'二次设备室');
  assert.equal(groups.find(g=>g.equipmentId==='d').roomName,'配电装置及消弧线圈室');
  assert.equal(groups.find(g=>g.equipmentId==='wrong').roomKey,'unmatched');
});
test('a unique explicit directory room is usable when the device name is generic',()=>{
  const model=device('a','烟感');model.room='站点 / 一层 / 控制室';
  const groups=overviewRoomMarkers(scene,[marker('a')],new Map([['a',model]]));
  assert.equal(groups[0].roomName,'控制室');
});
test('adapter aliases share the air conditioner display group while fan and sensor groups remain distinct',()=>{
  const devices=[device('a','控制室空调适配器','environment'),device('b','控制室红外空调控制器','environment','unknown'),device('c','控制室风机','environment'),device('d','控制室温湿度变送器','environment')];
  for(const d of devices)d.card.type.visual=equipmentCardVisual(d);
  const markers=devices.map(d=>marker(d.id)),before=structuredClone({devices,markers});
  const groups=overviewRoomMarkers(scene,markers,new Map(devices.map(d=>[d.id,d])));
  assert.equal(groups.length,3);assert.equal(groups.reduce((n,g)=>n+g.memberCount,0),4);
  const air=groups.find(g=>g.label==='空调');assert.equal(air.memberCount,2);assert.equal(air.members[0].view.tone,'offline');assert.equal(air.members[0].view.icon,'air-conditioner');
  assert.equal(groups.find(g=>g.label==='风机').members[0].view.icon,'fan');assert.ok(groups.some(g=>g.label==='温湿度传感器'));
  assert.deepEqual({devices,markers},before);
});
test('unmatched devices stay outside the map in both overview and drill-down, retaining their full lists',()=>{
  const devices=[device('a','控制室烟感'),device('b','未识别烟感')],markers=devices.map(d=>marker(d.id));
  const groups=overviewRoomMarkers(scene,markers,new Map(devices.map(d=>[d.id,d]))),before=structuredClone({groups,markers});
  const overview=locationMarkerPresentation(groups,markers,null,true);
  assert.equal(overview.displayed.length,1);assert.equal(overview.unmatchedCount,1);assert.equal(overview.unmatched[0].members[0].device.id,'b');
  assert.deepEqual(locationMarkerPresentation(groups,markers,{key:'unmatched'},false).displayed,[]);
  assert.deepEqual(locationMarkerPresentation(groups,[markers[0]],{key:'room-0'},false).displayed,[markers[0]]);
  assert.deepEqual({groups,markers},before);
});
