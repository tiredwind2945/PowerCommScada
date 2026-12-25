import test from 'node:test';
import assert from 'node:assert/strict';
import directory from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {prepareDirect} from '../features/screens/primary-direct.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {primaryWiringErrors} from '../features/equipment/primary-wiring.mjs';

function diagram() {
  const a = {...createElement('breaker',100,100),id:'breaker',equipmentId:'qf1'};
  const b = {...createElement('motor',350,280),id:'motor',equipmentId:'m1'};
  const wire = {...createElement('wire'),...connectPorts(a,2,b,1),id:'wire',groupId:'feeder',stroke:'#206080',strokeWidth:4};
  return {...createScene(directory.projectId,'one','间隔接线'),elements:[a,b,wire]};
}
const settings = (voltageV=10000,name='电机引线') => ({direct:new Map([['wire',{name,voltageV}]]),idCache:new Map()});
const prepare = (scene,options) => prepareDirect(scene,directory,'station-1',options);
const world = e => e.points.map(p => ({x:e.x+p.x,y:e.y+p.y}));

test('an anchored direct wire becomes a candidate, never a node without an explicit choice and voltage',() => {
  const scene = diagram(), candidate = prepare(scene);
  assert.equal(candidate.scene,scene);
  assert.deepEqual(candidate.candidates,[{elementId:'wire',title:'101 断路器 T2 ↔ 1 号电机 T1'}]);
  assert.deepEqual(candidate.issues,[]);
  assert.equal(candidate.nodes.size,0);
  for (const options of [settings(''),settings(0),settings(1.5),settings(2000001),settings(10000,' '),
    settings(10000,'a'.repeat(129)),settings(10000,'bad\n')]) {
    const result = prepare(scene,options);
    assert.equal(result.scene,scene);
    assert.equal(result.issues[0].elementId,'wire');
    assert.equal(result.issues[0].blocking,true);
  }
});

test('reverse modelling retains bends, style, outside anchors, original wire ID and stable generated IDs',() => {
  const scene = diagram(), before = structuredClone(scene), options = settings();
  const result = prepare(scene,options);
  assert.deepEqual(result.issues,[]);
  assert.deepEqual(validateScene(result.scene),[]);
  const [first,second] = result.scene.elements.filter(e => e.kind==='wire');
  const node = result.scene.elements.find(e => e.kind==='junction'), wire = scene.elements[2];
  assert.equal(first.id,wire.id);
  assert.deepEqual(first.startAnchor,wire.startAnchor);
  assert.deepEqual(second.endAnchor,wire.endAnchor);
  assert.deepEqual(first.endAnchor,{elementId:node.id,terminal:1});
  assert.deepEqual(second.startAnchor,first.endAnchor);
  assert.deepEqual([...world(first).slice(0,-1),...world(second).slice(1)],world(wire));
  assert.deepEqual(node.electrical,{role:'node',terminal:1,voltageV:10000});
  assert.deepEqual(result.nodes.get(node.id),{name:'电机引线',voltageV:10000});
  for (const part of [first,second]) for (const key of ['groupId','stroke','strokeWidth','layer'])
    assert.equal(part[key],wire[key]);
  assert(result.scene.elements.every(e => !e.primaryRef));
  assert.deepEqual(prepare(scene,options),result);
  assert.equal(prepare(result.scene).candidates.length,0);
  assert.deepEqual(scene,before);
});

test('only mapped primary terminals in one station qualify, and stale selections block',() => {
  const scene = diagram(), options = settings();
  delete scene.elements[0].equipmentId;
  assert.equal(prepare(scene).candidates.length,0);
  options.equipment = new Map([['breaker','qf1']]);
  assert.equal(prepare(scene,options).nodes.size,1);
  const other = structuredClone(directory);
  other.equipment.find(e => e.equipmentId==='m1').stationId = 'other';
  options.equipment.set('motor','t1');
  assert.equal(prepareDirect(scene,other,'station-1',options).candidates.length,0);
  assert.equal(prepare({...scene,projectId:'another'},options).candidates.length,0);
  assert.equal(prepare({...scene,collector:{}},options).candidates.length,0);
  const terminal = scene.elements[2].startAnchor;
  terminal.terminal = 3;
  assert.equal(prepare(scene,options).candidates.length,0);
  delete scene.elements[2].startAnchor;
  const stale = prepare(scene,options);
  assert.equal(stale.scene,scene);
  assert.equal(stale.issues[0].blocking,true);
  assert.equal(stale.candidates.length,0);
});

test('do not split data-bearing, master, navigation, model, externally referenced or protected lines',() => {
  for (const fields of [{binding:{}},{bindingSlot:{}},{displayRules:[]},{text:'专线'},{componentRef:{}},
    {modelRef:{}},{primaryRef:{}},{linkScreenId:'another'},{statusBindings:{}}]) {
    const scene = diagram();
    Object.assign(scene.elements[2],fields);
    assert.equal(prepare(scene).candidates.length,0);
  }
  const scene = diagram();
  assert.equal(prepare({...scene,navigation:{groupId:'feeder'}}).candidates.length,0);
  scene.elements[0].displayRules = [{conditions:[{elementId:'wire'}]}];
  assert.equal(prepare(scene).candidates.length,0);
  delete scene.elements[0].displayRules;
  scene.drawingLayers = [{id:'base',name:'设备',hidden:false,locked:true}];
  const blocked = prepare(scene,settings());
  assert.equal(blocked.scene,scene);
  assert.match(blocked.issues[0].message,/锁定/);
});

test('a crossing at the midpoint moves the new junction onto a clear segment and never connects the crossing',() => {
  const scene = diagram();
  const [ ,a,b] = world(scene.elements[2]);
  const x = (a.x+b.x)/2;
  const crossing = {...createElement('wire',x,a.y-12),id:'cross',points:[{x:0,y:0},{x:0,y:24}],width:1,height:24};
  scene.elements.push(crossing);
  const result = prepare(scene,settings());
  assert.deepEqual(result.issues,[]);
  const node = result.scene.elements.find(e => e.kind==='junction');
  assert.notEqual(node.x+node.width/2,x);
  assert.deepEqual(result.scene.elements.find(e => e.id==='cross'),crossing);
  assert.deepEqual(validateScene(result.scene),[]);
});

test('a direct pair adopts exactly one node with two distinct terminal leads, stable across previews',() => {
  const scene = diagram(), options = settings();
  const {primaryWiring,...empty} = directory;
  function adopt() {
    const {scene:split,nodes} = prepareDirect(scene,empty,'station-1',options);
    return reversePrimary(split,empty,'station-1',{...options,nodes});
  }
  const result = adopt();
  assert.deepEqual(result.issues,[]);
  assert.deepEqual(result,adopt());
  assert.deepEqual(validateScene(result.scene),[]);
  assert.deepEqual(primaryWiringErrors({...empty,primaryWiring:result.wiring}),[]);
  assert.equal(result.wiring.nodes.length,1);
  assert.equal(result.wiring.nodes[0].name,'电机引线');
  const leads = result.scene.elements.filter(e => e.primaryRef?.role==='lead');
  assert.deepEqual(leads.map(e => [e.equipmentId,e.startAnchor.terminal]),[['qf1',2],['m1',1]]);
  assert(leads.every(e => e.primaryRef.nodeId===result.wiring.nodes[0].nodeId));
  assert.deepEqual(leads[0].endAnchor,leads[1].endAnchor);
});
