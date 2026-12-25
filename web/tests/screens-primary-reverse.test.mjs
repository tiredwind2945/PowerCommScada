import assert from 'node:assert/strict';
import test from 'node:test';
import example from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import drawing from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {primaryWiringErrors} from '../features/equipment/primary-wiring.mjs';
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {primaryIssues} from '../features/screens/primary-references.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';

const run = (scene,directory=example,options) => reversePrimary(scene,directory,'station-1',options);
const blocked = result => result.issues.filter(i => i.blocking);
const wire = (a,start,b,end) => ({...createElement('wire'),...connectPorts(a,start,b,end)});
const shape = (kind,x,y,props={}) => ({...createElement(kind,x,y),...props});
const sceneOf = (...elements) => ({...createScene(example.projectId,'manual','手绘一次图'),elements});
const empty = () => {const d = structuredClone(example);delete d.primaryWiring;return d;};
function check(result,directory) {
  const proposed = {...directory,primaryWiring:result.wiring};
  assert.deepEqual(blocked(result),[]);
  assert.deepEqual(validateScene(result.scene),[]);
  assert.deepEqual(primaryWiringErrors(proposed),[]);
  assert.deepEqual(primaryIssues(result.scene,proposed),[]);
  const repeated = run(result.scene,proposed);
  assert.deepEqual(repeated.wiring,result.wiring);
  assert.deepEqual(repeated.scene,result.scene);
  assert.deepEqual(repeated.adopted,[]);
}

test('reverse reads a generated drawing without changes to terminal order, names or diagram labels',() => {
  const d = structuredClone(example), scene = structuredClone(drawing);
  d.primaryWiring.devices[0].terminals.reverse();
  scene.elements.find(e => e.primaryRef.role==='nodeLabel').text = '人工标注';
  const result = run(scene,d);
  check(result,d);
  assert.equal(result.devices.length,3);
  assert.equal(result.nodes.length,3);
  assert.deepEqual(result.adopted,[]);
  assert.deepEqual(result.scene,scene);
  assert.deepEqual(result.wiring,d.primaryWiring);
});

test('reverse adopts only bounded equipment, reverses a bus tap and preserves every world point',() => {
  const bus = shape('busbar',120,80,{electrical:{role:'source',threshold:1,terminal:0,voltageV:10000}});
  const breaker = shape('breaker',180,250,{rotation:180,stroke:'#f0403b'});
  const junction = shape('junction',300,400);
  const motor = shape('motor',300,460,{equipmentId:'m1'});
  const first = wire(bus,.65,breaker,2);
  const second = wire(breaker,1,junction,1), third = wire(junction,1,motor,1);
  const scene = sceneOf(first,second,third,junction,bus,breaker,motor);
  const before = structuredClone(scene), d = empty(), original = structuredClone(d);
  const options = {equipment:new Map([[breaker.id,'qf1']]),idCache:new Map(),
    nodes:new Map([[bus.id,{name:'低压母线',voltageV:110000}],[junction.id,{name:'电机进线',voltageV:10000}]])};
  const result = run(scene,d,options);
  assert.deepEqual(scene,before);
  assert.deepEqual(d,original);
  check(result,d);
  assert.deepEqual(run(scene,d,options),result);
  assert.equal(result.adopted.length,7);
  const tap = result.scene.elements[0];
  assert.deepEqual(tap.points,[...first.points].reverse());
  assert.deepEqual(tap.endAnchor,first.startAnchor);
  assert.deepEqual(tap.startAnchor,first.endAnchor);
  assert.equal(tap.x,first.x);
  assert.equal(tap.y,first.y);
  assert.equal(result.scene.elements[5].stroke,breaker.stroke);
  assert.equal(result.scene.elements[5].rotation,180);
  assert.deepEqual(result.scene.elements[4].electrical,bus.electrical);
  const t = result.wiring.devices[0].terminals;
  assert.equal(t[0].nodeId,result.wiring.devices[1].terminals[0].nodeId);
  assert.equal(t[1].nodeId,tap.primaryRef.nodeId);
  assert.equal(result.wiring.nodes.find(n => n.nodeId===t[1].nodeId).name,'低压母线');
});

test('manual node voltage must be confirmed or sourced from the selected existing node',() => {
  const bus = shape('busbar',80,55), breaker = shape('breaker',200,100,{equipmentId:'qf1'});
  const scene = sceneOf(bus,breaker,wire(bus,.5,breaker,1));
  const result = run(scene);
  assert.equal(result.nodes.length,1);
  assert(blocked(result).some(i => i.elementId===bus.id && /电压/.test(i.message)));
  const reuse = run(scene,example,{nodes:new Map([[bus.id,{nodeId:'bus-10'}]])});
  check(reuse,example);
  assert.equal(reuse.wiring.nodes.length,3);
  assert.equal(reuse.scene.elements[0].electrical.voltageV,10000);
  assert.deepEqual(reuse.wiring.devices[1].terminals[0],example.primaryWiring.devices[1].terminals[0]);
  assert.equal(reuse.wiring.devices[1].terminals[1].nodeId,'');
  assert.deepEqual(reuse.wiring.devices[0],example.primaryWiring.devices[0]);
});

test('unassociated shapes, groups and coordinates alone do not infer electrical connections',() => {
  const bus = shape('busbar',80,55), breaker = shape('breaker',200,100);
  const grouped = {...breaker,id:'p4',groupId:'group',equipmentId:'qf1',modelRef:{role:'symbol'}};
  const lead = wire(bus,.5,breaker,1);
  delete lead.startAnchor;
  delete lead.endAnchor;
  const result = run(sceneOf(bus,breaker,lead,grouped,{...breaker,id:'other',groupId:'group',equipmentId:'m1'}));
  assert.equal(result.devices.length,0);
  assert.equal(result.nodes.length,0);
  assert.deepEqual(result.wiring,example.primaryWiring);
  assert.deepEqual(result.adopted,[]);
  const isolated = run(sceneOf(bus,{...breaker,equipmentId:'qf1'},lead));
  assert.equal(isolated.nodes.length,0);
  assert.equal(isolated.wiring.devices[1].terminals[0].nodeId,'');
  assert(isolated.issues.some(i => /局部/.test(i.message)));
});

test('explicit node adoption can include a disconnected junction but cannot claim an occupied node',() => {
  const a = shape('junction',120,80), b = shape('junction',240,80);
  const options = {nodes:new Map([[a.id,{nodeId:'motor-in'}]])};
  const scene = sceneOf(a,b);
  const one = run(scene,example,options);
  check(one,example);
  assert.deepEqual(one.adopted,[a.id]);
  options.nodes.set(b.id,{nodeId:'motor-in'});
  assert(blocked(run(scene,example,options)).some(i => /占用/.test(i.message)));
  options.nodes.set(b.id,{nodeId:'lost'});
  assert(blocked(run(scene,example,options)).some(i => /已不存在/.test(i.message)));
});

test('diagram terminal IDs survive catalogue renumbering and removal from the wiring model',() => {
  const d = structuredClone(example);
  const [a,b] = d.primaryWiring.devices[1].terminals;
  a.number=2;b.number=1;
  const conflict = run(drawing,d);
  assert.equal(conflict.issues.filter(i => /标识或编号/.test(i.message)).length,2);
  assert.deepEqual(conflict.wiring,example.primaryWiring);
  const restored = run(drawing,empty());
  check(restored,empty());
  assert.deepEqual(restored.wiring.devices.map(d => d.terminals.map(t => t.terminalId)),[['high','low'],['in','out'],['in']]);
  assert.deepEqual(restored.wiring.nodes.map(n => n.nodeId),['bus-110','bus-10','motor-in']);
});

test('mixed stations preserve remote membership and reject shared nodes or cross-station assignment',() => {
  const d = structuredClone(example);
  d.stations.push({stationId:'remote'});
  d.equipment.push({equipmentId:'other',stationId:'remote',name:'他站电机'});
  d.primaryWiring.nodes.push({nodeId:'remote',stationId:'remote',name:'他站母线',kind:'busbar',voltageV:10000});
  const q = shape('breaker',150,150,{equipmentId:'qf1'}), remote = shape('motor',300,230,{equipmentId:'other'});
  const bus = shape('busbar',100,70);
  const normal = run(sceneOf(remote,q),d);
  assert.deepEqual(normal.adopted,[q.id]);
  assert.deepEqual(normal.wiring.nodes,d.primaryWiring.nodes);
  const mixed = sceneOf(remote,q,bus,wire(remote,1,bus,.2),wire(q,1,bus,.7));
  assert(blocked(run(mixed,d)).some(i => /其他站点/.test(i.message)));
  assert(blocked(run(sceneOf(remote),d,{equipment:new Map([[remote.id,'m1']])})).length);
  assert(blocked(run(sceneOf(bus),d,{nodes:new Map([[bus.id,{nodeId:'remote'}]])})).length);
});

test('duplicate equipment, duplicate pins, stale anchors and unresolved direct connections block adoption',() => {
  const a = shape('breaker',150,150,{equipmentId:'qf1'}), b = shape('motor',300,230,{equipmentId:'m1'});
  const bus = shape('busbar',100,70,{electrical:{role:'node',terminal:0,voltageV:10000}});
  const lead = wire(a,1,bus,.2), direct = wire(a,2,b,1);
  assert(blocked(run(sceneOf(a,{...a,id:'other'}))).some(i => /另一图元/.test(i.message)));
  assert(blocked(run(sceneOf(a,bus,lead,wire(a,1,bus,.4)))).some(i => /多条引线/.test(i.message)));
  assert(blocked(run(sceneOf(a,bus,{...lead,x:lead.x+10}))).some(i => /位置/.test(i.message)));
  assert(blocked(run(sceneOf(a,b,direct),example,{directWireIds:new Set([direct.id])})).some(i => /直连/.test(i.message)));
  assert(blocked(run(sceneOf(a,bus,{...lead,endAnchor:undefined}))).some(i => /未锚定/.test(i.message)));
});

test('retargeted terminal identity cannot be reused by a new unconnected pin after a type change',() => {
  const d = structuredClone(example);
  const local = structuredClone(drawing);
  local.elements = local.elements.filter(e => e.id !== 'lead-qf1-in');
  d.primaryWiring.devices[1] = {equipmentId:'qf1',kind:'motor',
    terminals:[{number:1,terminalId:'out',nodeId:'motor-in',name:'原有端子'}]};
  const result = run(local,d);
  check(result,d);
  const [a,b] = [...result.wiring.devices[1].terminals].sort((a,b) => a.number-b.number);
  assert.notEqual(a.terminalId,b.terminalId);
  assert.equal(a.nodeId,'');
  assert.equal(b.terminalId,'out');
  assert.equal(b.name,'原有端子');
});

test('manual node bridges and instrument secondary leads remain separate and visible for review',() => {
  const bus = shape('busbar',70,80,{electrical:{role:'node',terminal:0,voltageV:10000}});
  const joint = shape('junction',380,230);
  const ct = shape('currentTransformer',170,190,{equipmentId:'qf1'});
  const line = wire(ct,1,bus,.5), secondary = wire(ct,3,joint,1), bridge = wire(bus,.8,joint,1);
  const d = empty();
  const result = run(sceneOf(bus,ct,joint,line,secondary,bridge),d);
  check(result,d);
  assert.equal(result.nodes.length,1);
  for (const wire of [secondary,bridge]) {
    assert(result.issues.some(i => i.elementId === wire.id && !i.blocking));
    assert.equal(result.scene.elements.find(e => e.id===wire.id),wire);
  }
});
