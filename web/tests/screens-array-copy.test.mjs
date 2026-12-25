import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {componentBindingSlots} from '../features/screens/components.mjs';
import {arrayCopy, defaultArrayOptions, previewArrayCopy} from '../features/screens/array-copy.mjs';
import {connectPorts} from '../features/screens/wiring.mjs';

const binding = pointId => ({nodeId: 'station', pointId, property: 'state', unit: '', decimals: 0, states: []});
function feeder() {
  const member = (id, kind, x, y, fields) => ({...createElement(kind, x, y), id, groupId: 'bay', ...fields});
  const bus = {...createElement('busbar', 20, 56), id: 'bus', width: 2400, height: 8};
  const breaker = member('qf', 'breaker', 60, 200, {width: 40, height: 60, binding: binding('position'),
    bindingSlot: {key: 'switch', label: '101 QF', property: 'state', unit: '', decimals: 0},
    statusBindings: {alarm: binding('alarm')}, linkScreenId: 'detail', equipmentId: 'equipment', placementStatus: 'manual'});
  const motor = member('load', 'motor', 48, 310, {binding: binding('load')});
  const text = (id, label, y) => member(id, 'text', 112, y, {text: label, width: 120, height: 23});
  return {...createScene('p', 's', '配电间隔'), width: 2500, elements: [bus,
    member('from', 'wire', 0, 0, connectPorts(bus, .025, breaker, 1)),
    member('to', 'wire', 0, 0, connectPorts(breaker, 2, motor, 1)), breaker, motor,
    text('isolate', '101 QS', 90), text('switch', '101 QF', 180), text('name', '101 · 动力 1#', 390),
    text('rating', '10 kV', 420)]};
}

const options = (scene, changes = {}) => ({...defaultArrayOptions(scene, ['qf']), dx: 200, dy: 0, ...changes});
const copy = (scene, changes) => arrayCopy(scene, ['qf'], options(scene, changes));

test('one selection expands to twelve independent intervals with matching labels and local wires', () => {
  const scene = feeder(), before = structuredClone(scene);
  assert.deepEqual(validateScene(scene), []);
  const result = copy(scene, {total: 12});
  assert.deepEqual(scene, before);
  assert.deepEqual(result.scene.elements.slice(0, before.elements.length), before.elements);
  assert.deepEqual(validateScene(result.scene), []);
  const added = result.scene.elements.slice(scene.elements.length);
  assert.equal(added.length, 11 * 8);
  assert.deepEqual(result.ids, added.map(e => e.id));
  const groups = [...new Set(added.map(e => e.groupId))];
  assert.equal(groups.length, 11);
  assert.ok(!groups.includes('bay'));
  for (const [i, group] of groups.entries()) {
    const [from, to, breaker, motor, ...labels] = added.filter(e => e.groupId === group);
    const code = 102 + i;
    assert.deepEqual(labels.map(e => e.text), [code + ' QS', code + ' QF', code + ' · 动力 1#', '10 kV']);
    assert.equal(breaker.x, 60 + (i + 1) * 200);
    assert.equal(breaker.bindingSlot.label, code + ' QF');
    assert.equal(breaker.bindingSlot.key, 'switch');
    assert.equal(componentBindingSlots(result.scene, [breaker.id]).length, 2);
    assert.ok(!Object.hasOwn(from, 'startAnchor'));
    assert.deepEqual(from.endAnchor, {elementId: breaker.id, terminal: 1});
    assert.deepEqual(to.startAnchor, {elementId: breaker.id, terminal: 2});
    assert.deepEqual(to.endAnchor, {elementId: motor.id, terminal: 1});
    for (const e of [breaker, motor]) for (const key of ['binding', 'statusBindings', 'linkScreenId', 'equipmentId', 'placementStatus'])
      assert.ok(!Object.hasOwn(e, key), key);
  }
});

test('first copy start, signed number step, padding and multiple source numbers are explicit', () => {
  const scene = feeder();
  scene.elements.find(e => e.id === 'name').text = '103 · 动力 1#';
  const config = defaultArrayOptions(scene, ['qf']);
  assert.equal(config.start, 104);
  assert.equal(config.step, 3);
  const plan = previewArrayCopy(scene, ['qf'], options(scene, {start: 20, step: -4, digits: 3, total: 3}));
  assert.deepEqual(plan.errors, []);
  assert.deepEqual(plan.rows.map(r => r.numbers), [['020', '022'], ['016', '018']]);
  assert.throws(() => copy(scene, {total: 3, step: 2}), /重复/);
  assert.throws(() => copy(scene, {total: 3, start: 1, step: -2}), /非负整数/);
});

test('no automatic inference on unlabelled selections, optional new label is counted and bounded', () => {
  const scene = feeder();
  const breaker = scene.elements.find(e => e.id === 'qf');
  delete breaker.groupId;
  scene.elements = [breaker];
  const base = options(scene);
  assert.equal(base.numbering, 'none');
  assert.equal(copy(scene).ids.length, 1);
  const result = copy(scene, {numbering: 'add', start: 8, digits: 3});
  assert.equal(result.ids.length, 2);
  assert.equal(result.scene.elements[2].text, '008');
  assert.equal(result.scene.elements[2].groupId, result.scene.elements[1].groupId);
  assert.deepEqual(validateScene(result.scene), []);
  assert.throws(() => copy({...scene, height: 265}, {numbering: 'add'}), /画布/);
  assert.throws(() => copy(scene, {numbering: 'add', total: 1001}), /2000/);
});

test('optional original bus projection honors direction, length and other occupied taps', () => {
  const scene = feeder();
  const result = copy(scene, {reconnectBus: true});
  assert.deepEqual(validateScene(result.scene), []);
  const from = result.scene.elements[scene.elements.length];
  assert.equal(from.startAnchor.elementId, 'bus');
  assert.ok(Math.abs(from.startAnchor.busRatio - 260 / 2400) < 1e-9);
  assert.throws(() => copy(scene, {reconnectBus: true, dx: 0, dy: 60}), /占用/);
  const [bus, wire] = scene.elements;
  bus.width = 100;
  wire.startAnchor.busRatio = .6;
  assert.throws(() => copy(scene, {reconnectBus: true}), /母线范围/);
  Object.assign(bus, {x: -120, y: 256, width: 400, rotation: 90});
  wire.startAnchor.busRatio = 0;
  const rotated = copy(scene, {reconnectBus: true, dx: 0, dy: 80});
  assert.deepEqual(validateScene(rotated.scene), []);
  assert.ok(Math.abs(rotated.scene.elements[scene.elements.length].startAnchor.busRatio - .2) < 1e-9);
  const internal = arrayCopy(scene, ['bus', 'qf'], options(scene, {dx: 200, reconnectBus: true}));
  const [copiedBus, tap] = internal.scene.elements.slice(scene.elements.length);
  assert.equal(tap.startAnchor.elementId, copiedBus.id);
  assert.equal(tap.startAnchor.busRatio, 0);
});

test('conflicting codes, including zero-padded aliases, and off-canvas copies are reported before any commit', () => {
  const scene = feeder();
  scene.elements.push({...createElement('text', 800, 50), text: '0102 · 其他'});
  const before = structuredClone(scene);
  const result = previewArrayCopy(scene, ['qf'], options(scene, {dx: 1500, total: 3}));
  assert.match(result.rows[0].issue, /重复/);
  assert.match(result.rows[1].issue, /画布/);
  assert.throws(() => copy(scene, {dx: 1500, total: 3}), {code: 'ARRAY_COPY_INVALID'});
  assert.deepEqual(scene, before);
});

test('invalid or oversized arrays, collector screens and stale selection cannot be applied', () => {
  const scene = feeder();
  for (const change of [{total: 1}, {total: 2.5}, {total: 300}, {total: Infinity}, {dx: NaN}, {dx: 0, dy: 0},
    {dx: -200}, {start: 101}, {step: 0}, {step: .5}, {digits: 0}, {digits: 13}, {numbering: 'none'}])
    assert.throws(() => copy(scene, change), {code: 'ARRAY_COPY_INVALID'});
  assert.throws(() => arrayCopy({...scene, collector: {}}, ['qf']), /集电线路/);
  assert.throws(() => arrayCopy(scene, ['missing']), /请选择/);
  assert.throws(() => arrayCopy(scene, []), /请选择/);
});

test('same slot names from separate source groups do not merge when one new interval is created', () => {
  const scene = feeder(), qf = scene.elements.find(e => e.id === 'qf');
  scene.elements.push({...qf, id: 'second', groupId: 'other', x: 120});
  const result = arrayCopy(scene, ['qf', 'second'], options(scene));
  const newSwitches = result.scene.elements.slice(scene.elements.length).filter(e => e.kind === 'breaker');
  assert.notEqual(newSwitches[0].bindingSlot.key, newSwitches[1].bindingSlot.key);
  assert.equal(componentBindingSlots(result.scene, [newSwitches[0].id]).length, 3);
});

test('copying preserves each source layer and keeps the scene resource table', () => {
  const scene = feeder();
  scene.drawingLayers = [{id: 'base', name: '默认层', hidden: false, locked: false},
    {id: 'labels', name: '编号层', hidden: false, locked: false}];
  for (const e of scene.elements) if (e.kind === 'text') e.drawingLayerId = 'labels';
  const result = copy(scene);
  const added = result.scene.elements.slice(scene.elements.length);
  for (const e of added) assert.equal(e.drawingLayerId, e.kind === 'text' ? 'labels' : undefined);
  assert.deepEqual(result.scene.drawingLayers, scene.drawingLayers);
  assert.equal(result.scene.resources, scene.resources);
  scene.drawingLayers[1].locked = true;
  assert.throws(() => copy(scene), /解锁/);
});
