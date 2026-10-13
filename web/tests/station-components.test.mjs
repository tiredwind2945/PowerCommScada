import test from 'node:test';
import assert from 'node:assert/strict';
import {collectBindings, createScene, validateScene} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {applyComponentBindings, builtInComponents, captureComponent, componentBindingSlots,
  instantiateComponent, templateToScene, validateComponent} from '../features/screens/components.mjs';

const expectedSlots = new Map([
  ['component-breaker-detail', 7], ['component-transformer-detail', 8], ['component-ups-power-path', 8],
  ['component-dc-feeder-monitor', 9], ['component-room-environment', 7], ['component-fire-zone-monitor', 6],
  ['component-secondary-network', 8], ['component-station-monitor', 8], ['component-battery-cell-matrix', 10],
  ['component-ventilation-process', 8],
]);
const stationComponents = builtInComponents.filter(component => expectedSlots.has(component.id));
const scene = () => createScene('project-station', 'screen-station', '厂站组件测试');
const placed = id => instantiateComponent(scene(), builtInComponents.find(component => component.id === id), 20, 30);
const slots = value => componentBindingSlots(value, [value.elements[0].id]);
const assignment = slot => ({nodeId: 'station-node', pointId: `point-${slot.key}`,
  ...(slot.property === 'state' ? {states: [
    {value: '0', color: '#64748b', label: '未动作'}, {value: '1', color: '#b91c1c', label: '动作'},
  ]} : {})});

test('station monitoring templates fit their declared bounds and never imply live readings or a normal state', () => {
  assert.equal(stationComponents.length, 10);
  for (const component of stationComponents) {
    assert.deepEqual(validateComponent(component), [], component.name);
    assert.ok(component.width <= 620 && component.height <= 440, component.name);
    assert.ok(component.elements.length <= 200, component.name);
    assert.equal(Object.isFrozen(component), true);
    const preview = templateToScene(component);
    assert.deepEqual(collectBindings(preview), []);
    assert.equal(componentBindingSlots(preview, preview.elements.map(element => element.id)).length,
      expectedSlots.get(component.id), component.name);
    for (const element of preview.elements) {
      assert.equal(Object.hasOwn(element, 'binding'), false);
      assert.equal(Object.hasOwn(element, 'statusBindings'), false);
      assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
      const bounds = elementBounds(element);
      assert.ok(bounds.left >= 0 && bounds.top >= 0 && bounds.right <= component.width && bounds.bottom <= component.height,
        `${component.name}: ${element.id} exceeds preview bounds`);
      if (element.kind === 'value') assert.match(element.text, /^—/);
      if (element.kind === 'text' && element.bindingSlot?.property === 'state') assert.equal(element.text, '待绑定');
    }
  }
});

test('each device monitoring template supports complete authorized slot binding and capture without point identity leakage', () => {
  for (const component of stationComponents) {
    const original = placed(component.id), bindings = slots(original);
    const mapping = Object.fromEntries(bindings.map(slot => [slot.key, assignment(slot)]));
    const choices = bindings.map(slot => ({pointId: `point-${slot.key}`, nodes: ['station-node']}));
    const bound = applyComponentBindings(original, [original.elements[0].id], mapping, choices);
    assert.deepEqual(validateScene(bound), [], component.name);
    assert.equal(collectBindings(bound).length, expectedSlots.get(component.id), component.name);
    assert.deepEqual(collectBindings(original), []);
    for (const element of bound.elements.filter(element => element.bindingSlot)) {
      assert.equal(element.binding.pointId, `point-${element.bindingSlot.key}`);
      assert.equal(element.binding.property, element.bindingSlot.property);
      assert.equal(element.binding.decimals, element.bindingSlot.decimals);
      if (element.binding.property === 'state') assert.equal(element.binding.states[1].label, '动作');
    }
    const captured = captureComponent(bound, [bound.elements[0].id], component.name);
    assert.deepEqual(validateComponent(captured), []);
    assert.doesNotMatch(JSON.stringify(captured), /point-|station-node/);
    const rebound = instantiateComponent(scene(), captured, 30, 40);
    assert.deepEqual(slots(rebound), bindings);
  }
});

test('station alarm totals bind independent authorized points and never derive one summary from another', () => {
  const original = placed('component-station-monitor'), bindings = slots(original);
  const empty = Object.fromEntries(bindings.map(slot => [slot.key, null]));
  const mapping = {...empty,
    'active-alarm-count': {pointId: 'active-count', nodeId: 'summary-node'},
    'unacknowledged-count': {pointId: 'unack-count', nodeId: 'summary-node'}};
  const choices = [{pointId: 'active-count', nodes: ['summary-node']}, {pointId: 'unack-count', nodes: ['summary-node']}];
  const bound = applyComponentBindings(original, [original.elements[0].id], mapping, choices);
  assert.equal(collectBindings(bound).length, 2);
  for (const element of bound.elements.filter(element => element.bindingSlot)) {
    if (element.bindingSlot.key === 'active-alarm-count') assert.equal(element.binding.pointId, 'active-count');
    else if (element.bindingSlot.key === 'unacknowledged-count') assert.equal(element.binding.pointId, 'unack-count');
    else assert.equal(Object.hasOwn(element, 'binding'), false);
  }
  assert.throws(() => applyComponentBindings(original, [original.elements[0].id], mapping, choices.slice(0, 1)), /授权的点目录/);
  assert.deepEqual(collectBindings(original), []);
});

test('cell voltages keep independent identities and precision, while total voltage uses its own source', () => {
  const original = placed('component-battery-cell-matrix'), bindings = slots(original);
  const cells = bindings.filter(slot => /^cell-/.test(slot.key));
  assert.equal(cells.length, 8);
  assert.ok(cells.every(slot => slot.property === 'value' && slot.unit === 'V' && slot.decimals === 3));
  const mapping = Object.fromEntries(bindings.map(slot => [slot.key, assignment(slot)]));
  const choices = bindings.map(slot => ({pointId: `point-${slot.key}`, nodes: ['station-node']}));
  const bound = applyComponentBindings(original, [original.elements[0].id], mapping, choices);
  assert.equal(collectBindings(bound).length, 10);
  const total = bound.elements.find(element => element.bindingSlot?.key === 'battery-voltage');
  assert.equal(total.binding.pointId, 'point-battery-voltage');
  assert.equal(total.binding.decimals, 1);
  const cleared = applyComponentBindings(bound, [bound.elements[0].id],
    Object.fromEntries(bindings.map(slot => [slot.key, null])));
  assert.deepEqual(collectBindings(cleared), []);
  assert.equal(slots(cleared).length, 10);
});

test('component state mapping retains declared device meanings, and rejects forged meanings atomically', () => {
  const original = placed('component-breaker-detail'), bindings = slots(original);
  const mapping = Object.fromEntries(bindings.map(slot => [slot.key, null]));
  mapping.racking = {pointId: 'truck-position', nodeId: 'station-node', states: [
    {value: '3', color: '#64748b', label: '试验位置', meaning: 'test'},
    {value: '4', color: '#475569', label: '工作位置', meaning: 'rackedIn'},
  ]};
  const choices = [{pointId: 'truck-position', nodes: ['station-node']}];
  const bound = applyComponentBindings(original, [original.elements[0].id], mapping, choices);
  for (const element of bound.elements.filter(element => element.bindingSlot?.key === 'racking'))
    assert.deepEqual(element.binding.states, mapping.racking.states);
  const forged = structuredClone(mapping);
  forged.racking.states[0].meaning = 'execute-trip';
  assert.throws(() => applyComponentBindings(original, [original.elements[0].id], forged, choices),
    error => error.code === 'SCENE_INVALID' && error.details.some(detail => detail.includes('未知显示语义')));
  assert.deepEqual(collectBindings(original), []);
});

test('capturing a device with auxiliary status bindings removes every live point identity', () => {
  const original = placed('component-breaker-detail');
  const contact = original.elements.find(element => element.kind === 'scWithdrawableBreaker');
  contact.statusBindings = {trip: {pointId: 'private-trip', nodeId: 'private-source', property: 'state', unit: '',
    decimals: 0, states: [{value: '1', color: '#b91c1c', label: '跳闸', meaning: 'active'}]}};
  assert.deepEqual(validateScene(original), []);
  assert.equal(collectBindings(original).length, 1);
  const captured = captureComponent(original, [original.elements[0].id], '断路器中性模板');
  assert.deepEqual(validateComponent(captured), []);
  assert.doesNotMatch(JSON.stringify(captured), /private-trip|private-source/);
  assert.ok(captured.elements.every(element => !Object.hasOwn(element, 'statusBindings')));
  assert.equal(collectBindings(original).length, 1);
});
