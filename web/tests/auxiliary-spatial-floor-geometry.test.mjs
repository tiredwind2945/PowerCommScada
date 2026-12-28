import test from 'node:test';
import assert from 'node:assert/strict';
import {buildFloorGeometry,floorDeviceMarkers,supportsFloor3D} from '../features/auxiliary/spatial/floor-geometry.mjs';

const line=(a,b,layer='pdf:wall')=>({a,b,layer});
const rectangle=(w,h)=>[line([0,0],[w,0]),line([w,0],[w,h]),line([w,h],[0,h]),line([0,h],[0,0])];
const transform={scale:2,offsetX:10,offsetY:60};
function drawing(segments=rectangle(20,10),extra={},t=transform){
  return {cadBackground:{transform:t,plan:{segments,layers:[{name:'pdf:wall'}],polygons:[],texts:[],...extra}}};
}

test('PDF geometry uses scene coordinates, excludes unrelated layers and preserves explicit door and window segments',()=>{
  const scene=drawing([...rectangle(20,10),line([20,0],[0,0]),line([0,0],[20,10]),line([20,10],[0,0]),
    line([7,0],[8,1],'pdf:door'),line([8,1],[7,0],'pdf:door'),line([1,10],[3,10],'pdf:window'),
    line([100,100],[400,500],'wiring'),line([50,50],[50,50])]);
  scene.elements=[{equipmentId:'meter',x:888,y:999}];
  const saved=structuredClone(scene);
  assert.equal(supportsFloor3D(scene),true);
  const result=buildFloorGeometry(scene,null);
  assert.deepEqual(result.bounds,[10,40,50,60]);
  assert.equal(result.walls.length,5);
  assert.ok(result.walls.some(({a,b})=>a[0]===10&&a[1]===60&&b[0]===50&&b[1]===40));
  assert.deepEqual(result.doors,[{a:[24,60],b:[26,58]}]);
  assert.deepEqual(result.windows,[{a:[12,40],b:[16,40]}]);
  assert.deepEqual(result.zones,[]);
  assert.deepEqual(scene,saved);
});

test('multi-line CAD wall faces collapse to centre lines without bridging a doorway',()=>{
  const segments=[line([0,0],[0,500]),line([1000,0],[1000,500])];
  for(const y of [0,2,6]){
    segments.push(line([0,y],[100,y]),line([250,y],[100,y]),line([50,y],[200,y]),line([300,y],[1000,y]));
  }
  segments.push(line([250,0],[250,50],'pdf:door'));
  const scene=drawing(segments,{layers:[{name:'pdf:source-v3'},{name:'pdf:wall'}]},{scale:1,offsetX:0,offsetY:500});
  const {walls,doors}=buildFloorGeometry(scene,null);
  assert.equal(walls.length,4);
  assert.deepEqual(walls.filter(({a,b})=>a[1]===b[1]),[{a:[0,497],b:[250,497]},{a:[300,497],b:[1000,497]}]);
  assert.deepEqual(doors,[{a:[250,500],b:[250,450]}]);
  // A schematic sheet contains independent axes, not multiple skins.
  assert.equal(buildFloorGeometry(drawing(segments),null).walls.length,8);
});

const rooms={
  polygons:[
    {layer:'hatch',points:[[0,0],[1,0],[1,1]]},
    {layer:'pdf:room-area',points:[[0,0],[30,0],[30,10],[10,10],[10,30],[0,30],[0,0]]},
    {layer:'pdf:room-area',points:[[11,11],[28,11],[28,28],[11,28]]},
  ],
  texts:[{layer:'pdf:room',text:'主变室上空',x:15,y:15},{layer:'pdf:room',text:'控制\n室',x:5,y:5},
    {layer:'legend',text:'图例',x:6,y:6}],
};
const zone={key:'stair',name:'楼梯间',box:[12,4,36,22],void:false};

test('source room polygons preserve concavity, layer-local indices and interior labels, including voids',()=>{
  const scene=drawing(rectangle(30,30),rooms);
  const {zones}=buildFloorGeometry(scene,{zones:[zone]});
  assert.deepEqual(zones,[
    {key:'room-0',name:'控制室',anchor:[20,50],box:[10,0,70,60],points:[[10,60],[70,60],[70,40],[30,40],[30,0],[10,0]],void:false},
    {key:'room-1',name:'主变室上空',anchor:[49,21],box:[32,4,66,38],points:[[32,38],[66,38],[66,4],[32,4]],void:true},
  ]);
  assert.deepEqual(buildFloorGeometry(scene,null).zones,zones);
});

test('calibrated boxes use scene units, and uncalibrated display boxes never add walls',()=>{
  const calibrated={image:{file:'1F',regions:[{l:200,t:400,w:60,h:80}]},zones:[zone]};
  const expected=[{...zone,points:[[12,4],[36,4],[36,22],[12,22]]}];
  const mapped=buildFloorGeometry(drawing(rectangle(30,30),rooms),calibrated);
  assert.deepEqual(mapped.zones,expected);
  assert.deepEqual(mapped.bounds,[10,0,70,60]);
  const fallback=buildFloorGeometry(drawing(rectangle(30,30)),{zones:[zone]});
  assert.deepEqual(fallback.zones,expected);
  assert.deepEqual(fallback.walls,mapped.walls);
  assert.equal(fallback.walls.length,4);
});

test('the largest observed wall, door and window counts fit together',()=>{
  const rows=(layer,count)=>Array.from({length:count},(_,i)=>line([0,i],[1000,i],layer));
  const scene=drawing([...rows('pdf:wall',546),...rows('pdf:door',603),...rows('pdf:window',417)]);
  assert.equal(supportsFloor3D(scene),true);
  const {walls,doors,windows}=buildFloorGeometry(scene,null);
  assert.deepEqual([walls.length,doors.length,windows.length],[546,603,417]);
});

test('unsupported, malformed or over-budget linework falls back as a whole',()=>{
  const wall=line([1,2],[3,4]);
  for(const scene of [null,{},drawing([]),drawing([line([0,0],[20,10],'WALL')]),drawing([line([0,0],[1,1],'pdf:door')]),
    drawing([line([0,0],[10,0])]),drawing([line([0,0],[NaN,1])]),drawing([line([0,0],[1,Infinity])]),
    drawing([wall],{},{...transform,scale:0}),drawing([wall],{},{...transform,offsetX:1e15}),
    drawing(Array(2049).fill(wall)),drawing([wall,...Array(4097).fill(line([0,0],[1,1],'pdf:window'))]),
    drawing([wall,...Array(8000).fill(line([0,0],[1,1],'unused'))])]){
    assert.equal(supportsFloor3D(scene),false);
    assert.equal(buildFloorGeometry(scene,{zones:[zone]}),null);
  }
});

test('room budgets suppress colouring only, never truncate walls or replace polygons by inferred boxes',()=>{
  for(const polygons of [Array(129).fill(rooms.polygons[1]),
    [{layer:'pdf:room-area',points:Array(257).fill([1,1])}],
    Array(33).fill({layer:'pdf:room-area',points:Array(128).fill([1,1])})]){
    const result=buildFloorGeometry(drawing(rectangle(30,30),{polygons}),{zones:[zone]});
    assert.equal(result.walls.length,4);
    assert.deepEqual(result.zones,[]);
  }
});

test('a concave room without a label uses an interior anchor',()=>{
  const [zone]=buildFloorGeometry(drawing(rectangle(30,30),{...rooms,texts:[]})).zones;
  assert.ok(zone.anchor[0]<30||zone.anchor[1]>40);
});

test('only supported source coordinates and confirmed placements appear as device pins',()=>{
  const manual={equipmentId:'m',placementStatus:'manual'},draft={equipmentId:'p',placementStatus:'provisional'};
  const groups=[{roomKey:'room',members:[{marker:manual},{marker:draft}]},{roomKey:'unmatched',members:[{marker:draft}]}];
  assert.deepEqual(floorDeviceMarkers(drawing(),groups),[manual]);
  const source=drawing(undefined,{layers:[{name:'pdf:source-v3'}]});
  assert.deepEqual(floorDeviceMarkers(source,groups),[manual,draft]);
});
