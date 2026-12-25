import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {createElement, createScene, validateScene, collectBindings, createHistory, commit, undo} from '../features/screens/model.mjs';
import {elementBounds, selectionBounds} from '../features/screens/geometry.mjs';
import {ScreenEditError} from '../features/screens/editing.mjs';
import {applyComponentBindings, builtInComponents, captureComponent, componentBindingSlots,
  instantiateComponent, templateToScene, validateComponent, validateComponentTemplates} from '../features/screens/components.mjs';

const scene = () => createScene('project-1', 'screen-1', '组件测试');
const slot = (key = 'temperature', extra = {}) => ({key, label: '温度', property: 'value', unit: '°C', decimals: 1, ...extra});
const binding = (extra = {}) => ({pointId: 'point-live', nodeId: 'node-live', property: 'value', unit: '°C', decimals: 1, states: [], ...extra});
const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/l9sAAAAASUVORK5CYII=', 'base64');
const imageResource = (id = 'image-1', bytes = png) => ({id, mediaType: 'image/png',
  sha256: createHash('sha256').update(bytes).digest('hex'), dataBase64: bytes.toString('base64')});
const equalNear = (a, b) => assert.ok(Math.abs(a - b) < 1e-8, `${a} != ${b}`);
const template = (elements = [{...createElement('value', 0, 0), bindingSlot: slot()}], resources = []) =>
  ({schemaVersion: 1, id: 'test-component', name: '测试组件', width: 200, height: 120, elements, resources});
const choices = [{pointId: 'temperature-1', nodes: ['node-1']}, {pointId: 'humidity-1', nodes: ['node-1']}];
const insertedIds = (before, after) => { const ids = new Set(before.elements.map(e => e.id)); return after.elements.filter(e => !ids.has(e.id)).map(e => e.id); };

test('built-in components are immutable, valid static definitions with usable typed slots and no live identities', () => {
  assert.equal(builtInComponents.length, 20);
  assert.equal(new Set(builtInComponents.map(component => component.id)).size, builtInComponents.length);
  const drawnKinds = new Set();
  for (const component of builtInComponents) {
    assert.equal(Object.isFrozen(component), true);
    assert.deepEqual(validateComponent(component), [], component.name);
    const preview = templateToScene(component);
    assert.deepEqual(validateScene(preview), []);
    assert.ok(preview.width >= 100 && preview.height >= 100);
    assert.deepEqual(collectBindings(preview), []);
    assert.equal(Object.hasOwn(preview, 'componentTemplates'), false);
    for (const element of preview.elements) {
      drawnKinds.add(element.kind);
      assert.equal(Object.hasOwn(element, 'binding'), false);
      assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
      if (element.kind === 'value') assert.match(element.text, /^—/, 'unbound measurements use placeholders');
      if (element.kind === 'text' && element.bindingSlot?.property === 'state') assert.equal(element.text, '待绑定');
    }
    preview.elements[0].text = 'changed';
    assert.notEqual(component.elements[0].text, 'changed');
  }
  for (const kind of ['bar', 'gauge', 'trend', 'indicator', 'motor', 'drawiconSwitch']) assert.ok(drawnKinds.has(kind));
  assert.deepEqual(validateComponentTemplates(builtInComponents), []);
});

test('capture includes whole selected groups, keeps exact rotated and wire geometry, and closes selected image resources', () => {
  const original = scene();
  const rotated = {...createElement('rectangle', 145.25, 210.5), width: 90, height: 42, rotation: 31, groupId: 'group-a'};
  const wire = {...createElement('wire', 211.75, 290.25), points: [{x: -37.75, y: 1.25}, {x: 42.5, y: 1.25}, {x: 42.5, y: -39.5}], groupId: 'group-a'};
  const image = {...createElement('image', 255.5, 215.75), width: 30, height: 30, resourceId: 'image-used', groupId: 'group-a'};
  original.elements = [rotated, wire, image, createElement('text', 800, 400)];
  original.resources = [imageResource('image-used'), imageResource('image-unused')];
  const before = structuredClone(original);
  const box = selectionBounds(original, [rotated.id]);
  const captured = captureComponent(original, [rotated.id], '  复合设备  ');
  assert.equal(captured.name, '复合设备');
  assert.equal(captured.elements.length, 3);
  assert.deepEqual(captured.resources.map(r => r.id), ['image-used']);
  equalNear(captured.width, box.width); equalNear(captured.height, box.height);
  for (const source of [rotated, wire, image]) {
    const copied = captured.elements.find(e => e.id === source.id);
    equalNear(copied.x, source.x - box.left); equalNear(copied.y, source.y - box.top);
    assert.equal(copied.rotation, source.rotation);
    if (source.points) assert.deepEqual(copied.points, source.points);
    const shifted = elementBounds(copied), old = elementBounds(source);
    equalNear(shifted.left, old.left - box.left); equalNear(shifted.top, old.top - box.top);
  }
  assert.deepEqual(validateComponent(captured), []);
  captured.resources[0].dataBase64 = 'changed';
  assert.deepEqual(original, before);
});

test('capture replaces actual bindings with neutral slots and removes scene navigation', () => {
  const original = scene();
  original.elements = [
    {...createElement('value', 10, 20), binding: binding(), linkScreenId: 'private-screen', groupId: 'device'},
    {...createElement('bar', 10, 90), binding: binding(), groupId: 'device'},
    {...createElement('text', 10, 140), binding: binding({pointId: 'point-other'}), groupId: 'device'},
  ];
  const captured = captureComponent(original, [original.elements[0].id], '设备组件');
  assert.equal(captured.elements[0].bindingSlot.key, captured.elements[1].bindingSlot.key);
  assert.notEqual(captured.elements[0].bindingSlot.key, captured.elements[2].bindingSlot.key);
  assert.equal(captured.elements[0].bindingSlot.unit, '°C');
  assert.doesNotMatch(JSON.stringify(captured), /point-live|point-other|node-live|private-screen/);
  for (const element of captured.elements) {
    assert.equal(Object.hasOwn(element, 'binding'), false);
    assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
  }
  assert.ok(original.elements.every(e => e.binding));
});

test('capture preserves hand-authored slots, avoids auto-key collisions, and respects group/template bounds', () => {
  const original = scene();
  original.elements = [
    {...createElement('value', 0, 0), bindingSlot: slot('slot-1'), groupId: 'group'},
    {...createElement('value', 0, 50), binding: binding(), groupId: 'group'},
  ];
  const captured = captureComponent(original, [original.elements[0].id], '设备');
  assert.deepEqual(captured.elements[0].bindingSlot, slot('slot-1'));
  assert.equal(captured.elements[1].bindingSlot.key, 'slot-2');
  assert.throws(() => captureComponent(original, [], '设备'), ScreenEditError);
  assert.throws(() => captureComponent(original, [original.elements[0].id], '  '), ScreenEditError);
  assert.throws(() => captureComponent(original, ['missing'], '设备'), ScreenEditError);
  const tooMany = scene();
  tooMany.elements = Array.from({length: 201}, (_, i) => ({...createElement('text', i, 0), groupId: 'large-group'}));
  assert.throws(() => captureComponent(tooMany, [tooMany.elements[0].id], '设备'), /1～200/);
  const tooWide = scene();
  tooWide.elements = [createElement('text', 0, 0), createElement('text', 11000, 0)];
  assert.throws(() => captureComponent(tooWide, tooWide.elements.map(e => e.id), '设备'), ScreenEditError);
});

test('placements use independent IDs, resources and flat groups while preserving slots and prototype order', () => {
  const source = template([
    {...createElement('text', 100, 20), text: '测试组件', groupId: 'inner-one', layer: 3},
    {...createElement('image', 100, 70), width: 20, height: 20, resourceId: 'image-1', groupId: 'inner-two', layer: 4},
    {...createElement('value', 130, 70), bindingSlot: slot(), groupId: 'inner-two', layer: 5},
  ], [imageResource()]);
  const base = scene();
  const before = structuredClone(source);
  const first = instantiateComponent(base, source, 200.25, 300.5, {name: '1号设备'});
  const firstIds = insertedIds(base, first);
  assert.equal(new Set(first.elements.map(e => e.groupId)).size, 1);
  assert.ok(first.elements.every(e => !before.elements.some(old => old.id === e.id)));
  assert.equal(first.elements.find(e => e.kind === 'text').text, '1号设备');
  assert.equal(selectionBounds(first, firstIds).left, 200.25);
  assert.equal(selectionBounds(first, firstIds).top, 300.5);
  assert.notEqual(first.resources[0].id, source.resources[0].id);
  assert.equal(first.elements.find(e => e.kind === 'image').resourceId, first.resources[0].id);
  assert.deepEqual(componentBindingSlots(first, [firstIds[0]]), [slot()]);
  const second = instantiateComponent(first, source, 500, 300);
  const secondIds = insertedIds(first, second);
  const firstGroup = first.elements[0].groupId, secondGroup = second.elements.find(e => secondIds.includes(e.id)).groupId;
  assert.notEqual(firstGroup, secondGroup);
  assert.notEqual(second.resources[0].id, second.resources[1].id);
  assert.equal(new Set(second.elements.map(e => e.id)).size, 6);
  assert.deepEqual(collectBindings(second), []);
  assert.deepEqual(source, before);
  second.elements.find(e => e.kind === 'value').bindingSlot.label = 'changed';
  assert.deepEqual(source, before);
});

test('template imports reject live bindings, navigation, executable fields, wrong resource closure and inconsistent slots', () => {
  const valid = template();
  const invalid = [
    {...valid, script: 'run()'}, {...valid, componentTemplates: []}, {...valid, width: 0}, {...valid, name: ''},
    {...valid, elements: [{...valid.elements[0], binding: binding()}]},
    {...valid, elements: [{...valid.elements[0], linkScreenId: 'other'}]},
    {...valid, elements: [{...valid.elements[0], bindingSlot: {...slot(), script: 'run()'}}]},
    {...valid, elements: [valid.elements[0], {...valid.elements[0], id: 'second', bindingSlot: slot('temperature', {unit: 'K'})}]},
    {...valid, elements: [{...createElement('image', 0, 0), resourceId: 'outer-image'}], resources: []},
  ];
  for (const value of invalid) {
    assert.ok(validateComponent(value).length > 0);
    assert.throws(() => instantiateComponent(scene(), value, 0, 0), ScreenEditError);
  }
  assert.ok(validateComponentTemplates(Array.from({length: 33}, (_, i) => ({...valid, id: `template-${i}`}))).length > 0);
  const entries = Array.from({length: 11}, (_, templateIndex) => ({...valid, id: `template-${templateIndex}`,
    elements: Array.from({length: 200}, (_, i) => ({...valid.elements[0], id: `element-${i}`}))}));
  assert.match(validateComponentTemplates(entries).join('\n'), /2000/);
});

test('placement copies only the template image closure and drops unused local image assets', () => {
  const source = template(undefined, [imageResource('unused')]);
  assert.deepEqual(validateComponent(source), []);
  const placed = instantiateComponent(scene(), source, 50, 50);
  assert.deepEqual(placed.resources, []);
  assert.equal(source.resources.length, 1);
});

test('capacity checks reject an entire placement rather than overwriting resources or partially inserting elements', () => {
  const source = template([{...createElement('image', 0, 0), resourceId: 'image-1'}], [imageResource()]);
  const fullImages = scene();
  fullImages.resources = Array.from({length: 16}, (_, i) => imageResource(`image-${i}`));
  const before = structuredClone(fullImages);
  assert.throws(() => instantiateComponent(fullImages, source, 0, 0), /16/);
  assert.deepEqual(fullImages, before);
  const fullElements = scene();
  fullElements.elements = Array.from({length: 2000}, (_, i) => ({...createElement('text', 0, 0), id: `old-${i}`}));
  assert.throws(() => instantiateComponent(fullElements, template(), 0, 0), /2000/);
  assert.equal(fullElements.elements.length, 2000);
  const largeScene = scene();
  largeScene.elements = Array.from({length: 1000}, (_, i) => ({...createElement('text', 0, 0), id: `old-${i}`, text: '界'.repeat(512)}));
  assert.deepEqual(validateScene(largeScene), []);
  const largeResource = imageResource('image-1', Buffer.concat([png, Buffer.alloc(400 * 1024 - png.length)]));
  const largeTemplate = template([{...createElement('image', 0, 0), resourceId: 'image-1'}], [largeResource]);
  assert.deepEqual(validateComponent(largeTemplate), []);
  assert.throws(() => instantiateComponent(largeScene, largeTemplate, 0, 0),
    error => error instanceof ScreenEditError && error.code === 'SCENE_INVALID' && /2 MiB/.test(error.message));
  assert.equal(largeScene.resources.length, 0);
  assert.equal(largeScene.elements.length, 1000);
});

test('batch bindings update all visuals for each slot and clear explicitly, as one reversible scene change', () => {
  const base = scene();
  const placed = instantiateComponent(base, builtInComponents.find(t => t.id === 'component-climate'), 40, 50);
  const ids = insertedIds(base, placed);
  const assignments = {temperature: {pointId: 'temperature-1', nodeId: 'node-1'}, humidity: {pointId: 'humidity-1', nodeId: 'node-1'}};
  const bound = applyComponentBindings(placed, [ids[0]], assignments, choices);
  assert.equal(bound.elements.filter(e => e.binding).length, 4);
  assert.equal(collectBindings(bound).length, 2);
  for (const element of bound.elements.filter(e => e.bindingSlot)) {
    assert.equal(element.binding.unit, element.bindingSlot.unit);
    assert.equal(element.binding.property, 'value');
    assert.equal(element.binding.decimals, 1);
  }
  assert.deepEqual(collectBindings(placed), []);
  const history = commit(createHistory(placed), bound);
  assert.deepEqual(undo(history).present, placed);
  const cleared = applyComponentBindings(bound, ids, {temperature: null, humidity: null});
  assert.deepEqual(collectBindings(cleared), []);
  assert.equal(cleared.elements.filter(e => e.bindingSlot).length, 4);
  assert.equal(bound.elements.filter(e => e.binding).length, 4);
});

test('incomplete, extra, invisible, forged-node or invalid mappings never apply a partial batch', () => {
  const base = scene();
  const placed = instantiateComponent(base, builtInComponents.find(t => t.id === 'component-climate'), 40, 50);
  const ids = insertedIds(base, placed), before = structuredClone(placed);
  const invalid = [
    {temperature: null}, {temperature: null, humidity: null, extra: null},
    {temperature: {pointId: 'temperature-1', nodeId: 'forged-node'}, humidity: null},
    {temperature: {pointId: 'hidden', nodeId: 'node-1'}, humidity: null},
    {temperature: {pointId: 'temperature-1', nodeId: 'node-1', property: 'state'}, humidity: null},
    {temperature: {pointId: 'temperature-1', nodeId: 'node-1', states: [{value: '1', color: '#123456', label: 'ok', script: 'run()'}]}, humidity: null},
  ];
  for (const mapping of invalid) {
    assert.throws(() => applyComponentBindings(placed, ids, mapping, choices), ScreenEditError);
    assert.deepEqual(placed, before);
  }
  assert.throws(() => applyComponentBindings(placed, ids,
    {temperature: {pointId: 'temperature-1', nodeId: 'node-1'}, humidity: null}), /授权的点目录/);
});

test('batch mapping cannot accidentally bind two instances sharing slot names to one device', () => {
  const base = scene(), source = builtInComponents.find(t => t.id === 'component-climate');
  const first = instantiateComponent(base, source, 0, 0);
  const both = instantiateComponent(first, source, 400, 0);
  const before = structuredClone(both);
  assert.throws(() => applyComponentBindings(both, both.elements.map(e => e.id),
    {temperature: null, humidity: null}), /一个组件组/);
  assert.deepEqual(both, before);
});

test('the 256 distinct-point budget covers existing scene bindings and counts duplicate visuals only once', () => {
  const base = scene();
  base.elements = Array.from({length: 256}, (_, i) => ({...createElement('value', 0, 0),
    binding: binding({pointId: `existing-${i}`, nodeId: 'node-1'})}));
  const placed = instantiateComponent(base, template(), 200, 200);
  const ids = insertedIds(base, placed);
  assert.throws(() => applyComponentBindings(placed, ids,
    {temperature: {pointId: 'temperature-1', nodeId: 'node-1'}}, choices), /256/);
  const sameSource = applyComponentBindings(placed, ids,
    {temperature: {pointId: 'existing-0', nodeId: 'node-1'}}, [{pointId: 'existing-0', nodes: ['node-1']}]);
  assert.equal(collectBindings(sameSource).length, 256);
  assert.equal(collectBindings(placed).length, 256);
});
