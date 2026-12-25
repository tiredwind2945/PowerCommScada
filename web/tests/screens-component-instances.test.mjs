import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, deleteElements, duplicateElements, groupElements, ungroupElements,
  validateScene} from '../features/screens/model.mjs';
import {captureComponent, instantiateComponent, validateComponent} from '../features/screens/components.mjs';
import {pasteSelection, serializeSelection} from '../features/screens/editing.mjs';
import {arrayCopy, defaultArrayOptions} from '../features/screens/array-copy.mjs';
import {splitWire} from '../features/screens/wire-operations.mjs';

const empty = () => createScene('project', 'screen', '间隔');
const snapshot = (version = 1) => ({
  schemaVersion: 1, id: `snapshot-${version}`, name: '馈线', master: {id: 'master-feeder', version},
  width: 230, height: 120, resources: [], elements: [
    {...createElement('text', 0, 0), id: 'caption', text: '馈线', layer: 4, height: 20},
    {...createElement('wire', 0, 80), id: 'bus-link', width: 230, height: 1, layer: 1,
      points: [{x: 0, y: 0}, {x: 230, y: 0}]}
  ]
});
function placed() {
  const scene = {...empty(), componentTemplates: [snapshot(), snapshot(3)]};
  return instantiateComponent(scene, structuredClone(scene.componentTemplates[0]), 40, 50, {name: '101 馈线'});
}

test('master snapshots use a bounded version independent of schemaVersion, unique per master with gaps allowed', () => {
  const original = placed();
  assert.deepEqual(validateScene(original), []);
  assert.deepEqual(validateComponent(snapshot(1000000)), []);
  for (const version of [0, -1, 1.5, '1', null, 1000001]) assert.ok(validateComponent(snapshot(version)).length);
  for (const master of [null, {}, {id: ' ', version: 1}, {...snapshot().master, extra: 1}])
    assert.ok(validateComponent({...snapshot(), master}).length);
  const duplicate = {...snapshot(), id: 'alias'};
  original.componentTemplates.push(duplicate);
  assert.match(validateScene(original).join(), /母版的版本重复/);
  duplicate.master.id = 'another-master';
  assert.deepEqual(validateScene(original), []);
  duplicate.elements[0].componentRef = original.elements[0].componentRef;
  duplicate.elements[0].groupId = 'nested';
  assert.match(validateScene(original).join(), /不能嵌套/);
});

test('placement tracks source IDs across layer sorting, local title overrides and independent groups', () => {
  const first = placed();
  const second = instantiateComponent(first, snapshot(), 300, 50);
  assert.deepEqual(validateScene(second), []);
  assert.deepEqual(second.elements.map(e => e.componentRef.memberId), ['bus-link', 'caption', 'bus-link', 'caption']);
  assert.ok(second.elements.every(e => e.componentRef.templateId === 'snapshot-1'));
  assert.equal(second.elements[1].text, '101 馈线');
  assert.equal(second.elements[3].text, '馈线');
  assert.notEqual(second.elements[1].groupId, second.elements[3].groupId);
  assert.deepEqual(validateScene(JSON.parse(JSON.stringify(second))), []);
  assert.throws(() => instantiateComponent(empty(), snapshot(), 40, 50), /母版快照/);
  assert.throws(() => instantiateComponent(first, {...snapshot(2), id: 'snapshot-1'}, 40, 50), /母版快照/);
  const legacy = snapshot();
  delete legacy.master;
  assert.ok(instantiateComponent(empty(), legacy, 20, 30).elements.every(e => !e.componentRef));
});

test('instance references must resolve within the same scene and be unique in a flat group', () => {
  for (const mutate of [
    (s, e) => {delete e.groupId;},
    (s, e) => {e.componentRef = null;},
    (s, e) => {e.componentRef.templateId = 'missing';},
    (s, e) => {e.componentRef.memberId = 'absent';},
    (s, e) => {e.componentRef.extra = 1;},
    (s, e) => {e.componentRef.memberId = 'caption';},
    (s, e) => {e.componentRef.templateId = 'snapshot-3';},
    s => {delete s.componentTemplates[0].master;},
    s => {delete s.componentTemplates;},
  ]) {
    const scene = placed();
    mutate(scene, scene.elements[0]);
    assert.ok(validateScene(scene).length, String(mutate));
  }
  const scene = placed();
  scene.elements[1].kind = 'value';
  scene.elements.push({...createElement('rectangle', 0, 0), groupId: scene.elements[0].groupId});
  const reduced = deleteElements(scene, [scene.elements[0].id], {expandGroups: false});
  assert.equal(reduced.elements.length, 2);
  assert.deepEqual(validateScene(reduced), []);
});

test('capture and portable clipboard detach the source version without dropping stable graphic IDs', () => {
  const scene = placed(), ids = [scene.elements[0].id];
  const captured = captureComponent(scene, ids, '其他设备');
  const portable = serializeSelection(scene, ids);
  for (const value of [captured, portable]) {
    assert.ok(value.elements.every(e => !e.componentRef));
    assert.deepEqual(value.elements.map(e => e.id), scene.elements.map(e => e.id));
  }
  assert.deepEqual(validateComponent(captured), []);
  const copied = pasteSelection(empty(), portable, 300, 40).scene;
  assert.ok(copied.elements.every(e => !e.componentRef));
  assert.throws(() => pasteSelection(scene, {...portable, elements: scene.elements}, 300, 40), /母版/);
  assert.ok(scene.elements.every(e => e.componentRef));
});

test('duplicate and array keep whole instances independent, partial duplication and ungroup detach', () => {
  const scene = placed(), ids = [scene.elements[0].id];
  const duplicate = duplicateElements(scene, ids);
  const array = arrayCopy(scene, ids, {...defaultArrayOptions(scene, ids), dx: 300, dy: 0}).scene;
  for (const result of [duplicate, array]) {
    assert.deepEqual(validateScene(result), []);
    assert.deepEqual(result.elements.slice(2).map(e => e.componentRef), scene.elements.map(e => e.componentRef));
    assert.notEqual(result.elements[0].groupId, result.elements[2].groupId);
    const ungrouped = ungroupElements(result, ids);
    assert.deepEqual(validateScene(ungrouped), []);
    assert.ok(ungrouped.elements.slice(0, 2).every(e => !e.groupId && !e.componentRef));
    assert.ok(ungrouped.elements.slice(2).every(e => e.componentRef));
  }
  assert.equal(array.elements.at(-1).text, '102 馈线');
  const partial = duplicateElements(scene, ids, {expandGroups: false});
  assert.equal(partial.elements.length, 3);
  assert.equal(partial.elements.at(-1).componentRef, undefined);
  const both = [ids[0], duplicate.elements[2].id];
  assert.throws(() => groupElements(duplicate, both), /多个母版/);
  assert.throws(() => arrayCopy(duplicate, both, defaultArrayOptions(duplicate, both)), /母版实例/);
  const regrouped = groupElements(partial, [ids[0], partial.elements.at(-1).id]);
  assert.deepEqual(validateScene(regrouped), []);
  assert.ok(regrouped.elements.every(e => e.groupId === scene.elements[0].groupId));
});

test('splitting a master wire introduces local parts while the original ID retains the member reference', () => {
  const scene = placed(), source = scene.elements[0];
  const {scene: result, wireIds} = splitWire(scene, source.id, {kind: 'fuse', segment: 0, ratio: .5});
  assert.deepEqual(validateScene(result), []);
  assert.equal(wireIds[0], source.id);
  assert.deepEqual(result.elements.find(e => e.id === source.id).componentRef, source.componentRef);
  assert.equal(result.elements.filter(e => e.componentRef).length, 2);
  assert.ok(result.elements.every(e => e.groupId === source.groupId));
});
