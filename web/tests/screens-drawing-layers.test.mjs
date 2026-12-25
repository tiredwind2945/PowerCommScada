import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, deleteElements, moveElements, validateScene} from '../features/screens/model.mjs';
import {addDrawingLayer, assignLayer, changeDrawingLayer, deleteDrawingLayer, drawingLayers,
  editorLayers, layerOf, placeOnCurrentLayer, protectedEditError} from '../features/screens/drawing-layers.mjs';
import {alignmentTargets, guidedMove} from '../features/screens/alignment-guides.mjs';
import {reorderElements} from '../features/screens/geometry.mjs';
import {pasteSelection, serializeSelection} from '../features/screens/editing.mjs';
import {captureComponent, instantiateComponent} from '../features/screens/components.mjs';

const sceneWith = (...elements) => ({...createScene('p', 's', '配电室'), elements});
const box = (id, extra = {}) => ({...createElement('rectangle', 11, 13), width: 20, height: 20, id, ...extra});
const layer = (id, extra = {}) => ({id, name: id, hidden: false, locked: false, ...extra});
const ids = scene => scene.elements.map(e => e.id);
const order = scene => [...scene.elements].sort((a, b) => a.layer - b.layer).map(e => e.id);
const valid = scene => assert.deepEqual(validateScene(scene), []);
const invalid = scene => assert.ok(validateScene(scene).length);

test('a legacy scene gets a writable base layer without changing the saved JSON', () => {
  const scene = sceneWith(box('a'), box('b'));
  const original = JSON.stringify(scene);
  const state = editorLayers(scene, 'deleted', 'deleted');
  assert.deepEqual(drawingLayers(scene), [layer('base', {name: '默认层'})]);
  assert.equal(state.current.id, 'base');
  assert.equal(state.isolated, '');
  assert.deepEqual(state.editableIds, ['a', 'b']);
  assert.equal(state.counts.get('base'), 2);
  assert.equal(state.canvas, scene);
  assert.equal(state.selectable, scene);
  assert.equal(layerOf(scene.elements[0]), 'base');
  valid(scene);
  assert.equal(JSON.stringify(scene), original);
});

test('layer definitions are bounded, exact and case sensitive, with UTF-16 name limits', () => {
  const scene = sceneWith(box('a'));
  const base = layer('base'), primary = layer('primary');
  const full = [base, primary, layer('Primary'), layer('a'.repeat(64), {name: '🌐'.repeat(24)}),
    ...Array.from({length: 60}, (_, i) => layer('x' + i))];
  const withLayers = drawingLayers => ({...scene, drawingLayers});
  valid(withLayers([base]));
  valid(withLayers(full));
  assert.throws(() => addDrawingLayer(withLayers(full), '更多'), /64/);
  for (const bad of [null, {}, [], [null], [primary, base], [...full, layer('extra')],
    [base, {...primary, id: 'base'}], [base, {...primary, name: 'base'}],
    [base, {...primary, extra: false}], [base, {...primary, hidden: 0}], [base, {...primary, locked: 'true'}],
    [{id: 'base', name: '默认', locked: false}]]) invalid(withLayers(bad));
  for (const id of ['', '_id', 'id ', 'a\n', 'x'.repeat(65), 1]) invalid(withLayers([base, {...primary, id}]));
  for (const name of ['', ' 设备', '设备　', '\ufeff层', 'a\tb', 'a\x7fb', 'a\x85b', '🌐'.repeat(24) + 'a', null])
    invalid(withLayers([base, {...primary, name}]));
});

test('only top-level elements may reference existing non-base layers', () => {
  const scene = sceneWith(box('a', {drawingLayerId: 'primary'}));
  invalid(scene);
  scene.drawingLayers = [layer('base'), layer('primary')];
  valid(scene);
  for (const ref of ['base', 'Primary', 'unknown', '', null, 1])
    invalid({...scene, elements: [box('a', {drawingLayerId: ref})]});
  const component = {schemaVersion: 1, id: 'control', name: '控制柜', width: 200, height: 200,
    elements: [box('control-1')], resources: []};
  valid({...scene, componentTemplates: [component]});
  invalid({...scene, componentTemplates: [{...component, elements: scene.elements}]});
  invalid({...scene, componentTemplates: [{...component, drawingLayers: scene.drawingLayers}]});
});

test('create, rename, assign and delete preserve stack order and reject unsafe targets', () => {
  const original = sceneWith(box('a', {layer: -5}), box('b', {layer: 9}));
  const added = addDrawingLayer(original, '  一次  ');
  const id = added.drawingLayers.at(-1).id;
  assert.equal(added.drawingLayers.at(-1).name, '一次');
  assert.throws(() => addDrawingLayer(added, '一次 '), /同名/);
  assert.throws(() => addDrawingLayer(added, '   '));
  assert.throws(() => changeDrawingLayer(added, 'base', {name: '一次'}), /同名/);
  assert.throws(() => changeDrawingLayer(added, 'missing', {name: '二次'}));
  const renamed = changeDrawingLayer(added, id, {name: ' 高压侧 '});
  assert.equal(renamed.drawingLayers.at(-1).name, '高压侧');
  for (const flag of ['hidden', 'locked'])
    assert.throws(() => assignLayer(changeDrawingLayer(renamed, id, {[flag]: true}), ['a'], id));
  assert.throws(() => assignLayer(renamed, ['a'], 'missing'));
  const assigned = assignLayer(renamed, ['a'], id);
  assert.deepEqual(assigned.elements, [{...original.elements[0], drawingLayerId: id}, original.elements[1]]);
  assert.throws(() => deleteDrawingLayer(assigned, id), /空层/);
  assert.throws(() => deleteDrawingLayer(assigned, 'base'));
  const cleared = assignLayer(assigned, ['a'], 'base');
  assert.deepEqual(cleared.elements, original.elements);
  assert.throws(() => deleteDrawingLayer(changeDrawingLayer(cleared, id, {locked: true}), id));
  const removed = deleteDrawingLayer(cleared, id);
  assert.deepEqual(removed.drawingLayers, drawingLayers(original));
  assert.ok(!Object.hasOwn(original, 'drawingLayers'));
  valid(removed);
});

test('hidden and locked members protect their whole group while only hidden items disappear', () => {
  const scene = sceneWith(box('visible', {groupId: 'pair'}), box('sibling', {groupId: 'pair', drawingLayerId: 'other'}), box('free'));
  for (const flag of ['hidden', 'locked']) {
    const drawing = {...scene, drawingLayers: [layer('base'), layer('other', {[flag]: true})]};
    const state = editorLayers(drawing, 'other');
    assert.equal(state.current.id, 'base');
    assert.deepEqual([...state.counts], [['base', 2], ['other', 1]]);
    assert.deepEqual(ids(state.canvas), flag === 'hidden' ? ['visible', 'free'] : ids(scene));
    assert.deepEqual(ids(state.selectable), ['free']);
    assert.deepEqual(state.protectedIds, new Set(['visible', 'sibling']));
    assert.match(protectedEditError(drawing, deleteElements(drawing, ['visible']), state), /受保护/);
    assert.equal(protectedEditError(drawing, moveElements(drawing, ['free'], 30, 0), state), '');
    assert.equal(protectedEditError(drawing, structuredClone(drawing), state), '');
  }
});

test('temporary isolation filters the canvas without persisting or overriding visibility', () => {
  const scene = {...sceneWith(box('a'), box('b', {drawingLayerId: 'other'})),
    drawingLayers: [layer('base'), layer('other')]};
  const original = structuredClone(scene);
  const solo = editorLayers(scene, 'base', 'other');
  assert.equal(solo.isolated, 'other');
  assert.equal(solo.current.id, 'other');
  assert.deepEqual(ids(solo.canvas), ['b']);
  assert.deepEqual(solo.editableIds, ['b']);
  assert.deepEqual(ids(editorLayers(scene, 'base', '').canvas), ['a', 'b']);
  assert.deepEqual(scene, original);
  const hidden = changeDrawingLayer(scene, 'other', {hidden: true});
  assert.equal(editorLayers(hidden, 'base', 'other').isolated, '');
  const blocked = changeDrawingLayer(hidden, 'base', {locked: true});
  const state = editorLayers(blocked);
  assert.equal(state.current, undefined);
  assert.deepEqual(state.editableIds, []);
  assert.throws(() => placeOnCurrentLayer(blocked, blocked, state), /没有可绘制/);
});

test('moving a visible bus cannot silently reshape or disconnect a protected feeder wire', () => {
  const source = createScene('x', 's', '出线', 'feeder');
  const bus = source.elements.find(e => e.kind === 'busbar');
  const feeder = source.elements.find(e => e.startAnchor?.elementId === bus.id);
  assert.equal(layerOf(feeder), 'feeders');
  for (const flag of ['locked', 'hidden']) {
    const scene = changeDrawingLayer(source, 'feeders', {[flag]: true});
    const state = editorLayers(scene, 'base');
    assert.ok(state.editableIds.includes(bus.id));
    const changed = moveElements(scene, [bus.id], 0, -40, false);
    valid(changed);
    assert.match(protectedEditError(scene, changed, state), /连线.*出线间隔/);
    assert.match(protectedEditError(scene, deleteElements(scene, [bus.id]), state), /连线.*出线间隔/);
    const title = scene.elements.find(e => e.kind === 'text');
    assert.equal(protectedEditError(scene, moveElements(scene, [title.id], 10, 0), state), '');
  }
});

test('clipboard and components shed source layer references and use the destination current layer', () => {
  const source = createScene('x', 's', '出线', 'feeder');
  const selection = [source.elements.find(e => e.kind === 'breaker').id];
  const snippet = serializeSelection(source, selection);
  const component = captureComponent(source, selection, '间隔');
  for (const payload of [snippet, component]) {
    assert.ok(payload.elements.length > 1);
    assert.ok(payload.elements.every(e => !Object.hasOwn(e, 'drawingLayerId')));
    assert.ok(!Object.hasOwn(payload, 'drawingLayers'));
  }
  assert.ok(source.elements.some(e => layerOf(e) === 'feeders'));
  const dest = addDrawingLayer(sceneWith(box('existing')), '新间隔');
  for (const inserted of [pasteSelection(dest, snippet, 300, 50).scene, instantiateComponent(dest, component, 300, 50)]) {
    const placed = placeOnCurrentLayer(dest, inserted, editorLayers(dest, 'layer-1'));
    valid(placed);
    assert.deepEqual(placed.elements[0], dest.elements[0]);
    assert.ok(placed.elements.slice(1).every(e => layerOf(e) === 'layer-1'));
    assert.ok(placed.elements.some(e => e.startAnchor && e.endAnchor));
    const onBase = placeOnCurrentLayer(dest, placed, editorLayers(dest, 'base'));
    assert.ok(onBase.elements.every(e => !Object.hasOwn(e, 'drawingLayerId')));
  }
});

test('pasting onto an unlocked layer preserves sparse z-values of protected objects', () => {
  const scene = {...sceneWith(box('fixed', {drawingLayerId: 'locked', layer: 10000})),
    drawingLayers: [layer('base'), layer('locked', {locked: true})]};
  const snippet = serializeSelection(sceneWith(box('source')), ['source']);
  const state = editorLayers(scene);
  const inserted = placeOnCurrentLayer(scene, pasteSelection(scene, snippet, 90, 90).scene, state);
  valid(inserted);
  assert.equal(protectedEditError(scene, inserted, state), '');
  assert.deepEqual(inserted.elements[0], scene.elements[0]);
  assert.equal(order(inserted).at(-1), inserted.elements[1].id);
});

test('stack changes cross protected layers without renumbering other elements, including tied z-values', () => {
  const scene = {...sceneWith(box('back', {layer: -10000, drawingLayerId: 'locked'}), box('move', {layer: 2}),
    box('middle', {layer: 2}), box('top', {layer: 10000, drawingLayerId: 'locked'})),
    drawingLayers: [layer('base'), layer('locked', {locked: true})]};
  const state = editorLayers(scene);
  const expected = {
    front: ['back', 'middle', 'top', 'move'], back: ['move', 'back', 'middle', 'top'],
    up: ['back', 'middle', 'move', 'top'], down: ['move', 'back', 'middle', 'top']
  };
  for (const [direction, sorted] of Object.entries(expected)) {
    const changed = reorderElements(scene, ['move'], direction, state.protectedIds);
    valid(changed);
    assert.deepEqual(order(changed), sorted);
    assert.equal(protectedEditError(scene, changed, state), '');
    assert.deepEqual(changed.elements.filter(e => e.id !== 'move'), scene.elements.filter(e => e.id !== 'move'));
    assert.throws(() => reorderElements(scene, ['back'], direction, state.protectedIds), /受保护/);
  }
});

test('guide threshold stays five screen pixels and aligned axes take priority over grid snapping', () => {
  const scene = sceneWith(box('a'), box('target', {x: 103, y: 200, width: 40, height: 40}));
  const targets = alignmentTargets(scene, ['a']);
  const move = (dx, dy, zoom, snap = true) => guidedMove(scene, ['a'], dx, dy, snap, {}, targets, zoom);
  const position = result => [result.scene.elements[0].x, result.scene.elements[0].y];
  const near = move(89, 25, 1);
  assert.deepEqual(position(near), [103, 40]);
  assert.deepEqual(near.guides, [{x1: 103, x2: 103, y1: 40, y2: 240}]);
  assert.deepEqual(position(move(89, 25, 2)), [100, 40]);
  assert.deepEqual(move(89, 25, 2).guides, []);
  assert.deepEqual(position(move(89.5, 25, 2, false)), [103, 38]);
  assert.deepEqual(position(move(89.4, 25, 2, false)), [100.4, 38]);
  const center = move(102, 197, 1);
  assert.deepEqual(position(center), [113, 210]);
  assert.deepEqual(center.guides, [{x1: 123, x2: 123, y1: 200, y2: 240}, {y1: 220, y2: 220, x1: 103, x2: 143}]);
  assert.deepEqual(move(81, 25, 1, false).guides, [], 'centers cannot snap to edges');
});

test('alignment uses visible geometry only and ignores wires, collector details and the moving group', () => {
  const scene = {...sceneWith(box('a', {groupId: 'g'}), box('b', {groupId: 'g', x: 51}),
    box('secret', {drawingLayerId: 'hidden'}), box('fixed', {drawingLayerId: 'locked', x: 120}),
    box('detail'), {...createElement('wire'), id: 'wire'}),
    drawingLayers: [layer('base'), layer('hidden', {hidden: true}), layer('locked', {locked: true})],
    collector: {devices: [{detailElementIds: ['detail']}]}};
  const {canvas} = editorLayers(scene);
  assert.equal(alignmentTargets(canvas, ['wire']), null);
  assert.deepEqual(alignmentTargets(canvas, ['a']), {
    moving: {x: [11, 41, 71], y: [13, 23, 33]},
    targets: [{x: [120, 130, 140], y: [13, 23, 33]}]
  });
  const moved = guidedMove(scene, ['a'], 13, 14, true, {}, null, 1);
  assert.deepEqual(moved.guides, []);
  assert.deepEqual(moved.scene, moveElements(scene, ['a'], 13, 14, true));
});
