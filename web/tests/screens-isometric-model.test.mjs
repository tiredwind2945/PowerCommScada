import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {isometricGroups, isometricSymbols} from '../features/screens/isometric/catalog.mjs';
import {collectBindings, createElement, createScene, displayState, kinds, validateScene} from '../features/screens/model.mjs';
import {applyComponentBindings, captureComponent, componentBindingSlots, instantiateComponent, validateComponent} from '../features/screens/components.mjs';
import {pasteSelection, serializeSelection} from '../features/screens/editing.mjs';

const scene = () => createScene('project-1', 'isometric-screen', '变电站设备布置');
const binding = (property = 'state') => ({pointId: 'point-1', nodeId: 'node-1', property,
  unit: property === 'value' ? 'kV' : '', decimals: property === 'value' ? 3 : 0, states: []});
const slot = (property = 'state') => ({key: property, label: property === 'state' ? '设备状态' : '设备量测',
  property, unit: property === 'value' ? 'kV' : '', decimals: property === 'value' ? 3 : 0});
const current = value => ({availability: 'current', point: {value,
  quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null},
  sourceTime: {seconds: '1791777600', nanos: 123456789, precision: 'nanosecond', trust: 'trusted'},
  receivedTime: {seconds: '1791777601', nanos: 987654321}}});

test('all 40 fixed-view types have the same Web, schema and server whitelist', () => {
  assert.equal(isometricSymbols.length, 40);
  const names = isometricSymbols.map(symbol => symbol.kind).sort();
  assert.equal(new Set(names).size, 40);
  const schema = JSON.parse(readFileSync(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url), 'utf8'));
  assert.deepEqual(schema.properties.elements.items.properties.kind.enum.filter(kind => kind.startsWith('iso')).sort(), names);
  assert.deepEqual(kinds.filter(({kind}) => kind.startsWith('iso')).map(({kind}) => kind).sort(), names);
  const server = readFileSync(new URL('../../server/screens/src/ScreenScene.cpp', import.meta.url), 'utf8');
  assert.deepEqual([...server.matchAll(/QStringLiteral\("(iso[A-Za-z]+)"\)/g)].map(match => match[1]).sort(), names);
  assert.equal(Object.isFrozen(isometricSymbols), true);
  for (const symbol of isometricSymbols) {
    assert.equal(Object.isFrozen(symbol), true, symbol.kind);
    assert.equal(symbol.version, 1, symbol.kind);
    assert.equal(symbol.origin, 'original-svg', symbol.kind);
    assert.ok(isometricGroups.some(group => group.id === symbol.category), symbol.kind);
    assert.ok(symbol.width >= 1 && symbol.width <= 10000, symbol.kind);
    assert.ok(symbol.height >= 1 && symbol.height <= 10000, symbol.kind);
  }
  assert.deepEqual(isometricGroups.map(({id}) => id), ['primary', 'cabinets', 'auxiliary', 'site']);
  assert.deepEqual(isometricSymbols.filter(({contact}) => contact).map(({kind}) => kind),
    ['isoCircuitBreaker', 'isoDisconnector', 'isoEarthingSwitch']);
});

test('new equipment instances are normal independent 2D configuration without model payloads or bindings', () => {
  const input = scene();
  input.elements = isometricSymbols.map(symbol => {
    const element = createElement(symbol.kind, 100, 200);
    const second = createElement(symbol.kind, 100, 200);
    assert.notEqual(element.id, second.id, symbol.kind);
    assert.equal(element.width, symbol.width, symbol.kind);
    assert.equal(element.height, symbol.height, symbol.kind);
    assert.equal(element.templateVersion, 1, symbol.kind);
    for (const field of ['binding', 'resourceId', 'points', 'svg', 'geometry', 'model', 'url', 'z'])
      assert.equal(Object.hasOwn(element, field), false, `${symbol.kind}: ${field}`);
    return element;
  });
  assert.deepEqual(validateScene(input), []);
  assert.deepEqual(collectBindings(input), []);
  assert.deepEqual(validateScene(JSON.parse(JSON.stringify(input))), []);
  assert.throws(() => createElement('isoUserSuppliedModel'));
});

test('all equipment types preserve typed bindings, display slots, sizes and rotation through component reuse', () => {
  for (const {kind} of isometricSymbols) {
    for (const property of ['value', 'state']) {
      const input = scene();
      const element = {...createElement(kind, 128, 244), rotation: 35, groupId: 'equipment-group',
        binding: binding(property), bindingSlot: slot(property), linkScreenId: 'detail-screen'};
      input.elements = [element];
      assert.deepEqual(validateScene(input), [], `${kind}: ${property}`);
      assert.equal(collectBindings(input).length, 1, kind);
      const template = captureComponent(input, [element.id], `设备 ${kind}`);
      assert.deepEqual(validateComponent(template), [], kind);
      assert.equal(template.elements.length, 1, kind);
      const captured = template.elements[0];
      assert.equal(Object.hasOwn(captured, 'binding'), false, kind);
      assert.equal(Object.hasOwn(captured, 'linkScreenId'), false, kind);
      assert.deepEqual(captured.bindingSlot, slot(property), kind);
      assert.equal(captured.rotation, element.rotation, kind);
      assert.equal(captured.width, element.width, kind);
      assert.equal(captured.height, element.height, kind);
      const draft = {...input, componentTemplates: [template]};
      assert.deepEqual(validateScene(draft), [], kind);
      const inserted = instantiateComponent(draft, template, 400, 250);
      assert.deepEqual(validateScene(inserted), [], kind);
      assert.equal(inserted.elements.length, 2, kind);
      const instance = inserted.elements[1];
      assert.notEqual(instance.id, element.id, kind);
      assert.notEqual(instance.groupId, element.groupId, kind);
      assert.equal(instance.kind, kind);
      assert.deepEqual(instance.bindingSlot, slot(property), kind);
      assert.equal(Object.hasOwn(instance, 'binding'), false, kind);
      assert.equal(Object.hasOwn(instance, 'linkScreenId'), false, kind);
      assert.equal(collectBindings(inserted).length, 1, kind);
    }
  }
});

test('cross-scene equipment clipboard removes actual point identities and links while retaining named slots', () => {
  const source = scene();
  source.elements = isometricSymbols.map(symbol => ({...createElement(symbol.kind, 120, 240),
    groupId: 'substation', binding: binding(), bindingSlot: slot(), linkScreenId: 'detail-screen'}));
  const snippet = serializeSelection(source, [source.elements[0].id]);
  assert.equal(snippet.elements.length, 40);
  assert.equal(JSON.stringify(snippet).includes('point-1'), false);
  assert.equal(JSON.stringify(snippet).includes('node-1'), false);
  const target = createScene('another-project', 'another-screen', '另一个工程');
  const result = pasteSelection(target, snippet, 460, 280);
  assert.deepEqual(validateScene(result.scene), []);
  assert.equal(result.scene.projectId, target.projectId);
  assert.equal(result.ids.length, 40);
  assert.deepEqual(collectBindings(result.scene), []);
  for (const element of result.scene.elements) {
    assert.deepEqual(element.bindingSlot, slot());
    assert.equal(source.elements.some(item => item.id === element.id), false);
  }
});

test('fixed equipment rejects user SVG, geometry, scripts, URLs, model resources and 3D transforms', () => {
  const forbidden = ['svg', 'markup', 'html', 'geometry', 'script', 'onclick', 'url', 'href', 'src',
    'model', 'modelUrl', 'gltf', 'glb', 'z', 'depth', 'camera', 'rotationX', 'rotationY',
    'position3d', 'action', 'control', 'path', 'terminals'];
  for (const {kind} of isometricSymbols) {
    const element = createElement(kind);
    for (const field of forbidden) {
      const input = {...scene(), elements: [{...element, [field]: 'user-input'}]};
      assert.match(validateScene(input).join('\n'), /未知字段/, `${kind}: ${field}`);
      const component = {schemaVersion: 1, id: 'component', name: '设备组件', width: 240, height: 200,
        elements: input.elements, resources: []};
      assert.ok(validateComponent(component).length > 0, `${kind}: template ${field}`);
    }
    assert.ok(validateScene({...scene(), elements: [{...element, templateVersion: 2}]}).length > 0, kind);
    assert.ok(validateScene({...scene(), elements: [{...element, points: [{x: 0, y: 0}, {x: 1, y: 1}]}]}).length > 0, kind);
    assert.ok(validateScene({...scene(), elements: [{...element, range: {minimum: 0, maximum: 100}}]}).length > 0, kind);
    assert.ok(validateScene({...scene(), elements: [{...element, resourceId: 'uploaded-model'}]}).length > 0, kind);
    for (const realField of ['binding', 'linkScreenId']) {
      const component = {schemaVersion: 1, id: 'component', name: '设备组件', width: 240, height: 200,
        elements: [{...element, [realField]: realField === 'binding' ? binding() : 'detail-screen'}], resources: []};
      assert.ok(validateComponent(component).length > 0, `${kind}: ${realField}`);
    }
  }
});

test('substation template contains nine independent equipment groups with slots and no actual point identity', () => {
  const input = createScene('project-1', 'equipment-overview', '变电站总览', 'substation');
  assert.deepEqual(validateScene(input), []);
  assert.deepEqual(collectBindings(input), []);
  assert.deepEqual(input.resources, []);
  const groupIds = [...new Set(input.elements.filter(element => element.groupId).map(element => element.groupId))];
  assert.equal(groupIds.length, 9);
  const allSlots = new Set();
  let bound = input;
  for (const [index, groupId] of groupIds.entries()) {
    const members = input.elements.filter(element => element.groupId === groupId);
    assert.equal(members.length, 6, groupId);
    assert.equal(members.filter(element => element.kind.startsWith('iso')).length, 1, groupId);
    assert.equal(members.some(element => element.binding || element.linkScreenId), false, groupId);
    const slots = componentBindingSlots(input, [members[0].id]);
    assert.equal(slots.length, 1, groupId);
    assert.equal(allSlots.has(slots[0].key), false, groupId);
    allSlots.add(slots[0].key);
    const pointId = `point-${index + 1}`;
    const assignments = {[slots[0].key]: {pointId, nodeId: 'node-1'}};
    const before = bound;
    bound = applyComponentBindings(bound, [members[0].id], assignments,
      [{pointId, name: '演示逻辑点', nodes: ['node-1']}]);
    assert.deepEqual(validateScene(bound), [], groupId);
    for (const element of bound.elements) {
      const original = before.elements.find(item => item.id === element.id);
      if (element.groupId !== groupId || !element.bindingSlot) assert.deepEqual(element, original, groupId);
      else {
        assert.deepEqual(element.binding, {pointId, nodeId: 'node-1', property: slots[0].property,
          unit: slots[0].unit, decimals: slots[0].decimals, states: []}, groupId);
      }
    }
    assert.equal(collectBindings(bound).length, index + 1, groupId);
  }
  assert.equal(allSlots.size, 9);
  const repeat = createScene('project-1', 'equipment-overview', '变电站总览', 'substation');
  assert.equal(repeat.elements.some(element => input.elements.some(original => original.id === element.id)), false);
});

test('generic equipment and slotted display text keep raw boolean and double-point values without guessing switch semantics', () => {
  const genericKinds = [...isometricSymbols.filter(symbol => !symbol.contact).map(symbol => symbol.kind), 'text', 'indicator'];
  for (const kind of genericKinds) {
    const element = {...createElement(kind), stroke: '#475569', binding: binding(), bindingSlot: slot()};
    for (const [typed, expected] of [
      [{kind: 'singlePoint', value: true}, 'true'], [{kind: 'singlePoint', value: false}, 'false'],
      [{kind: 'doublePoint', value: 'on'}, 'on'], [{kind: 'doublePoint', value: 'off'}, 'off']
    ]) {
      const reading = current(typed);
      const result = displayState(element, reading);
      assert.equal(result.text, expected, `${kind}: ${expected}`);
      assert.equal(result.color, element.stroke, `${kind}: ${expected}`);
      assert.equal(result.status, 'current', kind);
      assert.deepEqual(result.sourceTime, reading.point.sourceTime, kind);
      assert.deepEqual(result.receivedTime, reading.point.receivedTime, kind);
      const unconfirmed = displayState(element, reading, false);
      assert.equal(unconfirmed.status, 'unknown', kind);
      assert.equal(unconfirmed.color, '#64748b', kind);
    }
  }
  // Contact devices retain the existing switch-position semantics even when slotted.
  for (const kind of isometricSymbols.filter(symbol => symbol.contact).map(symbol => symbol.kind)) {
    const element = {...createElement(kind), binding: binding(), bindingSlot: slot()};
    assert.equal(displayState(element, current({kind: 'singlePoint', value: true})).text, '合', kind);
    assert.equal(displayState(element, current({kind: 'singlePoint', value: false})).text, '分', kind);
  }
});

test('user-declared state mapping takes priority for generic equipment, slotted text and contact devices', () => {
  const mappedStates = [{value: 'true', label: '用户定义运行', color: '#22c55e'},
    {value: 'false', label: '用户定义停止', color: '#f59e0b'},
    {value: 'on', label: '用户定义在线', color: '#38bdf8'},
    {value: 'off', label: '用户定义离线', color: '#a855f7'}];
  for (const kind of [...isometricSymbols.map(symbol => symbol.kind), 'text', 'indicator']) {
    const element = {...createElement(kind), bindingSlot: slot(), binding: {...binding(), states: mappedStates}};
    for (const state of mappedStates) {
      const typed = ['true', 'false'].includes(state.value)
        ? {kind: 'singlePoint', value: state.value === 'true'} : {kind: 'doublePoint', value: state.value};
      const reading = current(typed);
      const result = displayState(element, reading);
      assert.equal(result.text, state.label, `${kind}: ${state.value}`);
      assert.equal(result.color, state.color, `${kind}: ${state.value}`);
      reading.point.quality.validity = 'bad';
      const bad = displayState(element, reading);
      assert.equal(bad.text, state.label, kind);
      assert.equal(bad.color, '#64748b', kind);
      assert.equal(bad.status, 'bad', kind);
    }
  }
});
