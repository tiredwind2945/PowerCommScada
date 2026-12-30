import test from 'node:test';
import assert from 'node:assert/strict';
import {Box3,Group} from 'three';
import {stationDevices,stationLayers,stationLayout} from '../features/auxiliary/spatial/station-layout.mjs';
import {controlBuildingFloors} from '../features/auxiliary/spatial/floor-stack.mjs';
import {furnishFloor} from '../features/auxiliary/spatial/station-structure.mjs';

const areas=[{areaId:'building',type:'building',name:'控制楼',stationId:'s'}];
function sheet(label){
  const points=[[0,0],[160,0],[160,80],[0,80]];
  areas.push({areaId:label,type:'floor',parentAreaId:'building',name:label,stationId:'s'});
  const scene={projectId:'p',screenId:label,name:label,elements:[],cadBackground:{
    stationId:'s',areaId:label,transform:{offsetX:0,offsetY:80,scale:1},plan:{
      segments:points.map((a,i)=>({a,b:points[(i+1)%4],layer:'pdf:wall'})),
      bounds:[0,0,160,80],texts:[],polygons:[],layers:[{name:'pdf:wall'}],
    },
  }};
  return {screenId:label,label,rowVersion:'1',stationId:'s',scene};
}
const sheets=['B1','1F','2F'].map(sheet);

test('a different control building with the same three storeys keeps its own station view',()=>{
  assert.equal(controlBuildingFloors(sheets,areas,'s','p').length,3);
  assert.equal(stationLayout(sheets,areas,'s','p'),null);
  assert.equal(stationLayout(sheets.slice(1),areas,'s','p'),null);
});

test('station search and the 3D model share visible, enabled equipment from this station only',()=>{
  const device={name:'温湿度1',code:'S1',stationId:'s',module:'environment'};
  const snapshot={sites:{s:{modules:['environment']}},devices:[
    {...device,id:'visible'},{...device,id:'hidden'},{...device,id:'elsewhere',stationId:'other'},
    {...device,id:'disabled',module:'water'},{...device,id:'missing',name:'空调3'},
  ]};
  const devices=stationDevices(snapshot,{stationId:'s',equipmentIds:['visible','elsewhere','disabled','missing']});
  assert.deepEqual(devices.map(d=>[d.id,d.model]),[['visible','climate'],['missing','cooler']]);
  const floor=structuredClone(sheets[0]);
  floor.scene.elements=snapshot.devices.slice(0,-1).map(d=>({equipmentId:d.id,x:7,y:4,width:4,height:8}));
  const [layer]=stationLayers([floor],devices);
  assert.deepEqual(layer.equipmentIds,['visible']);
  assert.deepEqual(layer.markers.map(m=>[m.x,m.y,m.model]),[[9,8,'climate']]);
  assert.equal(layer.geometry.cutaway,false);
});

test('duplicate elements share a marker, multiple anchors count once, and provisional points require PDF evidence',()=>{
  const floor=structuredClone(sheets[1]);
  const marker={equipmentId:'a',groupId:'first',kind:'symbol',x:12,y:16,width:6,height:4};
  floor.scene.elements=[{...marker,kind:'text',x:0},marker,{...marker,groupId:'second',x:50},
    {...marker,equipmentId:'b',placementStatus:'provisional'}];
  const layers=()=>stationLayers([floor],[{id:'a',model:'axial'},{id:'b',model:'gas'}])[0];
  assert.deepEqual(layers().markers.map(m=>[m.x,m.model]),[[15,'axial'],[53,'axial']]);
  assert.deepEqual(layers().equipmentIds,['a']);
  floor.scene.cadBackground.plan.layers.push({name:'pdf:source-v3'});
  assert.deepEqual(layers().equipmentIds,['a','b']);
  floor.scene.cadBackground.plan.segments=[];
  assert.throws(layers,/轮廓/);
});

test('illustrative scenery is batched separately from device instances and leaves upper voids empty',()=>{
  const group=new Group(),floor={group,x:value=>value,z:value=>value};
  const room={name:'1号主变室',box:[0,0,4,6]};
  furnishFloor(floor,{zones:[{...room,void:true}]});
  assert.equal(group.children.length,0);
  furnishFloor(floor,{zones:[room]});
  const bounds=new Box3().setFromObject(group);
  assert.ok(!bounds.isEmpty()&&[...bounds.min,...bounds.max].every(Number.isFinite));
  for(const mesh of group.children){
    assert.ok(mesh.isInstancedMesh);
    assert.equal(mesh.userData.hits,undefined);
    mesh.dispose();mesh.geometry.dispose();mesh.material.dispose();
  }
});
