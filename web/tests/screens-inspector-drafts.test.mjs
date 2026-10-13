import test from 'node:test';
import assert from 'node:assert/strict';
import {formatNumericValue, parseNumericDraft, submitNumericDraft} from '../features/screens/numeric-field.mjs';
import {commonSelectionValue, semanticEqual} from '../features/screens/common-selection-value.mjs';
import {reconcileSavedHistory} from '../features/screens/saved-history.mjs';
import {createScene, createElement, createHistory, commit, undo, redo} from '../features/screens/model.mjs';

test('incomplete drafts and non-numeric formats never reach the scene callback', () => {
  const calls = [];
  for (const text of ['', ' ', '-', '+', '.', '-.', '1e', '1e-', '0x10', 'NaN', 'Infinity', '1,2']) {
    const result = submitNumericDraft(text, {min: -100000, max: 100000}, value => calls.push(value));
    assert.equal(result.ok, false, text);
    assert.ok(result.error.length);
  }
  assert.deepEqual(calls, []);
});

test('complete negative, decimal and scientific drafts preserve the precise value', () => {
  for (const [text, expected] of [[' -18.75 ', -18.75], ['.125', .125], ['3.', 3], ['1.2345678901234567', 1.2345678901234567],
    ['1e-9', 1e-9], ['-1.5E+2', -150]]) {
    const calls = [], result = submitNumericDraft(text, {}, value => calls.push(value));
    assert.deepEqual(result, {ok: true, value: expected});
    assert.deepEqual(calls, [expected]);
    assert.equal(Number(formatNumericValue(expected)), expected);
  }
  assert.equal(formatNumericValue(undefined), '');
  assert.equal(formatNumericValue(Infinity), '');
});

test('range and integer validation reject before an atomic scene update', () => {
  const calls = [];
  for (const [text, constraints] of [['0', {min: 1, max: 10000}], ['10001', {min: 1, max: 10000}],
    ['0.25', {integer: true}], ['1e9999', {}], ['-100001', {min: -100000}]]) {
    assert.equal(submitNumericDraft(text, constraints, value => calls.push(value)).ok, false);
  }
  assert.deepEqual(calls, []);
  assert.deepEqual(parseNumericDraft('10000', {min: 1, max: 10000}), {ok: true, value: 10000});
  assert.deepEqual(parseNumericDraft('-100000', {min: -100000}), {ok: true, value: -100000});
});

test('scene-validation exceptions and explicit rejections stay field-local', () => {
  const validation = new Error('旋转图元不能直接改变宽度。');
  assert.deepEqual(submitNumericDraft('200', {min: 1}, () => {throw validation;}),
    {ok: false, error: validation.message});
  assert.equal(submitNumericDraft('200', {}, () => false).ok, false);
  assert.equal(submitNumericDraft('200', {}, () => {throw null;}).ok, false);
});

test('multi-selection reports mixed values instead of copying the first element', () => {
  const selected = [{x: 10, stroke: '#112233', label: '主变', binding: {pointId: 'p1', nodeId: 'n'}},
    {x: 20, stroke: '#112233', label: '馈线', binding: {nodeId: 'n', pointId: 'p1'}}];
  assert.deepEqual(commonSelectionValue(selected, 'x'), {value: undefined, mixed: true, empty: false});
  assert.deepEqual(commonSelectionValue(selected, 'label'), {value: undefined, mixed: true, empty: false});
  assert.deepEqual(commonSelectionValue(selected, 'stroke'), {value: '#112233', mixed: false, empty: false});
  assert.deepEqual(commonSelectionValue(selected, item => item.binding),
    {value: selected[0].binding, mixed: false, empty: false});
  assert.deepEqual(commonSelectionValue([], 'x'), {value: undefined, mixed: false, empty: true});
  assert.deepEqual(commonSelectionValue([{x: 0}], 'x'), {value: 0, mixed: false, empty: false});
});

test('semantic comparisons preserve array order and distinguish absent and explicit fields', () => {
  assert.equal(semanticEqual({a: [1, {x: 'a', y: null}], b: false}, {b: false, a: [1, {y: null, x: 'a'}]}), true);
  assert.equal(semanticEqual([1, 2], [2, 1]), false);
  assert.equal(semanticEqual({a: null}, {}), false);
  assert.equal(semanticEqual({a: 1}, {a: '1'}), false);
  assert.equal(semanticEqual([], {}), false);
});

const historyWithEdits = () => {
  const initial = {...createScene('project', 'screen', '历史验证'), elements: [{...createElement('rectangle'), id: 'box'}]};
  const moved = {...initial, elements: [{...initial.elements[0], x: 120}]};
  const resized = {...moved, elements: [{...moved.elements[0], width: 300}]};
  return commit(commit(createHistory(initial), moved, '移动'), resized, '调整宽度', {mergeKey: 'width', now: 100});
};

test('save preserves undo and redo even when the returned scene has reordered object fields', () => {
  const history = undo(historyWithEdits());
  const submitted = structuredClone(history.present);
  const saved = Object.fromEntries(Object.entries(submitted).reverse());
  const reconciled = reconcileSavedHistory(history, submitted, saved);
  assert.deepEqual(reconciled.past, history.past);
  assert.deepEqual(reconciled.future, history.future);
  assert.equal(reconciled.present, history.present);
  assert.equal(reconciled.presentLabel, '移动');
  assert.equal(redo(reconciled).present.elements[0].width, 300);
  assert.equal(undo(reconciled).present.elements[0].x, history.past.at(-1).elements[0].x);
  assert.equal(reconciled.mergeKey, '');
  assert.equal(reconciled.mergeAt, 0);
});

test('server normalization records a reversible history entry rather than discarding old edits', () => {
  const history = historyWithEdits(), submitted = structuredClone(history.present);
  const saved = {...submitted, name: '规范后的画面名'};
  const reconciled = reconcileSavedHistory(history, submitted, saved);
  assert.equal(reconciled.presentLabel, '服务端保存校准');
  assert.equal(reconciled.present.name, saved.name);
  assert.equal(reconciled.past.length, history.past.length + 1);
  assert.deepEqual(undo(reconciled).present, submitted);
  assert.equal(undo(undo(reconciled)).present.elements[0].width, history.past.at(-1).elements[0].width);
});

test('late save replies retain any newer local edit and the bounded history', () => {
  let history = historyWithEdits();
  const submitted = structuredClone(history.present);
  history = commit(history, {...submitted, name: '保存过程中继续编辑'}, '修改名称');
  const reconciled = reconcileSavedHistory(history, submitted, {...submitted, name: '服务端校准'});
  assert.equal(reconciled.present.name, '保存过程中继续编辑');
  assert.deepEqual(reconciled.past, history.past);
  for (let i = 0; i < 75; ++i) history = commit(history, {...history.present, name: `第${i}次`});
  const normalized = reconcileSavedHistory(history, history.present, {...history.present, name: '服务器校准'});
  assert.equal(normalized.past.length, 60);
});
