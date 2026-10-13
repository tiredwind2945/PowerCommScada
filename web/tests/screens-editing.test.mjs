import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {createElement, createScene, validateScene, createHistory, commit, undo, redo,
  historySteps, jumpHistory} from '../features/screens/model.mjs';
import {elementBounds, selectionBounds} from '../features/screens/geometry.mjs';
import {arrangeElements, serializeSelection, normalizeSelectionSnippet, pasteSelection, ScreenEditError} from '../features/screens/editing.mjs';

const sceneWith = (...elements) => ({...createScene('project', 'screen', '排列验证'), elements});
const rectangle = (id, x, y, width, height, extra = {}) => ({...createElement('rectangle', x, y), id, width, height, ...extra});
const near = (a, b) => assert.ok(Math.abs(a - b) < 1e-7, `${a} ≈ ${b}`);
const fails = (fn, code) => assert.throws(fn, error => error instanceof ScreenEditError && error.code === code);
const pngBase64 = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/l9sAAAAASUVORK5CYII=';
const imageResource = (id = 'image-1') => ({id, mediaType: 'image/png', dataBase64: pngBase64,
  sha256: createHash('sha256').update(Buffer.from(pngBase64, 'base64')).digest('hex')});

test('alignment uses the requested reference group rather than the overall selection bounds', () => {
  const first = rectangle('a', 100, 100, 50, 40, {groupId: 'reference'});
  const second = rectangle('b', 200, 150, 50, 40, {groupId: 'reference'});
  const other = rectangle('c', 500, 300, 30, 20);
  const scene = sceneWith(first, second, other), before = structuredClone(scene);
  for (const mode of ['left', 'right', 'top', 'bottom', 'center', 'middle']) {
    const result = arrangeElements(scene, [other.id, first.id], mode, second.id);
    const reference = selectionBounds(result, [first.id]), moved = elementBounds(result.elements[2]);
    assert.deepEqual(result.elements.slice(0, 2), scene.elements.slice(0, 2));
    if (mode === 'left' || mode === 'right') near(moved[mode], reference[mode]);
    if (mode === 'top' || mode === 'bottom') near(moved[mode], reference[mode]);
    if (mode === 'center') near(moved.left + moved.right, reference.left + reference.right);
    if (mode === 'middle') near(moved.top + moved.bottom, reference.top + reference.bottom);
    assert.deepEqual(validateScene(result), []);
  }
  assert.deepEqual(scene, before);
});

test('same size scales every member of a group and preserves its relative geometry', () => {
  const reference = rectangle('reference', 100, 100, 200, 100);
  const first = rectangle('a', 400, 200, 40, 20, {groupId: 'g'});
  const second = rectangle('b', 460, 230, 40, 20, {groupId: 'g'});
  const scene = sceneWith(reference, first, second), before = structuredClone(scene);
  const result = arrangeElements(scene, ['reference', 'a'], 'size');
  assert.deepEqual(['x', 'y', 'width', 'height'].map(key => result.elements[1][key]), [400, 200, 80, 40]);
  assert.deepEqual(['x', 'y', 'width', 'height'].map(key => result.elements[2][key]), [520, 260, 80, 40]);
  assert.equal(selectionBounds(result, ['a']).width, 200);
  assert.equal(selectionBounds(result, ['a']).height, 100);
  assert.deepEqual(validateScene(result), []);
  const width = arrangeElements(scene, ['reference', 'a'], 'width');
  assert.equal(width.elements[1].height, 20); assert.equal(width.elements[2].y, 230);
  const height = arrangeElements(scene, ['reference', 'a'], 'height');
  assert.equal(height.elements[1].width, 40); assert.equal(height.elements[2].x, 460);
  assert.deepEqual(scene, before);
});

test('same size transforms wire points including negative coordinates and retains orthogonal segments', () => {
  const reference = rectangle('reference', 100, 100, 200, 100);
  const wire = {...createElement('wire', 400, 300), id: 'wire', width: 100, height: 50,
    points: [{x: -20, y: 0}, {x: 80, y: 0}, {x: 80, y: 50}]};
  const result = arrangeElements(sceneWith(reference, wire), ['reference', 'wire'], 'size');
  assert.deepEqual(result.elements[1].points, [{x: -40, y: 0}, {x: 160, y: 0}, {x: 160, y: 100}]);
  assert.equal(result.elements[1].x, 420);
  assert.equal(elementBounds(result.elements[1]).left, 380);
  assert.equal(result.elements[1].width, 200);
  assert.equal(result.elements[1].height, 100);
  assert.deepEqual(validateScene(result), []);
});

test('equal width and height scale fixed artwork and every member of its group uniformly', () => {
  const reference = rectangle('reference', 100, 100, 200, 100);
  const device = {...createElement('scSmokeDetector', 400, 200), id: 'device', width: 40, height: 20, groupId: 'g'};
  const label = rectangle('label', 460, 230, 40, 20, {groupId: 'g'});
  const scene = sceneWith(reference, device, label), before = structuredClone(scene);
  for (const mode of ['width', 'height', 'size']) {
    const result = arrangeElements(scene, ['reference', 'device'], mode);
    assert.deepEqual(result.elements[0], reference);
    assert.deepEqual(['x', 'y', 'width', 'height'].map(key => result.elements[1][key]), [400, 200, 80, 40]);
    assert.deepEqual(['x', 'y', 'width', 'height'].map(key => result.elements[2][key]), [520, 260, 80, 40]);
    assert.deepEqual(validateScene(result), []);
  }
  const lone = {...device, groupId: undefined}; delete lone.groupId;
  const width = arrangeElements(sceneWith(reference, lone), ['reference', 'device'], 'width').elements[1];
  near(width.width, 200); near(width.height, 100);
  const tallReference = {...reference, width: 300, height: 200};
  const height = arrangeElements(sceneWith(tallReference, lone), ['reference', 'device'], 'height').elements[1];
  near(height.width, 400); near(height.height, 200);
  assert.deepEqual(scene, before);
});

test('equal size rejects mismatched fixed-artwork ratios atomically, including mixed groups', () => {
  const reference = rectangle('reference', 100, 100, 200, 100);
  const simple = rectangle('simple', 400, 100, 20, 20);
  const device = {...createElement('isoPowerTransformer', 500, 200), id: 'device', width: 40, height: 40};
  const scene = sceneWith(reference, simple, device), before = structuredClone(scene);
  fails(() => arrangeElements(scene, ['reference', 'simple', 'device'], 'size'), 'ASPECT_RATIO_MISMATCH');
  assert.deepEqual(scene, before, 'an earlier resizable unit must not be partially applied');
  const mixed = sceneWith(reference, {...device, groupId: 'g'}, rectangle('label', 560, 200, 40, 40, {groupId: 'g'}));
  // The whole group is 100×40, so even though its device is square its reference ratio differs.
  fails(() => arrangeElements(mixed, ['reference', 'device'], 'size'), 'ASPECT_RATIO_MISMATCH');
  const rotated = sceneWith(reference, {...device, width: 40, height: 20, rotation: 180});
  fails(() => arrangeElements(rotated, ['reference', 'device'], 'width'), 'ROTATED_RESIZE_UNSUPPORTED');
  const oversized = sceneWith(rectangle('reference', 0, 0, 10000, 10000),
    {...device, width: 1, height: 10000});
  fails(() => arrangeElements(oversized, ['reference', 'device'], 'width'), 'SCENE_INVALID');
});

test('distribution fixes both outside units and calculates equal gaps from actual unequal sizes', () => {
  const elements = [rectangle('a', 0, 100, 100, 40), rectangle('b', 220, 110, 20, 50),
    rectangle('c', 260, 120, 60, 60), rectangle('d', 500, 130, 120, 70)];
  const scene = sceneWith(...elements), result = arrangeElements(scene, elements.map(element => element.id), 'distributeX');
  assert.deepEqual(result.elements[0], elements[0]); assert.deepEqual(result.elements[3], elements[3]);
  const boxes = result.elements.map(elementBounds);
  near(boxes[1].left - boxes[0].right, boxes[2].left - boxes[1].right);
  near(boxes[2].left - boxes[1].right, boxes[3].left - boxes[2].right);
  assert.deepEqual(result.elements.map(element => element.y), elements.map(element => element.y));
  const vertical = sceneWith(...elements.map((element, index) => ({...element, y: [0, 210, 280, 500][index]})));
  const distributed = arrangeElements(vertical, elements.map(element => element.id), 'distributeY');
  const verticalBoxes = distributed.elements.map(elementBounds);
  near(verticalBoxes[1].top - verticalBoxes[0].bottom, verticalBoxes[2].top - verticalBoxes[1].bottom);
  near(verticalBoxes[2].top - verticalBoxes[1].bottom, verticalBoxes[3].top - verticalBoxes[2].bottom);
  assert.deepEqual(validateScene(distributed), []);
});

test('distribution treats a complete group as one unit without separating its members', () => {
  const scene = sceneWith(rectangle('left', 0, 100, 100, 50), rectangle('g1', 190, 100, 20, 50, {groupId: 'g'}),
    rectangle('g2', 220, 120, 20, 30, {groupId: 'g'}), rectangle('right', 400, 100, 100, 50));
  const result = arrangeElements(scene, ['left', 'g1', 'right'], 'distributeX');
  assert.equal(result.elements[2].x - result.elements[1].x, 30);
  assert.equal(result.elements[2].y - result.elements[1].y, 20);
  const box = selectionBounds(result, ['g1']);
  near(box.left - 100, 400 - box.right);
});

test('invalid selections, rotated resizing and overflowing coordinates reject the whole operation', () => {
  const scene = sceneWith(rectangle('ref', 0, 0, 200, 100), rectangle('valid', 500, 100, 50, 20),
    rectangle('rotated', 700, 100, 50, 20, {rotation: 30}));
  const before = structuredClone(scene);
  fails(() => arrangeElements(scene, ['ref', 'valid', 'rotated'], 'size'), 'ROTATED_RESIZE_UNSUPPORTED');
  fails(() => arrangeElements(scene, ['missing'], 'left'), 'SELECTION_INVALID');
  fails(() => arrangeElements(scene, ['valid'], 'left', 'ref'), 'REFERENCE_INVALID');
  fails(() => arrangeElements(scene, ['ref', 'valid'], 'script'), 'ARRANGE_MODE_INVALID');
  const boundary = sceneWith(rectangle('ref', 100000, 0, 100, 50),
    rectangle('a', 0, 0, 10, 50, {groupId: 'g'}), rectangle('b', 100, 0, 10, 50, {groupId: 'g'}));
  fails(() => arrangeElements(boundary, ['ref', 'a'], 'left'), 'SCENE_INVALID');
  const wire = {...createElement('wire'), id: 'vertical', width: 1, height: 100, points: [{x: 0, y: 0}, {x: 0, y: 100}]};
  fails(() => arrangeElements(sceneWith(wire, rectangle('r', 300, 0, 50, 50)), ['vertical', 'r'], 'width'), 'DEGENERATE_GEOMETRY');
  fails(() => arrangeElements({...scene, width: NaN}, ['ref', 'valid'], 'left'), 'SCENE_INVALID');
  assert.deepEqual(scene, before);
});

function copyScene() {
  const slot = {key: 'temperature', label: '温度', property: 'value', unit: '°C', decimals: 1};
  const image = {...createElement('image', 100, 120), id: 'image', groupId: 'unit', resourceId: 'image-1',
    bindingSlot: slot, binding: {pointId: 'live-point', nodeId: 'live-node', property: 'value', unit: '°C', decimals: 1, states: []}, linkScreenId: 'other-screen'};
  const label = {...createElement('text', 280, 150), id: 'label', groupId: 'unit', text: '设备'};
  const privateImage = {...createElement('image', 500, 400), id: 'private-image', resourceId: 'private-image'};
  return {...sceneWith(image, label, privateImage), resources: [imageResource(), imageResource('private-image')]};
}

test('selection serialization copies the group and resource closure while stripping live bindings and navigation', () => {
  const scene = copyScene(), before = structuredClone(scene);
  const snippet = serializeSelection(scene, ['image']);
  assert.deepEqual(Object.keys(snippet), ['schemaVersion', 'type', 'elements', 'resources']);
  assert.equal(snippet.elements.length, 2);
  assert.equal(snippet.resources.length, 1);
  assert.equal(Object.hasOwn(snippet.elements[0], 'binding'), false);
  assert.equal(Object.hasOwn(snippet.elements[0], 'linkScreenId'), false);
  assert.deepEqual(snippet.elements[0].bindingSlot, scene.elements[0].bindingSlot);
  assert.equal(Object.hasOwn(snippet, 'projectId'), false);
  assert.deepEqual(normalizeSelectionSnippet(JSON.stringify(snippet)), snippet);
  snippet.elements[0].bindingSlot.label = '外部修改';
  assert.deepEqual(scene, before);
});

test('paste assigns independent element, group and resource IDs and preserves target scope and image resources', () => {
  const source = copyScene(), snippet = serializeSelection(source, ['image']);
  const existing = {...createElement('image', 20, 30), id: 'target-image', resourceId: 'image-1', layer: 10000};
  const target = {...sceneWith(existing), projectId: 'target-project', screenId: 'target-screen', name: '目标', resources: [imageResource()]};
  const before = structuredClone(target), sourceBefore = structuredClone(snippet);
  const result = pasteSelection(target, snippet, 400, 500);
  assert.equal(result.scene.projectId, 'target-project'); assert.equal(result.scene.screenId, 'target-screen');
  assert.equal(result.scene.name, '目标');
  assert.equal(result.ids.length, 2);
  assert.equal(result.ids.some(id => source.elements.some(element => element.id === id) || target.elements.some(element => element.id === id)), false);
  const inserted = result.scene.elements.filter(element => result.ids.includes(element.id));
  assert.equal(inserted[0].groupId, inserted[1].groupId); assert.notEqual(inserted[0].groupId, 'unit');
  assert.notEqual(inserted[0].resourceId, 'image-1');
  assert.deepEqual(result.scene.resources[0], target.resources[0]);
  assert.deepEqual(inserted[0].bindingSlot, source.elements[0].bindingSlot);
  const box = selectionBounds(result.scene, result.ids); near(box.left, 400); near(box.top, 500);
  assert.equal(inserted[1].x - inserted[0].x, 180); assert.equal(inserted[1].y - inserted[0].y, 30);
  assert.deepEqual(result.scene.elements.map(element => element.layer), [0, 1, 2]);
  assert.deepEqual(validateScene(result.scene), []);
  assert.deepEqual(target, before); assert.deepEqual(snippet, sourceBefore);
});

test('normalization rejects executable/remote fields, real bindings, unused resources and unknown versions', () => {
  const basic = serializeSelection(sceneWith(rectangle('r', 0, 0, 20, 30)), ['r']);
  for (const mutate of [value => {value.extra = 'metadata';}, value => {value.elements[0].script = 'run()';},
    value => {value.elements[0].url = 'https://example.test/remote';}]) {
    const value = structuredClone(basic); mutate(value); assert.throws(() => normalizeSelectionSnippet(value), ScreenEditError);
  }
  for (const field of ['binding', 'linkScreenId']) {
    const value = structuredClone(basic); value.elements[0][field] = 'real-reference';
    fails(() => normalizeSelectionSnippet(value), 'SNIPPET_BINDING_FORBIDDEN');
  }
  fails(() => normalizeSelectionSnippet({...basic, resources: [imageResource()]}), 'SNIPPET_RESOURCE_CLOSURE');
  fails(() => normalizeSelectionSnippet({...basic, schemaVersion: 2}), 'SNIPPET_INVALID');
  fails(() => normalizeSelectionSnippet(' '.repeat(2097153)), 'SNIPPET_TOO_LARGE');
  fails(() => normalizeSelectionSnippet('not-json'), 'SNIPPET_INVALID');
  fails(() => serializeSelection(sceneWith(rectangle('r', 0, 0, 20, 30)), []), 'SELECTION_EMPTY');
});

test('paste refuses element/resource/coordinate overflow without modifying the target', () => {
  const source = copyScene(), snippet = serializeSelection(source, ['image']);
  const resources = Array.from({length: 16}, (_, index) => imageResource(`image-${index}`));
  const image = {...createElement('image'), resourceId: resources[0].id};
  const fullResources = {...sceneWith(image), resources}, before = structuredClone(fullResources);
  fails(() => pasteSelection(fullResources, snippet, 0, 0), 'PASTE_CAPACITY_EXCEEDED');
  const fullElements = sceneWith(...Array.from({length: 1999}, (_, index) => rectangle(`r-${index}`, 0, 0, 10, 10)));
  fails(() => pasteSelection(fullElements, snippet, 0, 0), 'PASTE_CAPACITY_EXCEEDED');
  fails(() => pasteSelection(sceneWith(), snippet, 100000, 100000), 'SCENE_INVALID');
  fails(() => pasteSelection(sceneWith(), snippet, NaN, 0), 'PASTE_POSITION_INVALID');
  assert.deepEqual(fullResources, before);
});

test('named history exposes every recoverable state and jumps in either direction without changing snapshots', () => {
  const scene = sceneWith(rectangle('r', 0, 0, 20, 30));
  let history = createHistory(scene);
  history = commit(history, {...scene, name: '移动后的画面'}, '移动图元');
  history = commit(history, {...history.present, name: '绑定后的画面'}, '修改点位绑定');
  const before = structuredClone(history);
  assert.deepEqual(historySteps(history), [
    {index: 0, label: '初始状态', current: false},
    {index: 1, label: '移动图元', current: false},
    {index: 2, label: '修改点位绑定', current: true},
  ]);
  const original = jumpHistory(history, 0);
  assert.deepEqual(original.present, scene);
  assert.equal(original.presentLabel, '初始状态');
  const moved = jumpHistory(original, 1);
  assert.equal(moved.present.name, '移动后的画面');
  assert.deepEqual(jumpHistory(moved, 2).present, history.present);
  assert.deepEqual(history, before);
  for (const index of [-1, 3, 0.5, NaN]) assert.throws(() => jumpHistory(history, index), RangeError);
});

test('continuous property edits merge only with the same explicit key and within the allowed window', () => {
  const scene = sceneWith(rectangle('r', 0, 0, 20, 30));
  let history = createHistory(scene);
  history = commit(history, {...scene, name: 'A'}, '修改名称', {mergeKey: 'name', now: 100});
  history = commit(history, {...scene, name: 'AB'}, '修改名称', {mergeKey: 'name', now: 300});
  assert.equal(history.past.length, 1);
  assert.equal(undo(history).present.name, scene.name);
  history = commit(history, {...history.present, width: 1300}, '修改宽度', {mergeKey: 'width', now: 400});
  assert.equal(history.past.length, 2);
  history = commit(history, {...history.present, width: 1400}, '修改宽度', {mergeKey: 'width', now: 2000});
  assert.equal(history.past.length, 3);
  const restored = redo(undo(history));
  const afterUndoRedo = commit(restored, {...restored.present, width: 1500}, '修改宽度', {mergeKey: 'width', now: 2100});
  assert.equal(afterUndoRedo.past.length, 4, 'undo/redo breaks an old input merge session');
  assert.equal(commit(afterUndoRedo, afterUndoRedo.present, '无变化'), afterUndoRedo);
});

test('history labels follow the bounded snapshots and branching discards the old future', () => {
  const scene = sceneWith(rectangle('r', 0, 0, 20, 30));
  let history = createHistory(scene);
  for (let index = 1; index <= 80; index++) history = commit(history, {...scene, name: `画面${index}`}, `操作${index}`);
  assert.equal(history.past.length, 60); assert.equal(history.pastLabels.length, 60);
  assert.equal(historySteps(history).length, 61);
  assert.equal(historySteps(history)[0].label, '操作20');
  assert.equal(historySteps(history).at(-1).label, '操作80');
  history = jumpHistory(history, 40);
  history = commit(history, {...history.present, name: '新分支'}, '新的编辑');
  assert.equal(history.future.length, 0); assert.equal(history.futureLabels.length, 0);
  assert.equal(history.presentLabel, '新的编辑');
  assert.equal(history.pastLabels.length, history.past.length);
});

test('legacy history shapes remain compatible and names stay local to history metadata', () => {
  const a = sceneWith(rectangle('r', 0, 0, 20, 30)), b = {...a, name: 'B'}, c = {...a, name: 'C'};
  const history = {past: [a], present: b, future: [c]};
  assert.deepEqual(jumpHistory(history, 0).present, a);
  assert.deepEqual(jumpHistory(history, 2).present, c);
  const named = commit(history, {...b, name: 'D'}, '长'.repeat(200));
  assert.equal(named.presentLabel.length, 128);
  assert.equal(Object.hasOwn(named.present, 'presentLabel'), false);
  assert.deepEqual(validateScene(named.present), []);
});
