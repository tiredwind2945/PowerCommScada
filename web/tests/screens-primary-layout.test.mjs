import assert from 'node:assert/strict';
import test from 'node:test';
import {layoutPrimary,primaryLead} from '../features/screens/primary-layout.mjs';
import {createScene,createElement,validateScene} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {primaryKinds,pinCount} from '../features/equipment/primary-wiring.mjs';

function station() {
  const primaryWiring = {schemaVersion:1,nodes:[],devices:[]};
  const directory = {equipment:[],stations:[{stationId:'s'},{stationId:'other'}],primaryWiring};
  const node = (nodeId,kind='junction',voltageV=10000,stationId='s') =>
    primaryWiring.nodes.push({nodeId,name:nodeId,stationId,kind,voltageV});
  const add = (equipmentId,kind,...nodes) => {
    directory.equipment.push({equipmentId,name:equipmentId,stationId:'s'});
    const terminals = nodes.map((nodeId,i) => ({nodeId,number:i+1,name:'端子'+(i+1),terminalId:'t'+(i+1)}));
    const spec = {equipmentId,kind,terminals};
    primaryWiring.devices.push(spec);
    return spec;
  };
  return {directory,node,add};
}
const role = (layout,name) => layout.elements.filter(e => e.primaryRef.role === name);
const at = (layout,id) => role(layout,'node').find(e => e.primaryRef.nodeId === id);
const device = (layout,id) => role(layout,'device').find(e => e.equipmentId === id);
const lead = (layout,id,port) => role(layout,'lead').find(e => e.equipmentId === id && e.startAnchor.terminal === port);
function check(directory) {
  const before = structuredClone(directory);
  const {issues,...layout} = layoutPrimary(directory,'s');
  assert.deepEqual(directory,before);
  assert.deepEqual(validateScene({...createScene('p','single','接线'),...layout}),[]);
  const obstacles = [];
  for (const e of layout.elements) {
    const box = elementBounds(e);
    assert.ok(box.left >= 24-1e-5 && box.right <= layout.width-24+1e-5);
    assert.ok(box.top >= 24-1e-5 && box.bottom <= layout.height-24+1e-5);
    assert(!e.binding && !e.statusBindings);
    if (e.kind === 'wire') continue;
    for (const b of obstacles) assert(box.right <= b.left || box.left >= b.right || box.top >= b.bottom || box.bottom <= b.top);
    obstacles.push({...box,id:e.id});
  }
  for (const wire of role(layout,'lead')) {
    const spec = directory.primaryWiring.devices.find(d => d.equipmentId === wire.equipmentId);
    const terminal = spec.terminals.find(t => t.terminalId === wire.primaryRef.terminalId);
    assert.equal(terminal.nodeId,wire.primaryRef.nodeId);
    assert.equal(terminal.number,wire.startAnchor.terminal);
    assert.equal(wire.startAnchor.elementId,device(layout,wire.equipmentId).id);
    assert.equal(wire.endAnchor.elementId,at(layout,terminal.nodeId).id);
    assert(!wire.groupId);
    for (let i=1;i<wire.points.length;i++) {
      const a = wire.points[i-1], b = wire.points[i];
      assert(a.x === b.x || a.y === b.y);
      for (const o of obstacles) if (![wire.startAnchor.elementId,wire.endAnchor.elementId].includes(o.id)) {
        assert(Math.max(a.x,b.x)+wire.x <= o.left || Math.min(a.x,b.x)+wire.x >= o.right ||
          Math.max(a.y,b.y)+wire.y <= o.top || Math.min(a.y,b.y)+wire.y >= o.bottom,wire.equipmentId+' crosses device');
      }
    }
  }
  return {...layout,issues};
}

test('single bus with ordered feeders, upstream generator and single-node taps has no implicit branches',() => {
  const {node,add,directory} = station();
  node('bus','busbar');
  node('remote','busbar',10000,'other');
  add('G','generator','bus');
  for (const i of [12,2,1,3]) {
    node('N'+i);
    add('QF'+i,'breaker','bus','N'+i);
    add('M'+i,'motor','N'+i);
  }
  const s = check(directory);
  assert(!at(s,'remote'));
  assert.deepEqual(s.issues,[]);
  assert.equal(role(s,'lead').length,13);
  assert.equal(role(s,'nodeLabel').length,5);
  assert.equal(role(s,'deviceLabel').length,9);
  assert(device(s,'G').y < at(s,'bus').y);
  assert(device(s,'QF2').x < device(s,'QF12').x);
  assert.equal(new Set([1,2,3,12].map(i => lead(s,'QF'+i,1).endAnchor.busRatio)).size,4);
  for (const e of role(s,'lead')) assert.equal(e.points.length,2);
});

test('multiple voltages, three windings, shared junctions and ring closure preserve every explicit endpoint',() => {
  const {node,add,directory} = station();
  node('H','busbar',110000);
  node('M','busbar',35000);
  node('L','busbar');
  node('B','busbar');
  node('N');node('P');
  add('main','threeWindingTransformer','H','M','L');
  add('Q1','breaker','L','N');
  add('Q2','disconnector','N','B');
  add('Q3','breaker','L','B');
  add('Q4','breaker','N','P');
  add('G1','ground','P');
  add('M1','motor','P');
  const s = check(directory);
  assert.equal(at(s,'M').electrical.voltageV,35000);
  assert.equal(lead(s,'main',3).endAnchor.elementId,at(s,'L').id);
  assert.equal(role(s,'lead').length,13);
  assert.equal(role(s,'device').length,7);
});

test('isolated and partly connected equipment leave absent leads open and show unresolved names',() => {
  const {node,add,directory} = station();
  node('bus','busbar');
  node('spare');
  add('line','feederLine','bus','');
  add('future','transformer','','');
  directory.equipment[1].name = '备用设备'.repeat(25);
  const s = check(directory);
  assert.equal(role(s,'lead').length,1);
  assert.equal(role(s,'node').length,2);
  assert.equal(role(s,'device').length,2);
  assert.equal(s.issues.filter(i => i.includes('未接线')).length,2);
  assert(s.issues.some(i => i.includes('尚无端子')));
  assert(s.issues.some(i => i.includes('缩写')));
  assert.deepEqual(layoutPrimary(directory,'other').elements,[]);
});

test('all primary device kinds, including primary-only instrument transformer pins, route to recognized targets',() => {
  const {node,add,directory} = station();
  node('bus','busbar');
  let count = 0;
  for (const kind of Object.keys(primaryKinds)) {
    const terminals = ['bus'];
    for (let i=2;i<=pinCount(kind);i++) {
      const id = 'node'+count+'-'+i;
      node(id);
      terminals.push(id);
    }
    add(kind,kind,...terminals);
    directory.equipment.at(-1).name = primaryKinds[kind];
    count += terminals.length;
  }
  const s = check(directory);
  assert.equal(role(s,'lead').length,count);
  assert.equal(lead(s,'voltageTransformer',2),undefined);
  assert.equal(lead(s,'currentTransformer',3),undefined);
  assert.deepEqual(s.issues,[]);
});

test('rewiring projects onto the new bus, avoids artwork and retains the original wire identity and style',() => {
  const {node,add,directory} = station();
  node('A','busbar');node('B','busbar');
  const q = add('Q','breaker','A','');
  const s = check(directory), source = device(s,'Q'), target = at(s,'B');
  const original = {...lead(s,'Q',1),stroke:'#16a34a',strokeWidth:4,layer:15};
  const obstacle = {...createElement('rectangle',source.x-60,source.y-140),width:180,height:80};
  const moved = {...target,x:source.x-80,y:source.y-240,width:200};
  const from = {...source,y:source.y+250};
  obstacle.y += 250;moved.y += 250;
  const changed = primaryLead(from,{...q.terminals[0],nodeId:'B'},moved,[from,moved,obstacle],original);
  assert.equal(changed.id,original.id);
  assert.equal(changed.stroke,original.stroke);
  assert.equal(changed.strokeWidth,4);
  assert.equal(changed.layer,15);
  assert.equal(changed.primaryRef.nodeId,'B');
  assert.equal(changed.endAnchor.elementId,moved.id);
  assert.equal(changed.endAnchor.busRatio,(from.x+from.width/2-moved.x)/moved.width);
  assert(changed.points.length >= 4);
  assert.equal(original.primaryRef.nodeId,'A');
  assert.deepEqual(validateScene({...createScene('p','s','改接'),elements:[from,moved,obstacle,changed]}),[]);
  assert.throws(() => primaryLead(from,q.terminals[0],moved,[from,moved]),/节点/);
});

test('a rotated bus and shifted device produce world-space orthogonal anchors',() => {
  const {node,add,directory} = station();
  node('S','busbar');
  const spec = add('M','motor','S');
  const s = check(directory);
  const bus = {...at(s,'S'),x:200,y:240,width:500,rotation:90};
  const motor = {...device(s,'M'),x:160,y:320,rotation:90};
  const wire = primaryLead(motor,spec.terminals[0],bus,[bus,motor]);
  assert(Math.abs(wire.endAnchor.busRatio-.716)<.001);
  assert.deepEqual(validateScene({...createScene('p','s','旋转'),elements:[bus,motor,wire]}),[]);
});

test('explicit topology is never partially rendered when a reference or a scene limit is invalid',() => {
  const {node,add,directory} = station();
  node('B','busbar');
  const d = add('Q','breaker','B','missing');
  assert.throws(() => layoutPrimary(directory,'s'),/节点/);
  d.terminals[1].nodeId = '';
  for (let i=0;i<505;i++) {
    node('n'+i);
    add('q'+i,'breaker','B','n'+i);
  }
  assert.throws(() => layoutPrimary(directory,'s'),/2000/);
});

test('a dense bus maintains distinct projected taps with automatic lane compression',() => {
  const {node,add,directory} = station();
  node('B','busbar');
  for (let i=0;i<64;i++) add('M'+i,'motor','B');
  const s = check(directory);
  assert.equal(new Set(role(s,'lead').map(w => w.endAnchor.busRatio)).size,64);
  assert(s.width<=10000);
  for (let i=64;i<68;i++) add('M'+i,'motor','B');
  assert.throws(() => layoutPrimary(directory,'s'),/间距/);
});
