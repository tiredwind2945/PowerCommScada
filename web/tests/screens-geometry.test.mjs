import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, moveElements, alignElements, validateScene} from '../features/screens/model.mjs';
import {elementBounds, selectionBounds, marqueeSelection, resizeElement, moveWireEndpoint,
  reorderElements, fitZoom} from '../features/screens/geometry.mjs';

const sceneWith = (...elements) => ({...createScene('p', 's', '几何验证'), elements});
const near = (a, b) => assert.ok(Math.abs(a - b) < 1e-7, `${a} ≈ ${b}`);
const order = scene => [...scene.elements].sort((a, b) => a.layer - b.layer).map(e => e.id);

test('rotation uses the declared center and negative wire coordinates determine actual extents', () => {
  const rotated = {...createElement('rectangle', 100, 200), width: 100, height: 40, rotation: 90};
  const r = elementBounds(rotated);
  near(r.left, 130); near(r.top, 170); near(r.right, 170); near(r.bottom, 270);
  const wire = {...createElement('wire', 100, 200), width: 80, height: 60,
    points: [{x: -30, y: -20}, {x: 80, y: -20}, {x: 80, y: 60}]};
  assert.deepEqual(elementBounds(wire), {left: 70, top: 180, right: 180, bottom: 260,
    x: 70, y: 180, width: 110, height: 80});
  const rotatedWire = elementBounds({...wire, rotation: 90});
  near(rotatedWire.left, 110); near(rotatedWire.right, 190); near(rotatedWire.top, 160); near(rotatedWire.bottom, 270);
});

test('bounds and reverse marquee include complete groups while respecting actual rotated and wire extents', () => {
  const wire = {...createElement('wire', 100, 100), groupId: 'g', points: [{x: -70, y: 0}, {x: 0, y: 0}]};
  const label = {...createElement('text', 500, 300), groupId: 'g'};
  const rotated = {...createElement('rectangle', 200, 200), width: 100, height: 20, rotation: 90};
  const far = createElement('rectangle', 900, 600);
  const scene = sceneWith(wire, label, rotated, far);
  assert.equal(selectionBounds(scene, [wire.id]).right, 680);
  assert.deepEqual(marqueeSelection(scene, {x: 50, y: 110, width: -20, height: -20}), [wire.id, label.id]);
  assert.deepEqual(marqueeSelection(scene, {x: 245, y: 155, width: 10, height: 10}), [rotated.id]);
  assert.equal(selectionBounds(scene, []), null);
});

test('eight resize handles preserve the opposite sides and remain independent of their initial snapshot', () => {
  const e = {...createElement('rectangle', 100, 100), width: 100, height: 80};
  const scene = sceneWith(e), snapshot = structuredClone(scene);
  const expected = {
    nw: [110, 120, 90, 60], n: [100, 120, 100, 60], ne: [100, 120, 110, 60],
    e: [100, 100, 110, 80], se: [100, 100, 110, 100], s: [100, 100, 100, 100],
    sw: [110, 100, 90, 100], w: [110, 100, 90, 80],
  };
  for (const [handle, result] of Object.entries(expected)) {
    const resized = resizeElement(scene, e.id, handle, 10, 20, false);
    assert.deepEqual(['x', 'y', 'width', 'height'].map(k => resized.elements[0][k]), result, handle);
    assert.deepEqual(validateScene(resized), []);
  }
  assert.deepEqual(scene, snapshot);
});

test('resize snaps dragged edges, limits dimensions and stops at one unit instead of flipping', () => {
  const e = {...createElement('rectangle', 100, 100), width: 100, height: 80};
  const scene = sceneWith(e);
  const snapped = resizeElement(scene, e.id, 'se', 11, 11);
  assert.equal(snapped.elements[0].width, 120); assert.equal(snapped.elements[0].height, 100);
  const smallest = resizeElement(scene, e.id, 'nw', 999999, 999999, false);
  assert.equal(smallest.elements[0].x, 199); assert.equal(smallest.elements[0].y, 179);
  assert.equal(smallest.elements[0].width, 1); assert.equal(smallest.elements[0].height, 1);
  const largest = resizeElement(scene, e.id, 'se', 999999, 999999, false);
  assert.equal(largest.elements[0].width, 10000); assert.equal(largest.elements[0].height, 10000);
  assert.deepEqual(validateScene(largest), []);
  assert.equal(resizeElement(sceneWith({...e, rotation: 30}), e.id, 'se', 10, 20).elements[0].width, 100);
  assert.equal(resizeElement(scene, e.id, 'bad', 10, 20), scene);
  assert.equal(resizeElement(scene, e.id, 'e', NaN, 20), scene);
});

test('fixed artwork keeps its current ratio at all eight handles and anchors the opposite corner or side center', () => {
  const e = {...createElement('isoPowerTransformer', 100, 100), width: 100, height: 80};
  const scene = sceneWith(e), before = structuredClone(scene);
  const expected = {nw: [80, 84], n: [90, 84], ne: [100, 84], e: [100, 92],
    se: [100, 100], s: [90, 100], sw: [80, 100], w: [80, 92]};
  for (const [handle, [x, y]] of Object.entries(expected)) {
    const dx = handle.includes('w') ? -20 : 20, dy = handle.includes('n') ? -16 : 16;
    const result = resizeElement(scene, e.id, handle, dx, dy, false);
    const resized = result.elements[0];
    near(resized.x, x); near(resized.y, y); near(resized.width, 120); near(resized.height, 96);
    assert.deepEqual(validateScene(result), []);
  }
  assert.deepEqual(scene, before);
  const corner = resizeElement(scene, e.id, 'se', 40, 0, false).elements[0];
  near(corner.width / 100, 1 + 4000 / 16400);
  near(corner.width / corner.height, 100 / 80);
});

test('single-axis fixed artwork resizing preserves legacy proportions and snaps only the dragged edge', () => {
  const e = {...createElement('scSmokeDetector', 103, 98), width: 137, height: 31};
  const scene = sceneWith(e);
  const widthInput = resizeElement(scene, e.id, 'e', 137, 0, false).elements[0];
  near(widthInput.width, 274); near(widthInput.height, 62);
  near(widthInput.x, 103); near(widthInput.y + widthInput.height / 2, e.y + e.height / 2);
  const heightInput = resizeElement(scene, e.id, 's', 0, 31, false).elements[0];
  near(heightInput.width, 274); near(heightInput.height, 62);
  near(heightInput.y, 98); near(heightInput.x + heightInput.width / 2, e.x + e.width / 2);
  const snapped = resizeElement(scene, e.id, 'e', 21, 999).elements[0];
  near(snapped.x + snapped.width, 260); near(snapped.width / snapped.height, 137 / 31);
  const picture = {...createElement('image', 100, 100), width: 300, height: 100};
  const imageResized = resizeElement(sceneWith(picture), picture.id, 's', 0, 50, false).elements[0];
  near(imageResized.width, 450); near(imageResized.height, 150);
  assert.equal(resizeElement(sceneWith({...e, rotation: 30}), e.id, 'se', 50, 20).elements[0].width, 137);
});

test('fixed artwork resizing limits both dimensions and coordinates without flipping or changing ratio', () => {
  for (const [width, height] of [[100, 80], [137, 31], [1, 10000], [10000, 1]]) {
    for (const [x, y] of [[-100000, -100000], [100000, 100000], [100, 100]]) {
      const e = {...createElement('isoPowerTransformer', x, y), width, height};
      const scene = sceneWith(e);
      for (const handle of ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w']) {
        for (const delta of [-1e8, 1e8]) {
          const result = resizeElement(scene, e.id, handle, delta, delta, false), resized = result.elements[0];
          assert.deepEqual(validateScene(result), [], `${width}×${height}, ${x}, ${y}, ${handle}, ${delta}`);
          near(resized.width / resized.height, width / height);
          assert.ok(resized.width >= 1 && resized.width <= 10000 && resized.height >= 1 && resized.height <= 10000);
        }
      }
    }
  }
});

test('resizing a wire transforms the real polyline including negative points and preserves orthogonal segments', () => {
  const wire = {...createElement('wire', 100, 100), width: 120, height: 80,
    points: [{x: -40, y: -20}, {x: 120, y: -20}, {x: 120, y: 80}]};
  const scene = sceneWith(wire), before = structuredClone(scene);
  const resized = resizeElement(scene, wire.id, 'se', 160, 100, false);
  const e = resized.elements[0];
  assert.equal(e.x, 60); assert.equal(e.y, 80); assert.equal(e.width, 320); assert.equal(e.height, 200);
  assert.deepEqual(e.points, [{x: 0, y: 0}, {x: 320, y: 0}, {x: 320, y: 200}]);
  assert.deepEqual(validateScene(resized), []);
  assert.deepEqual(scene, before);
  const vertical = {...wire, points: [{x: 0, y: 0}, {x: 0, y: 80}], width: 1};
  const stretched = resizeElement(sceneWith(vertical), wire.id, 's', 0, 40, false).elements[0];
  assert.equal(stretched.points[1].y, 120); assert.equal(stretched.width, 1);
});

test('moving a terminal preserves its neighbor segment and inserts an elbow for a straight wire', () => {
  const wire = {...createElement('wire', 100, 100), points: [{x: 0, y: 0}, {x: 120, y: 0}, {x: 120, y: 80}]};
  const scene = sceneWith(wire), before = structuredClone(scene);
  const moved = moveWireEndpoint(scene, wire.id, 2, {x: 264, y: 206});
  assert.deepEqual(moved.elements[0].points, [{x: 0, y: 0}, {x: 160, y: 0}, {x: 160, y: 100}]);
  assert.deepEqual(validateScene(moved), []);
  assert.deepEqual(scene, before);
  const straight = {...wire, width: 1, points: [{x: 0, y: 0}, {x: 0, y: 80}]};
  const elbow = moveWireEndpoint(sceneWith(straight), wire.id, 1, {x: 140, y: 220}, false);
  assert.deepEqual(elbow.elements[0].points, [{x: 0, y: 0}, {x: 40, y: 0}, {x: 40, y: 120}]);
  assert.deepEqual(validateScene(elbow), []);
  assert.equal(moveWireEndpoint(scene, wire.id, 1, {x: 140, y: 200}), scene);
});

test('snapping group movement uses wire extents and preserves offsets even at coordinate boundaries', () => {
  const wire = {...createElement('wire', 100, 100), groupId: 'g', points: [{x: -37, y: -11}, {x: 100, y: -11}]};
  const label = {...createElement('text', 200, 150), groupId: 'g'};
  const scene = sceneWith(wire, label);
  const moved = moveElements(scene, [wire.id], 2, 2);
  assert.equal(elementBounds(moved.elements[0]).left, 60);
  assert.equal(elementBounds(moved.elements[0]).top, 100);
  assert.equal(moved.elements[1].x - moved.elements[0].x, 100);
  const boundary = moveElements(scene, [wire.id], 1000000, -1000000, false);
  assert.equal(boundary.elements[1].x, 100000);
  assert.equal(boundary.elements[0].y, -100000);
  assert.equal(boundary.elements[1].x - boundary.elements[0].x, 100);
  assert.deepEqual(validateScene(boundary), []);
});

test('alignment respects actual rotation bounds and preserves all group offsets', () => {
  const first = {...createElement('rectangle', 0, 0), width: 100, height: 20, rotation: 90, groupId: 'g'};
  const second = {...createElement('text', 80, 60), groupId: 'g'};
  const third = {...createElement('wire', 400, 100), points: [{x: -100, y: 0}, {x: 0, y: 0}]};
  const aligned = alignElements(sceneWith(first, second, third), [first.id, third.id], 'left');
  assert.equal(selectionBounds(aligned, [first.id]).left, elementBounds(aligned.elements[2]).left);
  assert.equal(aligned.elements[1].x - aligned.elements[0].x, 80);
  assert.equal(aligned.elements[1].y - aligned.elements[0].y, 60);
});

test('layer changes are stable for selected blocks, expand groups and normalize within schema limits', () => {
  const entries = ['a', 'b', 'c', 'd', 'e'].map((id, i) => ({...createElement('rectangle'), id, layer: i ? 10000 : -10000}));
  const scene = sceneWith(...entries), snapshot = structuredClone(scene);
  assert.deepEqual(order(reorderElements(scene, ['b', 'c'], 'up')), ['a', 'd', 'b', 'c', 'e']);
  assert.deepEqual(order(reorderElements(scene, ['b', 'c'], 'down')), ['b', 'c', 'a', 'd', 'e']);
  assert.deepEqual(order(reorderElements(scene, ['b', 'd'], 'front')), ['a', 'c', 'e', 'b', 'd']);
  assert.deepEqual(order(reorderElements(scene, ['b', 'd'], 'back')), ['b', 'd', 'a', 'c', 'e']);
  const grouped = sceneWith(...entries.map(e => ['b', 'c'].includes(e.id) ? {...e, groupId: 'g'} : e));
  assert.deepEqual(order(reorderElements(grouped, ['b'], 'front')), ['a', 'd', 'e', 'b', 'c']);
  let repeated = scene;
  for (let i = 0; i < 80; i++) repeated = reorderElements(repeated, ['b', 'c'], i % 2 ? 'back' : 'front');
  assert.deepEqual(validateScene(repeated), []);
  assert.deepEqual(repeated.elements.map(e => e.layer), [0, 1, 2, 3, 4]);
  assert.deepEqual(scene, snapshot);
});

test('fit uses the complete configured page and safely bounds tiny and oversized viewports', () => {
  const scene = sceneWith({...createElement('rectangle'), x: -99999});
  near(fitZoom(scene, 680, 440, 40), .5);
  assert.equal(fitZoom(scene, 0, 400), 1);
  assert.equal(fitZoom(scene, NaN, 400), 1);
  assert.equal(fitZoom(scene, 5, 5), .05);
  assert.equal(fitZoom(scene, 100000, 100000), 3);
  near(fitZoom(scene, 1200, 720, 0), 1);
});
