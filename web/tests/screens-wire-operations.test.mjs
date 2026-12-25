import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, validateScene, moveElements} from '../features/screens/model.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';
import {insertKinds, replacementKinds, replaceDevice, splitWire} from '../features/screens/wire-operations.mjs';

const sceneOf = (...elements) => ({...createScene('p', 's', '间隔接线'), elements});
const byId = (scene, id) => scene.elements.find(e => e.id === id);
const binding = {pointId: 'status', nodeId: 'node', property: 'state', unit: '', decimals: 0, states: []};
const slot = {key: 'slot', label: '开关位置', property: 'state', unit: '', decimals: 0};
const route = (...points) => ({...createElement('wire', 100, 100), id: 'wire',
  points: points.map(([x, y]) => ({x, y})), width: 200, height: 200});
const world = e => e.points.map(p => ({x: e.x + p.x, y: e.y + p.y}));
const split = (scene, extra = {}) => splitWire(scene, 'wire', {segment: 0, ratio: .5, kind: 'breaker', ...extra});
const pinsMatch = result => {
  assert.deepEqual(validateScene(result.scene), []);
  const device = byId(result.scene, result.deviceId);
  const [first, second] = result.wireIds.map(id => byId(result.scene, id));
  for (const [pin, point] of [[first.endAnchor, world(first).at(-1)], [second.startAnchor, world(second)[0]]]) {
    assert.equal(pin.elementId, device.id);
    const target = anchorPosition(device, pin);
    assert.ok(Math.hypot(point.x - target.x, point.y - target.y) <= 1e-6);
  }
};

test('each two-pin symbol fits all three feeder spans without touching outside anchors or the source group', () => {
  const scene = createScene('p', 's', '标准间隔', 'feeder'), saved = structuredClone(scene);
  const wires = scene.elements.filter(e => e.kind === 'wire');
  assert.deepEqual(wires.map(wire => wire.height), [64, 58, 60]);
  assert.ok(insertKinds.includes('breaker') && !insertKinds.includes('junction'));
  for (const wire of wires) for (const kind of insertKinds) {
    const result = splitWire(scene, wire.id, {segment: 0, ratio: .5, kind});
    pinsMatch(result);
    assert.equal(result.scene.elements.length, scene.elements.length + 2);
    assert.deepEqual(result.ids, [result.deviceId, ...result.wireIds]);
    assert.equal(new Set(result.ids).size, 3);
    const [first, second] = result.wireIds.map(id => byId(result.scene, id));
    assert.equal(first.id, wire.id);
    assert.deepEqual(first.startAnchor, wire.startAnchor);
    assert.deepEqual(second.endAnchor, wire.endAnchor);
    assert.ok(first.height >= 6 - 1e-6 && second.height >= 6 - 1e-6);
    for (const id of result.ids) {
      const item = byId(result.scene, id);
      assert.equal(item.layer, wire.layer);
      assert.equal(item.drawingLayerId, 'feeders');
      assert.equal(item.groupId, wire.groupId);
    }
  }
  assert.deepEqual(scene, saved);
});

test('junction uses one shared center terminal and survives moving or splitting at a hand-routed bend', () => {
  const wire = route([0, 0], [120, 0], [120, 140], [10, 140]);
  const scene = sceneOf(wire);
  for (const [segment, ratio] of [[0, 1], [1, 0]]) {
    const result = split(scene, {kind: 'junction', segment, ratio});
    pinsMatch(result);
    const device = byId(result.scene, result.deviceId);
    assert.deepEqual([device.x, device.y, device.width, device.height], [215, 95, 10, 10]);
    const [first, second] = result.wireIds.map(id => byId(result.scene, id));
    assert.deepEqual(first.endAnchor, {elementId: device.id, terminal: 1});
    assert.deepEqual(second.startAnchor, first.endAnchor);
    assert.deepEqual([...world(first), ...world(second).slice(1)], world(wire));
    assert.ok(!Object.hasOwn(first, 'startAnchor') && !Object.hasOwn(second, 'endAnchor'));
    pinsMatch({...result, scene: moveElements(result.scene, [device.id], 15, 25, false)});
  }
  const result = split(scene, {kind: 'junction', segment: 1, ratio: .25});
  pinsMatch(result);
  assert.deepEqual(world(byId(result.scene, result.wireIds[0])).at(-1), {x: 220, y: 135});
});

test('splitting a reversed middle segment preserves both manually routed sides and wire style', () => {
  const wire = {...route([180, 40], [180, 220], [20, 220], [20, 80]), stroke: '#008080', strokeWidth: 4};
  const result = split(sceneOf(wire), {segment: 1, kind: 'drawiconSwitch'});
  pinsMatch(result);
  const [first, second] = result.wireIds.map(id => byId(result.scene, id));
  assert.deepEqual(world(first).slice(0, -1), world(wire).slice(0, 2));
  assert.deepEqual(world(second).slice(1), world(wire).slice(2));
  assert.equal(first.endAnchor.terminal, 0);
  assert.equal(second.startAnchor.terminal, 1);
  assert.ok(world(first).at(-1).x > world(second)[0].x);
  assert.equal(second.strokeWidth, 4);
  assert.equal(second.stroke, wire.stroke);
});

test('a loose existing two-pin device keeps identity, actual bindings, dimensions and its original group', () => {
  const device = {...createElement('breaker', 350, 320), width: 32, height: 58, rotation: 90,
    binding, bindingSlot: slot, statusBindings: {alarm: binding}, equipmentId: 'qf', placementStatus: 'manual',
    text: '101 QF', linkScreenId: 'detail', groupId: 'existing'};
  const wire = route([0, 0], [180, 0]);
  const scene = sceneOf(device, wire), saved = structuredClone(scene);
  const result = splitWire(scene, wire.id, {segment: 0, ratio: .5, deviceId: device.id});
  pinsMatch(result);
  assert.equal(result.deviceId, device.id);
  assert.equal(result.scene.elements.length, 3);
  assert.deepEqual(byId(result.scene, device.id), {...device, x: 174, y: 71});
  assert.equal(byId(result.scene, wire.id).endAnchor.terminal, 2);
  assert.throws(() => split(result.scene, {deviceId: device.id}), {code: 'DEVICE_CONNECTED'});
  assert.throws(() => split(scene, {kind: 'relay', deviceId: device.id}), {code: 'DEVICE_INVALID'});
  assert.throws(() => split(scene, {deviceId: 'missing'}), {code: 'DEVICE_INVALID'});
  assert.throws(() => split(sceneOf(device, route([0, 0], [60, 0])), {deviceId: device.id}), {code: 'SEGMENT_SHORT'});
  assert.deepEqual(scene, saved);
});

test('invalid segments, unsupported devices, data-bearing wires and conflicting positions are rejected atomically', () => {
  const wire = route([0, 0], [180, 0]), scene = sceneOf(wire), saved = structuredClone(scene);
  for (const extra of [{segment: -1}, {segment: 1}, {segment: .5}, {ratio: NaN}, {ratio: 2}, {ratio: -.1},
    {ratio: 0}, {ratio: 1, kind: 'junction'}, {kind: 'motor'}, {kind: 'wire'}]) assert.throws(() => split(scene, extra));
  for (const patch of [{binding}, {statusBindings: {trip: binding}}, {linkScreenId: 'other'}, {equipmentId: 'qf'},
    {bindingSlot: slot}, {text: '线路标注'}])
    assert.throws(() => split(sceneOf({...wire, ...patch})), {code: 'WIRE_HAS_DATA'});
  assert.throws(() => split(sceneOf({...wire, rotation: 90})), {code: 'WIRE_INVALID'});
  assert.throws(() => split(sceneOf(route([0, 0], [140, 90]))), {code: 'SEGMENT_DIAGONAL'});
  assert.throws(() => split(sceneOf(route([0, 0], [12, 0]))), {code: 'SEGMENT_SHORT'});
  assert.throws(() => split(sceneOf({...wire, y: 1})), {code: 'DEVICE_OUTSIDE'});
  assert.throws(() => split(sceneOf(wire, createElement('breaker', 170, 80))), {code: 'DEVICE_CONFLICT'});
  const crossing = {...route([90, -80], [90, 100]), id: 'other'};
  assert.throws(() => split(sceneOf(wire, crossing), {kind: 'junction'}), {code: 'DEVICE_CONFLICT'});
  const elbow = {...route([40, 100], [40, -60], [140, -60]), id: 'elbow'};
  pinsMatch(split(sceneOf(wire, elbow)));
  assert.deepEqual(scene, saved);
});

test('replacement families remap both pin indexes across libraries while retaining data and all geometry', () => {
  const breaker = {...createElement('breaker', 260, 240), rotation: 90, text: '101 QF', binding,
    statusBindings: {alarm: binding}, equipmentId: 'id', placementStatus: 'manual', bindingSlot: slot};
  const a = createElement('terminal', 450, 250), b = createElement('terminal', 40, 250);
  const incoming = {...createElement('wire'), ...connectPorts(a, 1, breaker, 1)};
  const outgoing = {...createElement('wire'), ...connectPorts(breaker, 2, b, 2)};
  const scene = sceneOf(breaker, a, b, incoming, outgoing), saved = structuredClone(scene);
  assert.ok(replacementKinds(breaker).includes('disconnector'));
  assert.deepEqual(replacementKinds(a), []);
  const changed = replaceDevice(scene, breaker.id, 'drawiconSwitch');
  assert.deepEqual(validateScene(changed), []);
  assert.deepEqual(byId(changed, breaker.id), {...breaker, kind: 'drawiconSwitch'});
  assert.deepEqual(byId(changed, incoming.id), {...incoming, endAnchor: {elementId: breaker.id, terminal: 0}});
  assert.deepEqual(byId(changed, outgoing.id), {...outgoing, startAnchor: {elementId: breaker.id, terminal: 1}});
  assert.deepEqual(replaceDevice(changed, breaker.id, 'breaker'), scene);
  for (const kind of ['transformer', 'motor', 'junction', 'drawiconBusTieSwitch'])
    assert.throws(() => replaceDevice(scene, breaker.id, kind), {code: 'DEVICE_INCOMPATIBLE'});
  assert.deepEqual(scene, saved);
});

test('locked or hidden layers protect devices, route edits and grouped siblings', () => {
  for (const mode of ['hidden', 'locked']) {
    const scene = createScene('p', 's', '出线', 'feeder');
    const wire = scene.elements.find(e => e.kind === 'wire'), breaker = scene.elements.find(e => e.kind === 'breaker');
    scene.drawingLayers[1][mode] = true;
    assert.throws(() => splitWire(scene, wire.id, {segment: 0, ratio: .5, kind: 'junction'}), {code: 'LAYER_LOCKED'});
    assert.throws(() => replaceDevice(scene, breaker.id, 'loadSwitch'), {code: 'LAYER_LOCKED'});
    delete breaker.groupId;
    delete breaker.drawingLayerId;
    assert.throws(() => replaceDevice(scene, breaker.id, 'drawiconSwitch'), {code: 'LAYER_LOCKED'});
    assert.deepEqual(validateScene(replaceDevice(scene, breaker.id, 'loadSwitch')), []);
  }
});

test('capacity accounting charges only one new element for a reused device', () => {
  const spare = createElement('fuse', 340, 310);
  const rest = Array.from({length: 1997}, () => createElement('text', 850, 500));
  const scene = sceneOf(route([0, 0], [200, 0]), spare, ...rest);
  assert.throws(() => split(scene), {code: 'ELEMENT_LIMIT'});
  const result = split(scene, {kind: 'fuse', deviceId: spare.id});
  assert.equal(result.scene.elements.length, 2000);
  pinsMatch(result);
});

test('a rotated bus blocks only its painted run, not the surrounding empty box', () => {
  const wire = route([0, 0], [180, 0]);
  const bus = {...createElement('busbar', 90, 96), width: 200, height: 8, rotation: 45};
  assert.throws(() => split(sceneOf(wire, bus)), {code: 'DEVICE_CONFLICT'});
  pinsMatch(split(sceneOf(wire, {...bus, x: 25, y: 156})));
});
