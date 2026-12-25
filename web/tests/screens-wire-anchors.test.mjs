import test from 'node:test';
import assert from 'node:assert/strict';
import {alignElements, commit, createElement, createHistory, createScene, deleteElements,
  duplicateElements, moveElements, redo, undo, validateScene} from '../features/screens/model.mjs';
import {captureComponent, instantiateComponent, validateComponent} from '../features/screens/components.mjs';
import {nearestDrawiconTerminal} from '../features/screens/drawicon-geometry.mjs';
import {arrangeElements, pasteSelection, serializeSelection} from '../features/screens/editing.mjs';
import {moveWireEndpoint, resizeElement} from '../features/screens/geometry.mjs';
import {updateElementProperty} from '../features/screens/property-editing.mjs';
import {anchorPosition} from '../features/screens/wire-anchors.mjs';

function fixture() {
  const breaker = {...createElement('breaker', 100, 200), id: 'qf', width: 40, height: 60};
  const bus = {...createElement('busbar', 20, 56), id: 'bus', width: 400, height: 8};
  const wire = {...createElement('wire', 120, 60), id: 'link', width: 1, height: 140,
    points: [{x: 0, y: 0}, {x: 0, y: 140}],
    startAnchor: {elementId: 'bus', busRatio: .25}, endAnchor: {elementId: 'qf', terminal: 1}};
  // Deliberately put the wire before both of its targets.
  return {...createScene('p', 's', '接线'), elements: [wire, breaker, bus]};
}

const close = (a, b) => Math.abs(a - b) < 1e-7;
const world = wire => wire.points.map(p => ({x: wire.x + p.x, y: wire.y + p.y}));
function checkRoute(scene) {
  assert.deepEqual(validateScene(scene), []);
  const wire = scene.elements[0], points = world(wire);
  for (const [index, anchor] of [[0, wire.startAnchor], [-1, wire.endAnchor]]) {
    const target = scene.elements.find(e => e.id === anchor.elementId);
    const position = anchorPosition(target, anchor), endpoint = points.at(index);
    assert.ok(close(position.x, endpoint.x) && close(position.y, endpoint.y));
  }
  for (let i = 1; i < points.length; i++)
    assert.ok(close(points[i - 1].x, points[i].x) || close(points[i - 1].y, points[i].y));
  return points;
}

test('fixed terminals and finite busbar projections resolve in rotated world coordinates', () => {
  const [, breaker, bus] = fixture().elements;
  assert.deepEqual(anchorPosition(breaker, {elementId: 'qf', terminal: 2}), {x: 120, y: 260});
  assert.deepEqual(anchorPosition({...breaker, kind: 'drawiconSwitch'}, {elementId: 'qf', terminal: 0}), {x: 120, y: 200});
  assert.equal(anchorPosition(breaker, {elementId: 'other', terminal: 1}), null);
  const scene = {elements: [{...bus, rotation: 90}]};
  const snap = nearestDrawiconTerminal(scene, {x: 224, y: -40});
  assert.equal(snap.elementId, 'bus');
  assert.ok(close(snap.busRatio, .25) && close(snap.x, 220) && close(snap.y, -40) && close(snap.distance, 4));
  assert.equal(nearestDrawiconTerminal(scene, {x: 220, y: 265}).busRatio, 1);
  assert.equal(nearestDrawiconTerminal(scene, {x: 220, y: -145}).busRatio, 0);
  assert.equal(nearestDrawiconTerminal(scene, {x: 220, y: -155}), null);
});

test('saved anchors require an exact local target and matching endpoint, without repairing malformed scenes', () => {
  const scene = fixture(), [wire, breaker, bus] = scene.elements;
  const errors = patch => validateScene({...scene, elements: [{...wire, ...patch}, breaker, bus]});
  assert.deepEqual(errors({x: wire.x + 9e-6, y: wire.y - 9e-6}), []);
  for (const endAnchor of [null, false, 1, [], {}, {terminal: 1}, {elementId: 'qf'}, {elementId: 'qf', terminal: '1'},
    {elementId: 'qf', terminal: 0}, {elementId: 'qf', terminal: 1.1}, {elementId: 'qf', terminal: 1, extra: true},
    {elementId: 'qf', terminal: 1, busRatio: .25}, {elementId: 'qf', busRatio: .25}, {elementId: 'bus', terminal: 1},
    {elementId: 'link', terminal: 1}, {elementId: 'missing', terminal: 1}])
    assert.ok(errors({endAnchor}).some(message => message.includes('endAnchor')));
  for (const busRatio of [-.01, 1.1, NaN, null, '0.25'])
    assert.equal(anchorPosition(bus, {elementId: 'bus', busRatio}), null);
  for (const patch of [{x: wire.x + 2e-5}, {rotation: 360}, {rotation: -90}, {points: null}, {points: {}},
    {points: [null, {}]}, {endAnchor: wire.startAnchor, points: [{x: 0, y: 0}, {x: 0, y: 0}]}])
    assert.ok(errors(patch).length);
  assert.ok(validateScene({...scene, elements: [wire, {...breaker, startAnchor: wire.startAnchor}, bus]}).length);
  assert.ok(validateScene({...scene, elements: [wire, null, bus]}).length);
  assert.deepEqual(scene.elements[0].points, [{x: 0, y: 0}, {x: 0, y: 140}]);
});

test('moves keep terminals attached and routes orthogonal, including collapse and subsequent expansion', () => {
  const scene = fixture(), before = structuredClone(scene);
  const moved = moveElements(scene, ['qf'], 60, 0, false);
  assert.deepEqual(checkRoute(moved), [{x: 120, y: 60}, {x: 120, y: 130}, {x: 180, y: 130}, {x: 180, y: 200}]);
  const straight = moveElements(moved, ['qf'], -60, 0, false);
  checkRoute(straight);
  checkRoute(moveElements(straight, ['bus'], -22, 11, false));
  const together = moveElements(moved, ['qf', 'bus'], -10, 15, false);
  assert.deepEqual(checkRoute(together), world(moved.elements[0]).map(p => ({x: p.x - 10, y: p.y + 15})));
  assert.deepEqual(checkRoute(moveElements(moved, ['qf', 'bus', 'link'], -10, 15, false)), checkRoute(together));
  const history = commit(createHistory(scene), moved);
  assert.deepEqual(undo(history).present, before);
  assert.deepEqual(redo(undo(history)).present, moved);
  assert.deepEqual(scene, before);
});

test('resize, alignment and inspector mutations resolve their endpoints after applying all edits', () => {
  const scene = fixture();
  assert.equal(checkRoute(resizeElement(scene, 'bus', 'e', 80, 0, false))[0].x, 140);
  assert.equal(checkRoute(alignElements(scene, ['qf', 'bus'], 'left')).at(-1).x, 40);
  assert.equal(checkRoute(arrangeElements(scene, ['qf', 'bus'], 'width'))[0].x, 30);
  assert.equal(checkRoute(updateElementProperty(scene, ['qf'], 'rotation', 90)).at(-1).x, 150);
  assert.equal(checkRoute(updateElementProperty(scene, ['qf'], 'x', 230)).at(-1).x, 250);
  assert.equal(checkRoute(updateElementProperty(scene, ['bus', 'qf'], 'width', 160))[0].x, 60);
  assert.throws(() => updateElementProperty(scene, ['link'], 'rotation', 90), {code: 'WIRE_ROTATION_LOCKED'});
});

test('dragging explicitly rebinds or releases even at identical coordinates, and old wires stay free', () => {
  const scene = fixture(), [wire] = scene.elements;
  const free = moveWireEndpoint(scene, 'link', 1, {x: 120, y: 200}, false);
  assert.ok(!Object.hasOwn(free.elements[0], 'endAnchor'));
  const legacy = moveWireEndpoint(free, 'link', 0, {x: 120, y: 60}, false);
  assert.deepEqual(moveElements(legacy, ['qf', 'bus'], 10, 30).elements[0], legacy.elements[0]);
  const rebound = moveWireEndpoint(free, 'link', 1, {x: 120, y: 200, anchor: wire.endAnchor});
  assert.deepEqual(rebound, scene);
  const shifted = moveWireEndpoint(scene, 'link', 0, {x: 131, y: 63, anchor: {elementId: 'bus', busRatio: .28}});
  assert.ok(close(checkRoute(shifted)[0].x, 132));
  assert.equal(moveWireEndpoint(scene, 'link', 1, {x: 120, y: 60, anchor: wire.startAnchor}), scene);
  assert.equal(moveWireEndpoint(scene, 'link', 1, {x: 120, y: 60, anchor: {elementId: 'qf', terminal: 7}}), scene);
  const retained = deleteElements(scene, ['qf']);
  assert.deepEqual(validateScene(retained), []);
  assert.deepEqual(retained.elements[0], free.elements[0]);
});

test('duplicate, paste and component instances isolate references from original elements', () => {
  const scene = fixture(), ids = ['link', 'qf', 'bus'];
  const template = captureComponent(scene, ids, '馈线');
  assert.deepEqual(validateComponent(template), []);
  for (const result of [duplicateElements(scene, ids), pasteSelection(scene, serializeSelection(scene, ids), 600, 50).scene,
    instantiateComponent(scene, template, 700, 230)]) {
    assert.deepEqual(validateScene(result), []);
    const [wire, breaker, bus] = result.elements.slice(3);
    assert.notEqual(wire.id, 'link');
    assert.notEqual(breaker.id, 'qf');
    assert.notEqual(bus.id, 'bus');
    assert.deepEqual(wire.startAnchor, {elementId: bus.id, busRatio: .25});
    assert.deepEqual(wire.endAnchor, {elementId: breaker.id, terminal: 1});
  }
  for (const wire of [duplicateElements(scene, ['link', 'qf']).elements[3],
    serializeSelection(scene, ['link', 'qf']).elements[0], captureComponent(scene, ['link', 'qf'], '支线').elements[0]]) {
    assert.ok(!Object.hasOwn(wire, 'startAnchor'));
    assert.equal(wire.endAnchor.terminal, 1);
  }
  const external = {...template, elements: scene.elements.slice(0, 2)};
  assert.ok(validateScene({...scene, componentTemplates: [external]}).some(message => message.includes('startAnchor')));
});

test('isolating a wire in the inspector never cuts, moves or deletes the rest of its bay', () => {
  const scene = fixture(), [wire, breaker] = scene.elements;
  wire.groupId = breaker.groupId = 'bay';
  const only = {expandGroups: false}, ids = [wire.id];
  assert.equal(serializeSelection(scene, ids, only).elements.length, 1);
  const copied = duplicateElements(scene, ids, only);
  assert.equal(copied.elements.length, 4);
  assert.equal(copied.elements.at(-1).endAnchor, undefined);
  assert.deepEqual(validateScene(copied), []);
  const moved = moveElements(scene, ids, 60, 20, false, only);
  assert.deepEqual(moved.elements[1], breaker);
  checkRoute(moved);
  assert.deepEqual(deleteElements(scene, ids, only).elements.map(e => e.id), ['qf', 'bus']);
  assert.deepEqual(deleteElements(scene, ids).elements.map(e => e.id), ['bus']);
});
