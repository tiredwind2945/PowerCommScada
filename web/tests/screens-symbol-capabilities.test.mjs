import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {kinds, createElement, createScene, validateScene, duplicateElements, displayState} from '../features/screens/model.mjs';
import {selectedElementIds, selectionBounds} from '../features/screens/geometry.mjs';
import {serializeSelection, pasteSelection, ScreenEditError} from '../features/screens/editing.mjs';
import {captureComponent, instantiateComponent, templateToScene, validateComponent} from '../features/screens/components.mjs';
import {updateMonitoringProperty} from '../features/screens/monitoring-editor.mjs';
import {isometricSymbols} from '../features/screens/isometric/catalog.mjs';
import {stationSymbols} from '../features/screens/station/catalog.mjs';
import {getSymbolCapabilities, selectionCapabilities, canEditElementProperty} from '../features/screens/symbol-capabilities.mjs';
import {updateElementProperty} from '../features/screens/property-editing.mjs';

const fixedKinds = [...isometricSymbols.map(symbol => symbol.kind),
  ...stationSymbols.filter(symbol => symbol.category === 'fire').map(symbol => symbol.kind), 'image'];
const fixedSet = new Set(fixedKinds);
const png = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/l9sAAAAASUVORK5CYII=';
const resource = {id: 'image-test', mediaType: 'image/png', dataBase64: png,
  sha256: createHash('sha256').update(Buffer.from(png, 'base64')).digest('hex')};
const sceneWith = (...elements) => ({...createScene('project', 'screen', '图元编辑能力'), elements,
  resources: elements.some(element => element.kind === 'image') ? [structuredClone(resource)] : []});
const elementOf = kind => ({...createElement(kind, 80, 120),
  ...(kind === 'image' ? {resourceId: resource.id} : {})});
const failWith = (action, code) => assert.throws(action,
  error => error instanceof ScreenEditError && error.code === code);
const binding = {nodeId: 'node-1', pointId: 'state-1', property: 'state', unit: '', decimals: 0,
  states: [{value: 'detected', color: '#dc2626', label: '触发', meaning: 'active'}]};
const appearance = element => [element.kind, element.width, element.height, element.rotation,
  element.stroke, element.fill, element.strokeWidth, element.text];
const near = (a, b) => assert.ok(Math.abs(a - b) < 1e-7, `${a} ≈ ${b}`);

test('all 170 built-in kinds belong to one editing class, including exactly 49 fixed illustrations and images', () => {
  assert.equal(kinds.length, 170);
  assert.equal(new Set(kinds.map(item => item.kind)).size, 170);
  assert.equal(fixedKinds.length, 49);
  assert.equal(fixedSet.size, 49);
  assert.equal(isometricSymbols.length, 40);
  assert.equal(stationSymbols.filter(symbol => symbol.category === 'fire').length, 8);
  for (const {kind} of kinds) {
    const element = elementOf(kind), expectedFixed = fixedSet.has(kind);
    const policy = getSymbolCapabilities(kind);
    assert.deepEqual(getSymbolCapabilities(element), policy, kind);
    assert.equal(Object.isFrozen(policy), true, kind);
    assert.equal(policy.appearance, expectedFixed ? 'complex' : 'simple', kind);
    assert.equal(policy.colorEditable, !expectedFixed, kind);
    assert.equal(policy.lineWidthEditable, !expectedFixed, kind);
    assert.equal(policy.rotationEditable, !expectedFixed, kind);
    assert.equal(policy.aspectLocked, expectedFixed, kind);
    assert.deepEqual(validateScene(sceneWith(element)), [], kind);
  }
});

test('capabilities come from the built-in kind and mixed selections offer only common appearance controls', () => {
  const simple = elementOf('breaker'), complex = elementOf('scSmokeDetector');
  assert.deepEqual(selectionCapabilities([]), {appearance: null, colorEditable: false,
    lineWidthEditable: false, rotationEditable: false, aspectLocked: false});
  assert.deepEqual(selectionCapabilities([simple, complex]), {appearance: 'mixed', colorEditable: false,
    lineWidthEditable: false, rotationEditable: false, aspectLocked: true});
  assert.equal(selectionCapabilities([simple, elementOf('thermometer')]).colorEditable, true);
  assert.equal(selectionCapabilities([complex, elementOf('image')]).appearance, 'complex');
  assert.equal(getSymbolCapabilities({...complex, colorEditable: true, aspectLocked: false}).colorEditable, false);
  assert.equal(canEditElementProperty(complex, 'fill', '#aabbcc'), false);
  assert.equal(canEditElementProperty(complex, 'rotation', 0), true);
  assert.equal(canEditElementProperty(simple, 'rotation', 45), true);
  const forged = sceneWith({...complex, editingCapabilities: {colorEditable: true}});
  assert.ok(validateScene(forged).length > 0, 'scene imports cannot inject editing policy');
  failWith(() => updateElementProperty(forged, [complex.id], 'fill', '#aabbcc'), 'SCENE_INVALID');
});

test('all 49 complex kinds reject colour, transparency, line width and new rotation atomically while legacy rotation can recover to zero', () => {
  for (const kind of fixedKinds) {
    const element = {...elementOf(kind), fill: '#123456', stroke: '#abcdef', strokeWidth: 3, rotation: 31};
    const scene = sceneWith(element), before = structuredClone(scene);
    for (const [key, value] of [['fill', '#fedcba'], ['fill', 'none'], ['stroke', '#654321'],
      ['stroke', 'none'], ['strokeWidth', 5], ['rotation', 45], ['rotation', -360], ['rotation', 360]]) {
      failWith(() => updateElementProperty(scene, [element.id], key, value), 'PROPERTY_LOCKED');
      assert.deepEqual(scene, before, `${kind}/${key}: failed operation leaves old appearance and geometry intact`);
    }
    const recovered = updateElementProperty(scene, [element.id], 'rotation', 0);
    assert.equal(recovered.elements[0].rotation, 0, kind);
    assert.deepEqual({...recovered.elements[0], rotation: 31}, element, kind);
    assert.deepEqual(scene, before, `${kind}: recovery is immutable`);
  }
});

test('mixed selection and whole selected groups refuse protected edits without partially changing simple members', () => {
  const simple = {...elementOf('rectangle'), groupId: 'device'},
    fixed = {...elementOf('scFirePanel'), groupId: 'device'}, unrelated = elementOf('breaker');
  const scene = sceneWith(simple, fixed, unrelated), before = structuredClone(scene);
  assert.deepEqual(selectedElementIds(scene, [simple.id]), [simple.id, fixed.id]);
  const wholeGroup = selectedElementIds(scene, [simple.id]);
  for (const ids of [wholeGroup, [...wholeGroup, unrelated.id], [unrelated.id, fixed.id]])
    for (const [key, value] of [['fill', '#112233'], ['stroke', '#445566'], ['strokeWidth', 4], ['rotation', 90]]) {
      failWith(() => updateElementProperty(scene, ids, key, value), 'PROPERTY_LOCKED');
      assert.deepEqual(scene, before, `${key}: no simple member is changed before the locked member rejects`);
    }
  const moved = updateElementProperty(scene, wholeGroup, 'x', 250);
  assert.equal(moved.elements[0].x, 250);
  assert.equal(moved.elements[1].x, 250);
  assert.deepEqual(moved.elements[2], unrelated);
  assert.deepEqual(scene, before);
});

test('explicit selection of a simple member within a mixed component keeps its separate style and binding controls', () => {
  const label = {...elementOf('text'), groupId: 'mixed-component'},
    fixed = {...elementOf('scFirePanel'), groupId: 'mixed-component'};
  const scene = sceneWith(label, fixed), before = structuredClone(scene);
  let edited = updateElementProperty(scene, [label.id], 'stroke', '#112233');
  edited = updateElementProperty(edited, [label.id], 'binding', binding);
  assert.equal(edited.elements[0].stroke, '#112233');
  assert.deepEqual(edited.elements[0].binding, binding);
  assert.deepEqual(edited.elements[1], fixed, 'Alt selection does not edit or unlock the illustration');
  assert.deepEqual(scene, before);
});

test('all 121 simple kinds keep editable colours, line width and rotation', () => {
  for (const {kind} of kinds.filter(item => !fixedSet.has(item.kind))) {
    const element = elementOf(kind), scene = sceneWith(element), before = structuredClone(scene);
    let result = scene;
    for (const [key, value] of [['fill', '#112233'], ['stroke', '#445566'], ['strokeWidth', 4], ['rotation', 23]])
      result = updateElementProperty(result, [element.id], key, value);
    assert.deepEqual([result.elements[0].fill, result.elements[0].stroke,
      result.elements[0].strokeWidth, result.elements[0].rotation], ['#112233', '#445566', 4, 23], kind);
    assert.deepEqual(validateScene(result), [], kind);
    assert.deepEqual(scene, before, kind);
  }
});

test('fixed-device layout, labels and live bindings remain editable without changing the device palette or runtime quality rules', () => {
  const original = {...elementOf('scSmokeDetector'), fill: '#123456', stroke: '#abcdef', strokeWidth: 3};
  let scene = sceneWith(original);
  for (const [key, value] of [['x', 150], ['y', 250], ['layer', 12], ['text', '1号探测器'],
    ['binding', binding], ['linkScreenId', 'fire-monitor']])
    scene = updateElementProperty(scene, [original.id], key, value);
  const changed = scene.elements[0];
  assert.deepEqual([changed.fill, changed.stroke, changed.strokeWidth], [original.fill, original.stroke, original.strokeWidth]);
  assert.equal(changed.text, '1号探测器');
  assert.equal(changed.linkScreenId, 'fire-monitor');
  assert.deepEqual(changed.binding, binding);
  assert.deepEqual(validateScene(scene), []);
  const reading = {availability: 'current', point: {value: {kind: 'enumeration', code: 'detected'},
    quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false},
    sourceTime: {seconds: '123', nanos: 456}, receivedTime: {seconds: '124', nanos: 789}}};
  assert.equal(displayState(changed, reading).color, '#dc2626');
  assert.equal(displayState(changed, reading).text, '触发');
  const bad = {...reading, point: {...reading.point, quality: {...reading.point.quality, validity: 'bad'}}};
  assert.equal(displayState(changed, bad).color, '#64748b');
  assert.equal(displayState(changed, bad).status, 'bad');
  assert.deepEqual(displayState(changed, bad).sourceTime, reading.point.sourceTime);
  assert.equal(displayState(changed, reading, false).status, 'unknown');
});

test('numeric width and height edits keep fixed artwork proportional without moving its configured origin', () => {
  for (const kind of fixedKinds) {
    const element = {...elementOf(kind), width: 160, height: 90}, scene = sceneWith(element);
    for (const [key, value] of [['width', 320], ['height', 180]]) {
      const changed = updateElementProperty(scene, [element.id], key, value).elements[0];
      assert.deepEqual([changed.x, changed.y, changed.width, changed.height], [element.x, element.y, 320, 180], `${kind}/${key}`);
      assert.deepEqual(scene.elements[0], element, `${kind}: original remains intact`);
    }
  }
  const fixed = elementOf('scSmokeDetector'), rotated = {...elementOf('rectangle'), rotation: 30};
  const scene = sceneWith(fixed, rotated), before = structuredClone(scene);
  failWith(() => updateElementProperty(scene, [fixed.id, rotated.id], 'width', 300), 'ROTATED_RESIZE_UNSUPPORTED');
  assert.deepEqual(scene, before, 'mixed resize fails before changing any member');
});

test('meter business settings retain ranges, thresholds, units, precision and binding independently of colour class', () => {
  const meter = elementOf('thermometer');
  let scene = sceneWith(meter);
  scene = updateMonitoringProperty(scene, [meter.id], 'range', {minimum: -50, maximum: 200});
  scene = updateMonitoringProperty(scene, [meter.id], 'zones', {warning: 120, danger: 160});
  scene = updateElementProperty(scene, [meter.id], 'binding', {...binding, property: 'value', unit: '°C', decimals: 3, states: []});
  scene = updateElementProperty(scene, [meter.id], 'fill', '#fef3c7');
  assert.deepEqual(scene.elements[0].range, {minimum: -50, maximum: 200});
  assert.deepEqual(scene.elements[0].zones, {warning: 120, danger: 160});
  assert.equal(scene.elements[0].binding.unit, '°C');
  assert.equal(scene.elements[0].binding.decimals, 3);
  assert.equal(scene.elements[0].fill, '#fef3c7');
  assert.deepEqual(validateScene(scene), []);
});

test('JSON reload, duplicate, clipboard and component round trips retain every complex kind and its saved custom appearance', () => {
  const originals = fixedKinds.map((kind, index) => ({...elementOf(kind), x: 80 + index * 24.25,
    y: 120 + index * 11.5, fill: '#123456', stroke: '#abcdef', strokeWidth: 3, rotation: 31,
    text: `旧样式${index + 1}`, binding: structuredClone(binding), linkScreenId: 'fire-monitor'}));
  const source = sceneWith(...originals), before = structuredClone(source);
  const reloaded = JSON.parse(JSON.stringify(source));
  assert.deepEqual(reloaded, source);
  assert.deepEqual(validateScene(reloaded), []);
  const ids = originals.map(element => element.id), duplicate = duplicateElements(reloaded, ids);
  const duplicated = duplicate.elements.slice(originals.length);
  assert.equal(duplicated.length, 49);
  duplicated.forEach((element, index) => {
    assert.deepEqual(appearance(element), appearance(originals[index]));
    near(element.x, originals[index].x + source.gridSize * 2);
    near(element.y, originals[index].y + source.gridSize * 2);
    assert.notEqual(element.id, originals[index].id);
  });
  const snippet = serializeSelection(source, ids);
  snippet.elements.forEach((element, index) => {
    assert.deepEqual(appearance(element), appearance(originals[index]));
    assert.equal(element.x, originals[index].x);
    assert.equal(element.y, originals[index].y);
    assert.equal(Object.hasOwn(element, 'binding'), false);
    assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
  });
  const pasted = pasteSelection(createScene('target-project', 'target-screen', '粘贴'), JSON.stringify(snippet), 400, 500);
  const sourceBox = selectionBounds(source, ids);
  pasted.scene.elements.forEach((element, index) => {
    assert.deepEqual(appearance(element), appearance(originals[index]));
    near(element.x - originals[index].x, 400 - sourceBox.left);
    near(element.y - originals[index].y, 500 - sourceBox.top);
  });
  const component = captureComponent(source, ids, '旧样式设备');
  assert.deepEqual(validateComponent(component), []);
  assert.deepEqual(validateScene(templateToScene(component)), []);
  component.elements.forEach((element, index) => {
    assert.deepEqual(appearance(element), appearance(originals[index]));
    near(element.x, originals[index].x - sourceBox.left);
    near(element.y, originals[index].y - sourceBox.top);
    assert.equal(Object.hasOwn(element, 'binding'), false);
    assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
  });
  const placed = instantiateComponent(createScene('target-project', 'target-screen', '实例'),
    JSON.parse(JSON.stringify(component)), 600, 700);
  placed.elements.forEach((element, index) => assert.deepEqual(appearance(element), appearance(originals[index])));
  assert.deepEqual(validateScene(placed), []);
  assert.equal(placed.resources.length, 1);
  assert.notEqual(placed.resources[0].id, resource.id);
  assert.deepEqual(source, before, 'every reversible export and placement leaves the saved source untouched');
});

test('unknown fields, unknown kinds and invalid selections cannot bypass the property editor', () => {
  const element = elementOf('breaker'), scene = sceneWith(element), before = structuredClone(scene);
  failWith(() => updateElementProperty(scene, [element.id], 'kind', 'rectangle'), 'PROPERTY_INVALID');
  failWith(() => updateElementProperty(scene, ['missing'], 'stroke', '#112233'), 'SELECTION_INVALID');
  failWith(() => updateElementProperty(sceneWith({...element, kind: 'unknown'}), [element.id], 'fill', '#112233'), 'SCENE_INVALID');
  assert.deepEqual(scene, before);
});

test('gradient edits clone their value and restore solid fill by deleting the optional field', () => {
  for (const kind of ['rectangle', 'roundRectangle', 'polygon', 'ellipse']) {
    const element = elementOf(kind), scene = sceneWith(element), before = structuredClone(scene);
    const gradient = {direction: 'vertical', from: '#16457b', to: '#0b1630'};
    const applied = updateElementProperty(scene, [element.id], 'fillGradient', gradient);
    assert.deepEqual(applied.elements[0].fillGradient, gradient);
    gradient.to = '#ffffff';
    assert.equal(applied.elements[0].fillGradient.to, '#0b1630', `${kind}: input object is detached`);
    const solid = updateElementProperty(applied, [element.id], 'fillGradient', undefined);
    assert.equal(Object.hasOwn(solid.elements[0], 'fillGradient'), false);
    assert.equal(solid.elements[0].fill, element.fill, `${kind}: existing solid fallback is retained`);
    assert.deepEqual(scene, before, kind);
  }
});

test('ordinary fill replaces a gradient while geometry, outlines and labels preserve it', () => {
  const gradient = {direction: 'horizontal', from: '#16457b', to: '#0b1630'};
  const element = {...elementOf('rectangle'), fillGradient: gradient}, other = {...elementOf('ellipse'), fillGradient: gradient};
  const scene = sceneWith(element, other), before = structuredClone(scene);
  for (const [key, value] of [['stroke', '#64748b'], ['text', '标题'], ['x', 330], ['width', 280]]) {
    const result = updateElementProperty(scene, [element.id], key, value);
    assert.deepEqual(result.elements[0].fillGradient, gradient, key);
    assert.deepEqual(result.elements[1], other);
  }
  for (const fill of ['#f1f5f9', 'none']) {
    const result = updateElementProperty(scene, [element.id], 'fill', fill);
    assert.equal(result.elements[0].fill, fill);
    assert.equal(Object.hasOwn(result.elements[0], 'fillGradient'), false);
    assert.deepEqual(result.elements[1], other, 'unselected gradient is retained');
  }
  assert.deepEqual(scene, before);
});

test('gradients reject unsupported mixed selections and invalid values without partial edits', () => {
  const rectangle = elementOf('rectangle'), text = elementOf('text'), fixed = elementOf('scFirePanel');
  const scene = sceneWith(rectangle, text, fixed), before = structuredClone(scene);
  const gradient = {direction: 'diagonal', from: '#16457b', to: '#0b1630'};
  for (const unsupported of [text, fixed]) {
    assert.equal(canEditElementProperty(unsupported, 'fillGradient', gradient), false);
    failWith(() => updateElementProperty(scene, [rectangle.id, unsupported.id], 'fillGradient', gradient), 'PROPERTY_LOCKED');
  }
  for (const invalid of [null, {...gradient, direction: 'radial'}, {...gradient, from: 'none'}, {...gradient, to: '#123'}, {...gradient, extra: true}])
    failWith(() => updateElementProperty(scene, [rectangle.id], 'fillGradient', invalid), 'SCENE_INVALID');
  assert.deepEqual(scene, before);
});
