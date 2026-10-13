import test from 'node:test';
import assert from 'node:assert/strict';
import {directoryChoiceKey, resolveDirectoryChoice, resolveRetainedChoice, directoryOptions,
  selectedDirectoryPoints} from '../features/screens/binding-directory.mjs';
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {applyComponentBindings} from '../features/screens/components.mjs';

const first = {pointId: 'voltage', name: '母线电压', unit: 'kV', nodes: ['node-a', 'node-b']};
const second = {pointId: 'current', name: '馈线电流', unit: 'A', nodes: ['node-a']};
const keyA = directoryChoiceKey(first.pointId, 'node-a'), keyB = directoryChoiceKey(second.pointId, 'node-a');

test('choices retain exact point and source identity even when either ID contains separators', () => {
  const point = {pointId: 'a:b/c', name: '', nodes: ['c:a/b']};
  const key = directoryChoiceKey(point.pointId, point.nodes[0]);
  assert.deepEqual(JSON.parse(key), [point.pointId, point.nodes[0]]);
  assert.deepEqual(resolveDirectoryChoice([point], key), point);
  assert.equal(resolveDirectoryChoice([point], directoryChoiceKey(point.pointId, 'other')), null);
  assert.equal(resolveDirectoryChoice([point], 'clear'), null);
});

test('remote search results remain intact and an absent selected point is added explicitly', () => {
  const retained = {choice: keyA, point: {...first, nodes: ['node-a']}};
  const options = directoryOptions([second], retained, keyA);
  assert.deepEqual(options.map(option => option.key), [keyB, keyA]);
  assert.equal(options[0].retained, false);
  assert.equal(options[1].retained, true);
  assert.equal(options[1].point.unit, 'kV');
  assert.equal(options[1].nodeId, 'node-a');
  assert.deepEqual(first.nodes, ['node-a', 'node-b']);
});

test('cross-search slot choices are both provided to the component binding validator', () => {
  const assignments = {u: {choice: keyA}, i: {choice: keyB}, spare: {choice: 'clear'}};
  const retained = {u: {choice: keyA, point: {...first, nodes: ['node-a']}}};
  assert.deepEqual(selectedDirectoryPoints(assignments, retained, [second]),
    [{...first, nodes: ['node-a']}, second]);
  assert.equal(resolveRetainedChoice([second], retained.u, keyA).pointId, first.pointId);
  assert.equal(resolveRetainedChoice([second], retained.u, directoryChoiceKey(first.pointId, 'node-b')), null);
});

test('retention only accepts the chosen node and rejected or missing choices cannot be applied', () => {
  const selected = resolveDirectoryChoice([first], keyA);
  assert.deepEqual(selected.nodes, ['node-a']);
  assert.equal(resolveRetainedChoice([], {choice: keyA, point: selected}, directoryChoiceKey(first.pointId, 'node-b')), null);
  assert.throws(() => selectedDirectoryPoints({u: {choice: ''}}, {}, []), /未取得/);
  assert.throws(() => selectedDirectoryPoints({u: {choice: keyA}}, {}, [second]), /未取得/);
  assert.deepEqual(selectedDirectoryPoints({u: {choice: 'clear'}}, {}, []), []);
});

test('duplicate logical points combine only chosen nodes without duplicate picker options', () => {
  const other = directoryChoiceKey(first.pointId, 'node-b');
  const assignments = {a: {choice: keyA}, b: {choice: other}};
  assert.deepEqual(selectedDirectoryPoints(assignments, {}, [first]), [first]);
  const options = directoryOptions([first], {choice: keyA, point: {...first, nodes: ['node-a']}}, keyA);
  assert.equal(options.length, 2);
  assert.equal(options.every(option => !option.retained), true);
});

test('retained cross-search choices still use the existing atomic component binding validator', () => {
  const scene = {...createScene('project', 'screen', '跨搜索批量绑定'), elements: [
    {...createElement('value', 100, 100), id: 'u', groupId: 'device', bindingSlot: {key: 'u', label: '电压', property: 'value', unit: 'kV', decimals: 2}},
    {...createElement('value', 100, 200), id: 'i', groupId: 'device', bindingSlot: {key: 'i', label: '电流', property: 'value', unit: 'A', decimals: 1}}
  ]};
  const chosen = {u: {choice: keyA}, i: {choice: keyB}}, retained = {u: {choice: keyA, point: {...first, nodes: ['node-a']}}};
  const points = selectedDirectoryPoints(chosen, retained, [second]);
  const assignments = {u: {pointId: first.pointId, nodeId: 'node-a'}, i: {pointId: second.pointId, nodeId: 'node-a'}};
  const bound = applyComponentBindings(scene, ['u', 'i'], assignments, points);
  assert.deepEqual(bound.elements.map(element => [element.binding.pointId, element.binding.nodeId, element.binding.unit, element.binding.decimals]),
    [['voltage', 'node-a', 'kV', 2], ['current', 'node-a', 'A', 1]]);
  assert.deepEqual(validateScene(bound), []);
  assert.equal(scene.elements.every(element => !element.binding), true);
  assert.throws(() => applyComponentBindings(scene, ['u', 'i'], {...assignments, u: {...assignments.u, nodeId: 'unread-node'}}, points),
    error => error.code === 'COMPONENT_POINT_NOT_VISIBLE');
});
