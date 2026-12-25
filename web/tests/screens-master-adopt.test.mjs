import test from 'node:test';
import assert from 'node:assert/strict';
import {arrayCopy, defaultArrayOptions} from '../features/screens/array-copy.mjs';
import {createScene, createElement, validateScene} from '../features/screens/model.mjs';
import {fromSelection, saveSnapshot} from '../features/screens/master-library.mjs';
import {previewAdoption, applyAdoption} from '../features/screens/master-adopt.mjs';

function feeders(total = 3) {
  const first = createScene('p', 'station', '出线', 'feeder');
  const ids = [first.elements.find(e => e.groupId).id];
  const {scene} = arrayCopy(first, ids, {...defaultArrayOptions(first, ids), total, dx: 150, dy: 0, reconnectBus: true});
  for (const e of scene.elements) if (e.bindingSlot) {
    const {property, unit, decimals} = e.bindingSlot;
    e.binding = {nodeId: 'station', pointId: e.id, property, unit, decimals, states: []};
  }
  const saved = saveSnapshot(scene, fromSelection(scene, ids));
  const template = saved.componentTemplates[0];
  return {scene: saved, template};
}

test('the first of twelve feeders becomes v1, then the other eleven adopt it without changing station data', () => {
  const {scene, template} = feeders(12);
  const title = scene.elements.find(e => e.text.startsWith('102 ·'));
  Object.assign(title, {text: '102 · 泵房', stroke: '#661111', linkScreenId: 'detail'});
  const device = scene.elements.find(e => e.groupId === title.groupId && e.kind === 'breaker');
  device.equipmentId = 'device';
  device.statusBindings = {alarm: {...device.binding, pointId: 'alarm'}};
  scene.elements.reverse(); // Neither scene order nor layer order resolves identities.
  const before = structuredClone(scene);
  const rows = previewAdoption(scene, template);
  assert.equal(template.master.version, 1);
  assert.equal(rows.length, 11);
  assert.equal(rows[0].name, '102 · 泵房');
  assert.ok(rows.every(r => !r.error && r.count === 10 && r.boundCount === 3));
  const partial = applyAdoption(scene, template, rows.slice(0, 4));
  assert.equal(previewAdoption(partial, template).length, 7);
  const result = applyAdoption(partial, template, rows.slice(4));
  assert.deepEqual(previewAdoption(result, template), []);
  assert.deepEqual(validateScene(result), []);
  assert.deepEqual(scene, before);
  const refs = result.elements.filter(e => e.componentRef);
  assert.equal(refs.length, 120);
  assert.equal(new Set(refs.map(e => e.groupId)).size, 12);
  assert.equal(new Set(refs.map(e => e.componentRef.memberId)).size, 10);
  assert.equal(new Set(refs.map(e => e.startAnchor?.busRatio).filter(n => n !== undefined)).size, 12);
  for (const e of refs) {
    const member = template.elements.find(m => m.id === e.componentRef.memberId);
    assert.equal(member.kind, e.kind);
    assert.equal(member.bindingSlot?.key, e.bindingSlot?.key);
  }
  const original = result.elements.map((e, i) => {
    if (before.elements[i].componentRef) return e;
    const {componentRef, ...local} = e;
    return local;
  });
  assert.deepEqual(original, before.elements);
});

test('incompatible slots, shapes or missing internal references block the whole selected batch', () => {
  for (const [mutate, reason] of [
    [items => {items.find(e => e.kind === 'breaker').bindingSlot.key = 'alarm';}, /绑定槽/],
    [items => {items.find(e => e.kind === 'value').binding.unit = 'kV';}, /单位/],
    [items => {items.find(e => e.kind === 'value').bindingSlot.label = '无功功率';}, /绑定槽/],
    [items => {items.find(e => e.kind === 'motor').x += 1;}, /位置/],
    [items => {delete items.find(e => e.kind === 'wire').endAnchor;}, /接线/],
    [items => {delete items.find(e => e.kind === 'text').groupId;}, /数量/],
  ]) {
    const {scene, template} = feeders();
    const previous = previewAdoption(scene, template);
    mutate(scene.elements.filter(e => e.groupId === previous[1].groupId));
    const rows = previewAdoption(scene, template);
    assert.equal(rows[0].error, '');
    assert.match(rows[1].error, reason);
    const original = structuredClone(scene);
    assert.throws(() => applyAdoption(scene, template, previous), reason);
    assert.deepEqual(scene, original);
  }
});

test('an isolated or protected group, a duplicate choice or a stale selection cannot be adopted', () => {
  const {scene, template} = feeders(), rows = previewAdoption(scene, template);
  const editableIds = new Set(scene.elements.map(e => e.id));
  editableIds.delete(rows[0].members[0].elementId);
  const restricted = previewAdoption(scene, template, {editableIds});
  assert.match(restricted[0].error, /独显/);
  assert.throws(() => applyAdoption(scene, template, restricted), /独显/);
  assert.throws(() => applyAdoption(scene, template, []), /请选择/);
  assert.throws(() => applyAdoption(scene, template, [rows[0], rows[0]]), /重新预览/);
  assert.throws(() => applyAdoption({...scene, screenId: 'other'}, template, rows), /重新预览/);
  assert.throws(() => previewAdoption(scene, {...template, name: '冲突版本'}), /快照/);
  scene.drawingLayers[1].locked = true;
  assert.throws(() => applyAdoption(scene, template, rows), /锁定/);
  assert.ok(previewAdoption(scene, template).every(r => r.error));
});

test('overlapping identical members cannot be matched by caption or list order', () => {
  const scene = createScene('p', 'page', '重叠');
  for (const groupId of ['source', 'target']) for (const text of ['合闸', '分闸'])
    scene.elements.push({...createElement('text', groupId === 'source' ? 0 : 200, 40), groupId, text});
  const saved = saveSnapshot(scene, fromSelection(scene, [scene.elements[0].id]));
  const rows = previewAdoption(saved, saved.componentTemplates[0]);
  assert.equal(rows.length, 1);
  assert.match(rows[0].error, /唯一匹配/);
});
