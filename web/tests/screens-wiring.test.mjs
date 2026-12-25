import test from 'node:test';
import assert from 'node:assert/strict';
import {collectBindings, createElement, createScene, deleteElements, validateScene} from '../features/screens/model.mjs';
import {createScreenTemplatePack} from '../features/screens/screen-templates.mjs';
import {connectionChoices, inspectWiring, snappedEndpoint, wireEndPosition, wirePath} from '../features/screens/wiring.mjs';
import {nearestDrawiconTerminal} from '../features/screens/drawicon-geometry.mjs';

const electrical = () => createScene('project', 'test', '接线测试', 'electrical');

test('single line, 110 kV and 10 kV templates link all electrical runs, including the rotated bus tie', () => {
  const {scenes} = createScreenTemplatePack('project', 'main', '集控套图', 'central');
  for (const [scene, count] of [[electrical(), 9], [scenes.find(s => s.screenId.endsWith('-hv110')), 14],
    [scenes.find(s => s.screenId.endsWith('-mv10')), 14]]) {
    assert.deepEqual(validateScene(scene), []);
    const {wires, issues, plain} = inspectWiring(scene);
    assert.deepEqual(issues, []);
    assert.equal(wires.length - plain.length, count);
    assert.ok(plain.every(e => e.strokeWidth === 1));
  }
});

test('only an explicit choice associates an old matching line, including overlapping candidates', () => {
  const scene = electrical();
  const wire = scene.elements.find(e => e.startAnchor);
  const device = scene.elements.find(e => e.id === wire.endAnchor.elementId);
  const {startAnchor, endAnchor} = wire;
  delete wire.startAnchor;
  delete wire.endAnchor;
  const duplicate = {...device, id:'other'};
  scene.elements.push(duplicate);
  const before = structuredClone(scene);
  const hit = nearestDrawiconTerminal(scene, wireEndPosition(wire, 'endAnchor'));
  assert.deepEqual(snappedEndpoint(hit), {x:300, y:310, ambiguous:true});
  assert.deepEqual(connectionChoices(scene, wire, 'startAnchor'), [startAnchor]);
  assert.deepEqual(connectionChoices(scene, wire, 'endAnchor'), [endAnchor, {...endAnchor, elementId: duplicate.id}]);
  assert.equal(inspectWiring(scene).plain.length, 2);
  assert.deepEqual(scene, before);
  wire.startAnchor = startAnchor;
  assert.equal(inspectWiring(scene).issues[0].message, '终点悬空');
  wire.endAnchor = endAnchor;
  assert.deepEqual(inspectWiring(scene).issues, []);
  const after = deleteElements(scene, [device.id]);
  assert.deepEqual(validateScene(after), []);
  assert.deepEqual(inspectWiring(after).issues.map(i => i.message).sort(), ['终点悬空', '起点悬空'].sort());
});

test('duplicate terminal use, stale coordinates and same-object loops are advisory, duplicate bus taps are allowed', () => {
  const scene = electrical(), wire = scene.elements.find(e => e.startAnchor);
  const copy = {...structuredClone(wire), id:'copy'};
  scene.elements.push(copy);
  const issues = inspectWiring(scene).issues;
  assert.equal(issues.length, 2);
  assert.ok(issues.every(i => i.key === 'endAnchor' && i.message.includes('共接 2 条线')));
  copy.x++;
  assert.equal(inspectWiring(scene).issues.filter(i => i.message.includes('不符')).length, 2);
  const bus = scene.elements.find(e => e.kind === 'busbar');
  const hit = x => snappedEndpoint(nearestDrawiconTerminal(scene, {x, y: 259}));
  Object.assign(copy, wirePath(hit(301), hit(356)));
  assert.equal(copy.startAnchor.elementId, bus.id);
  assert.equal(inspectWiring(scene).issues[0].message, '两端接在同一对象上');
  assert.throws(() => wirePath(hit(301), hit(301)), /重合/);
});

test('a 12-feeder overview accepts three measurements per feeder plus bus and incoming measurements', () => {
  const scene = createScene('project', 'feeder', '12 回出线');
  for (let f = 0; f < 12; ++f) for (const [index, unit] of ['A', 'kW', 'kvar'].entries())
    scene.elements.push({...createElement('value', (f % 6) * 180, Math.floor(f / 6) * 220 + 54 * index),
      binding: {nodeId:'station', pointId:'f' + f + '-' + index, property:'value', unit, decimals:1, states:[]}});
  assert.equal(collectBindings(scene).length, 36);
  for (const [index, pointId] of ['bus-voltage', 'incoming-power'].entries())
    scene.elements.push({...createElement('value', index * 180, 500),
      binding: {nodeId:'station', pointId, property:'value', unit:index ? 'kW' : 'kV', decimals:1, states:[]}});
  assert.equal(collectBindings(scene).length, 38);
  assert.deepEqual(validateScene(scene), []);
});

test('new wires capture numbered pins and route a free end at the chosen world coordinates', () => {
  const scene = electrical();
  const start = snappedEndpoint(nearestDrawiconTerminal(scene, {x:301, y:388}));
  const end = {x:410, y:420};
  const wire = {...createElement('wire'), ...wirePath(start, end)};
  assert.equal(wire.startAnchor.terminal, 1);
  assert.equal(wire.points.length, 3);
  assert.deepEqual(wireEndPosition(wire, 'endAnchor'), end);
  assert.deepEqual(wireEndPosition(wire, 'startAnchor'), {x:300, y:389});
  assert.deepEqual(validateScene({...scene, elements: [...scene.elements, wire]}), []);
});
