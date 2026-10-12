import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, validateScene, collectBindings} from '../features/screens/model.mjs';
import {monitoringSymbols} from '../features/screens/monitoring-catalog.mjs';
import {defaultElementBinding, updateMonitoringProperty} from '../features/screens/monitoring-editor.mjs';
import {resizeElement} from '../features/screens/geometry.mjs';
import {drawiconTerminalPositions, monitoringTerminalPositions, nearestDrawiconTerminal} from '../features/screens/drawicon-geometry.mjs';
import {builtInComponents, componentBindingSlots, instantiateComponent, applyComponentBindings,
  captureComponent, validateComponent} from '../features/screens/components.mjs';
import {serializeSelection, pasteSelection} from '../features/screens/editing.mjs';

const sceneWith = (...elements) => ({...createScene('project-1', 'screen-1', '监控图元编辑验证', 'blank'), elements});
const point = {pointId: 'visible-point', nodes: ['visible-node'], unit: 'kV'};
const close = (a, b) => assert.ok(Math.abs(a - b) < 1e-7, `${a} ≈ ${b}`);

test('monitoring defaults bind flows/meters as values and markers/nodes/geometry as neutral states', () => {
  for (const symbol of monitoringSymbols) {
    const element = createElement(symbol.kind);
    const binding = defaultElementBinding(element, point, 'visible-node');
    assert.equal(binding.property, symbol.bindingProperty);
    assert.equal(binding.pointId, point.pointId);
    assert.equal(binding.nodeId, 'visible-node');
    if (binding.property === 'value') assert.deepEqual(binding.states, []);
    else assert.deepEqual(binding.states.map(state => state.label), ['是', '否', '是', '否']);
    assert.equal(Object.hasOwn(element, 'binding'), false);
  }
  for (const kind of ['breaker', 'drawiconSwitch', 'isoCircuitBreaker']) {
    const element = {...createElement(kind), bindingSlot: {key: 'breaker', label: '开关', property: 'state', unit: '', decimals: 0}};
    assert.equal(defaultElementBinding(element, point, 'visible-node').states[0].label, '合闸');
  }
  assert.equal(defaultElementBinding(createElement('isoCoolingFan'), point, 'visible-node').states[0].label, '是');
});

test('monitoring property edits affect only eligible selected kinds and remain atomic when invalid', () => {
  const meter = createElement('thermometer'), flow = createElement('flowLine'), label = createElement('text');
  const scene = sceneWith(meter, flow, label), before = structuredClone(scene), ids = scene.elements.map(element => element.id);
  const direction = updateMonitoringProperty(scene, ids, 'flow', {mode: 'reverse', animated: false});
  assert.deepEqual(direction.elements[1].flow, {mode: 'reverse', animated: false});
  assert.equal(Object.hasOwn(direction.elements[0], 'flow'), false);
  assert.equal(direction.elements[2], label);
  const widened = updateMonitoringProperty(scene, ids, 'range', {minimum: -30, maximum: 140});
  assert.deepEqual(widened.elements[0].range, {minimum: -30, maximum: 140});
  assert.equal(Object.hasOwn(widened.elements[1], 'range'), false);
  const noZones = updateMonitoringProperty(scene, [meter.id], 'zones', null);
  assert.equal(Object.hasOwn(noZones.elements[0], 'zones'), false);
  for (const [key, value] of [['flow', {mode: 'script', animated: true}], ['zones', {warning: 101, danger: 90}],
    ['range', {minimum: 1, maximum: 0}], ['range', {minimum: 0, maximum: 50}]]) {
    assert.throws(() => updateMonitoringProperty(scene, ids, key, value), RangeError);
    assert.deepEqual(scene, before);
  }
});

test('polygon resizing scales every vertex and keeps the scene valid while rotated resizing stays disabled', () => {
  const polygon = createElement('polygon', 50, 80), scene = sceneWith(polygon), before = structuredClone(scene);
  for (const handle of ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w']) {
    const changed = resizeElement(scene, polygon.id, handle, 25, 10, false), result = changed.elements[0];
    result.points.forEach((point, index) => {
      close(point.x, polygon.points[index].x * result.width / polygon.width);
      close(point.y, polygon.points[index].y * result.height / polygon.height);
    });
    assert.deepEqual(validateScene(changed), [], handle);
  }
  assert.deepEqual(scene, before);
  const rotated = sceneWith({...polygon, rotation: 90});
  assert.equal(resizeElement(rotated, polygon.id, 'se', 40, 40, false), rotated);
  assert.throws(() => updateMonitoringProperty(scene, [polygon.id], 'points', polygon.points.slice(0, 2)), RangeError);
  assert.throws(() => updateMonitoringProperty(scene, [polygon.id], 'points', [...polygon.points, {x: polygon.width + 1, y: 1}]), RangeError);
});

test('fractional polygon resize keeps right and bottom vertices inside strict save bounds', () => {
  const previous = 4469.195429698479, next = 8157.50432785681;
  // This value used to round one ULP above the new width and made an otherwise valid edit unsaveable.
  assert.ok(previous * next / previous > next);
  const polygon = {...createElement('polygon', 0, 0), width: previous, height: previous,
    points: [{x: 0, y: 0}, {x: previous, y: 0}, {x: previous, y: previous}, {x: 0, y: previous}]};
  const original = sceneWith(polygon), before = structuredClone(original);
  const changed = resizeElement(original, polygon.id, 'se', next - previous, next - previous, false);
  const resized = changed.elements[0];
  assert.equal(resized.width, next); assert.equal(resized.height, next);
  assert.deepEqual(resized.points, [{x: 0, y: 0}, {x: next, y: 0}, {x: next, y: next}, {x: 0, y: next}]);
  assert.deepEqual(validateScene(JSON.parse(JSON.stringify(changed))), []);
  assert.deepEqual(original, before);
});

test('new connection terminals rotate about each box center and use the existing twelve-unit snap radius', () => {
  for (const [kind, count] of [['arrowLine', 2], ['flowLine', 2], ['feederLine', 2], ['tieLine', 3],
    ['stationNode', 4], ['deviceNode', 4], ['bayNode', 4]]) {
    const element = {...createElement(kind, 100, 200), width: 180, height: 100, rotation: 90};
    const terminals = monitoringTerminalPositions(element);
    assert.equal(terminals.length, count);
    assert.deepEqual(drawiconTerminalPositions(element), terminals);
    assert.deepEqual(terminals.map(terminal => terminal.number), Array.from({length: count}, (_, index) => index + 1));
    const t = terminals[0], scene = sceneWith(element);
    assert.equal(nearestDrawiconTerminal(scene, {x: t.x + 11, y: t.y}).elementId, element.id);
    assert.equal(nearestDrawiconTerminal(scene, {x: t.x + 13, y: t.y}), null);
    assert.deepEqual(collectBindings(scene), []);
    assert.deepEqual(monitoringTerminalPositions({...element, rotation: NaN}), []);
  }
  const flow = {...createElement('flowLine', 100, 200), width: 180, height: 100, rotation: 90};
  const endpoints = drawiconTerminalPositions(flow);
  close(endpoints[0].x, 190); close(endpoints[0].y, 160);
  close(endpoints[1].x, 190); close(endpoints[1].y, 340);
});

test('the three-phase table has six independently authorized slots with phase units preserved', () => {
  const source = builtInComponents.find(component => component.id === 'component-three-phase-measurements');
  const placed = instantiateComponent(sceneWith(), source, 40, 60), ids = placed.elements.map(element => element.id);
  const slots = componentBindingSlots(placed, [ids[0]]);
  assert.deepEqual(slots.map(slot => slot.key), ['voltage-a', 'current-a', 'voltage-b', 'current-b', 'voltage-c', 'current-c']);
  const choices = slots.map(slot => ({pointId: `point-${slot.key}`, nodes: ['node-1']}));
  const assignments = Object.fromEntries(slots.map(slot => [slot.key, {pointId: `point-${slot.key}`, nodeId: 'node-1'}]));
  const bound = applyComponentBindings(placed, [ids[0]], assignments, choices);
  assert.equal(collectBindings(bound).length, 6);
  for (const element of bound.elements.filter(element => element.bindingSlot)) {
    assert.equal(element.binding.property, 'value');
    assert.equal(element.binding.unit, element.bindingSlot.key.startsWith('voltage') ? 'kV' : 'A');
    assert.equal(element.binding.pointId, `point-${element.bindingSlot.key}`);
  }
  assert.deepEqual(collectBindings(placed), []);
  const forged = {...assignments, 'current-c': {pointId: 'hidden-point', nodeId: 'node-1'}};
  assert.throws(() => applyComponentBindings(placed, [ids[0]], forged, choices), /授权的点目录/);
});

test('four feeder comparisons share one scale with independent slots and no synthetic readings', () => {
  const source = builtInComponents.find(component => component.id === 'component-feeder-comparison');
  const columns = source.elements.filter(element => element.kind === 'comparisonColumn');
  assert.equal(columns.length, 4);
  assert.equal(new Set(columns.map(element => element.bindingSlot.key)).size, 4);
  for (const column of columns) {
    assert.deepEqual(column.range, {minimum: 0, maximum: 100});
    assert.equal(column.bindingSlot.unit, '%');
    assert.equal(column.text, '— %');
    assert.equal(Object.hasOwn(column, 'binding'), false);
  }
  const placed = instantiateComponent(sceneWith(), source, 20, 30);
  const captured = captureComponent(placed, [placed.elements[0].id], '我的回路对比');
  assert.deepEqual(validateComponent(captured), []);
  assert.equal(captured.elements.filter(element => element.kind === 'comparisonColumn').length, 4);
});

test('new template geometry and typed fields survive capture and clipboard placement without navigation or point leakage', () => {
  const ids = ['component-network-overview', 'component-transformer-temperature', 'component-water-level-flow'];
  for (const id of ids) {
    const source = builtInComponents.find(component => component.id === id);
    assert.deepEqual(validateComponent(source), []);
    const placed = instantiateComponent(sceneWith(), source, 25, 50);
    assert.deepEqual(collectBindings(placed), []);
    assert.ok(placed.elements.every(element => !Object.hasOwn(element, 'linkScreenId')));
    const snippet = serializeSelection(placed, [placed.elements[0].id]);
    const pasted = pasteSelection(sceneWith(), snippet, 250, 300);
    assert.deepEqual(validateScene(pasted.scene), []);
    const captured = captureComponent(pasted.scene, pasted.ids, '自定义监控单元');
    assert.deepEqual(validateComponent(captured), []);
    const originalTyped = source.elements.filter(element => ['thermometer', 'dialGauge', 'liquidLevel', 'flowLine', 'tieLine'].includes(element.kind));
    for (const original of originalTyped) {
      const copy = captured.elements.find(element => element.kind === original.kind);
      for (const key of ['flow', 'range', 'zones', 'rotation']) assert.deepEqual(copy[key], original[key]);
    }
  }
});
