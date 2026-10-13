import test from 'node:test';
import assert from 'node:assert/strict';
import {validateLayout25d, normalizeLayout25d, createDefaultLayout25d, createLayout25dScene} from '../features/screens/layout-25d.mjs';
import {validateScene, collectBindings} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';

const makeScene = (layout = createDefaultLayout25d(), options) => createLayout25dScene('project-layout', 'screen-layout', '环境设备布置', layout, options);
const points = value => value.elements.map(({id, groupId, ...element}) => element);

test('three presets are independent, JSON-roundtrippable local geometry and generate editable Scene v1', () => {
  for (const preset of ['environment', 'power', 'drainage']) {
    const layout = createDefaultLayout25d(preset), copy = JSON.parse(JSON.stringify(layout));
    assert.equal(layout.rooms.length, 3);
    assert.deepEqual(validateLayout25d(layout), []);
    assert.deepEqual(normalizeLayout25d(copy), layout);
    const scene = makeScene(layout);
    assert.equal(scene.width, 1600);assert.equal(scene.height, 960);
    assert.deepEqual(validateScene(scene), []);
    assert.deepEqual(validateScene(JSON.parse(JSON.stringify(scene))), []);
    assert.deepEqual(collectBindings(scene), []);
    assert.deepEqual(scene.resources, []);
    for (const element of scene.elements) {
      const bounds = elementBounds(element);
      assert.ok(bounds.left >= 0 && bounds.top >= 0 && bounds.right <= 1600 && bounds.bottom <= 960, `${preset}: ${element.kind}`);
      assert.equal(element.rotation, 0, 'labels and fixed-view artwork stay readable');
      assert.equal(Object.hasOwn(element, 'binding'), false);
      assert.equal(Object.hasOwn(element, 'statusBindings'), false);
      assert.equal(Object.hasOwn(element, 'linkScreenId'), false);
      if (element.kind === 'value') assert.match(element.text, /^—/);
      if (element.bindingSlot?.property === 'state' && element.kind === 'text') assert.equal(element.text, '待绑定');
    }
    layout.rooms[0].polygon[0][0] = -99;layout.equipment[0].name = '修改';
    assert.deepEqual(createDefaultLayout25d(preset), copy);
  }
  for (const preset of ['fire', 'constructor', '__proto__', 'ems']) assert.throws(() => createDefaultLayout25d(preset), RangeError);
});

test('untrusted fields, prototypes, bindings, links and executable-shaped input are rejected instead of normalized away', () => {
  const mutations = [
    value => {value.script = 'return 1';}, value => {value.rooms[0].binding = {pointId: 'real'};},
    value => {value.equipment[0].linkScreenId = 'home';}, value => {value.equipment[0].kind = 'isoUnknown';},
    value => {value.equipment[0].kind = 'image';}, value => {value.schemaVersion = 2;},
    value => {value.units = 'px';}, value => {value.equipment[0].height = NaN;},
    value => {value.rooms[0].polygon[0][0] = Infinity;}, value => {value.equipment[0].x = '3';},
    value => {value.rooms[0] = Object.assign(Object.create({script: true}), value.rooms[0]);},
    value => {value.equipment[0].width = 0;}, value => {value.equipment[0].depth = -1;},
    value => {value.equipment[0].id = '../outside';}, value => {value.rooms[1].id = value.rooms[0].id;},
  ];
  for (const mutate of mutations) {
    const layout = createDefaultLayout25d();mutate(layout);
    assert.ok(validateLayout25d(layout).length > 0);
    assert.throws(() => normalizeLayout25d(layout), RangeError);
    assert.throws(() => makeScene(layout), RangeError);
  }
  let accessed = false;
  const hostile = {schemaVersion: 1, units: 'm', equipment: []};
  Object.defineProperty(hostile, 'rooms', {enumerable: true, get() {accessed = true;throw Error('accessed');}});
  assert.ok(validateLayout25d(hostile).length > 0);assert.equal(accessed, false);
});

test('convex room validation rejects crossings, concavity and degenerate shapes while retaining either winding and closure', () => {
  const invalid = [
    [[0,0],[4,4],[0,4],[4,0]], [[0,0],[4,0],[2,1],[4,4],[0,4]],
    [[0,0],[1,1],[2,2]], [[0,0],[4,0],[4,0],[0,4]],
    Array.from({length: 33}, (_, index) => [Math.cos(index / 33 * Math.PI * 2), Math.sin(index / 33 * Math.PI * 2)]),
  ];
  for (const polygon of invalid) {
    const layout = createDefaultLayout25d();layout.rooms[0].polygon = polygon;
    assert.match(validateLayout25d(layout).join(' '), /polygon/);
  }
  const layout = createDefaultLayout25d();layout.rooms[0].polygon.reverse();
  layout.rooms[0].polygon.push([...layout.rooms[0].polygon[0]]);
  const normalized = normalizeLayout25d(layout);
  assert.equal(normalized.rooms[0].polygon.length, 4);
  normalized.rooms[0].polygon[0][0] = -22;
  assert.notEqual(layout.rooms[0].polygon[0][0], -22, 'normalization must not reuse input vertices');
});

test('equipment is located by its center and removing its room cannot silently reassign it', () => {
  const layout = createDefaultLayout25d();layout.equipment[0].x = 0;layout.equipment[0].y = 0;
  assert.deepEqual(validateLayout25d(layout), [], 'boundary center is allowed even when artwork spans the boundary');
  layout.rooms.shift();
  assert.match(validateLayout25d(layout).join(' '), /设备中心不在/);
  const empty = createDefaultLayout25d();empty.equipment = [];
  assert.deepEqual(validateLayout25d(empty), []);assert.deepEqual(validateScene(makeScene(empty)), []);
});

test('metres and millimetres generate the same geometry, and input proportions survive the projection', () => {
  const metres = createDefaultLayout25d(), millimetres = structuredClone(metres);millimetres.units = 'mm';
  for (const room of millimetres.rooms) room.polygon = room.polygon.map(p => p.map(n => n * 1000));
  for (const item of millimetres.equipment) for (const key of ['x','y','width','depth']) item[key] *= 1000;
  const m = points(makeScene(metres)), mm = points(makeScene(millimetres));
  // The units note differs; the projected editable geometry does not.
  for (const [index, element] of m.entries()) {
    const other = mm[index];
    for (const key of ['x','y','width','height']) assert.ok(Math.abs(element[key] - other[key]) < 1e-8);
  }
  const relative = createDefaultLayout25d();relative.units = 'relative';
  relative.equipment = [0,1,2].map(index => ({id: `eq-${index}`, name: `设备 ${index}`, kind: 'isoUps',
    x: 2 + index * 2, y: 3, width: .5, depth: .5}));
  const scene = makeScene(relative), devices = scene.elements.filter(e => e.kind === 'isoUps');
  const centers = devices.map(e => e.x + e.width / 2);
  assert.ok(Math.abs((centers[1] - centers[0]) - (centers[2] - centers[1])) < 1e-8);
});

test('wall/view options stay bounded and cabinets use editable polygons rather than an uncontracted kind', () => {
  const input = createDefaultLayout25d(), original = structuredClone(input);
  const flat = makeScene(input, {wallHeight: 0, view: 'left'}), tall = makeScene(input, {wallHeight: 80, view: 'right'});
  assert.ok(tall.elements.filter(e => e.kind === 'polygon').length > flat.elements.filter(e => e.kind === 'polygon').length);
  assert.equal(tall.elements.some(e => e.kind === 'cabinetRow'), false);
  assert.deepEqual(validateScene(tall), []);assert.deepEqual(input, original);
  for (const options of [{wallHeight: -1}, {wallHeight: 81}, {wallHeight: Infinity}, {view: 'camera'}, {command: 'execute'}])
    assert.throws(() => makeScene(input, options), RangeError);
  const explicit = createDefaultLayout25d();explicit.walls = [{id: 'wall', a: [0,0], b: [7.5,0]}];
  assert.deepEqual(validateLayout25d(explicit), []);
  explicit.walls[0].b = [0,0];assert.match(validateLayout25d(explicit).join(' '), /长度不能为零/);
});

test('long narrow cabinet rows keep a shallow cross-section height instead of growing into tall walls', () => {
  const layout = (width, depth, height) => ({schemaVersion: 1, units: 'relative',
    rooms: [{id: 'room', name: '配电室', polygon: [[-10,-10],[110,-10],[110,110],[-10,110]]}],
    equipment: [{id: 'row', name: '长柜排', kind: 'cabinetRow', x: 50, y: 50, width, depth,
      ...(height === undefined ? {} : {height})}]});
  const extrusion = scene => {
    const groupId = scene.elements.find(e => e.kind === 'text' && e.text === '长柜排').groupId;
    const face = scene.elements.find(e => e.kind === 'polygon' && e.groupId === groupId);
    return Math.abs(face.points[0].y - face.points.at(-1).y);
  };
  const shortRow = makeScene(layout(6,20)), longRow = makeScene(layout(6,66)), turnedRow = makeScene(layout(66,6));
  assert.ok(Math.abs(extrusion(shortRow) - extrusion(longRow)) < 1e-8, 'length must not raise cabinet height');
  assert.ok(Math.abs(extrusion(longRow) - extrusion(turnedRow)) < 1e-8, 'either footprint axis can hold the row length');
  const explicit = makeScene(layout(6,66,12));
  assert.ok(Math.abs(extrusion(explicit) / extrusion(longRow) - 12 / 9) < 1e-8, 'explicit layout height remains authoritative');
  for (const scene of [shortRow, longRow, turnedRow, explicit]) {
    assert.deepEqual(validateScene(scene), []);
    assert.deepEqual(collectBindings(scene), []);
    assert.equal(new Set(scene.elements.filter(e => e.bindingSlot).map(e => e.bindingSlot.key)).size, 4);
    assert.ok(extrusion(scene) < 60, 'default narrow rows must remain a low illustration at this plan scale');
    for (const element of scene.elements) {
      const bounds = elementBounds(element);
      assert.ok(bounds.left >= 0 && bounds.top >= 0 && bounds.right <= 1600 && bounds.bottom <= 960);
    }
  }
});

test('capacity limits fail before generating and the maximum ordinary equipment uses no more than 32 distinct slots', () => {
  const layout = createDefaultLayout25d();
  layout.equipment = Array.from({length: 28}, (_, index) => ({id: `equipment-${index}`, name: `监视设备 ${index + 1}`,
    kind: 'scClimateSensor', x: 1 + index % 7 * .8, y: 1 + Math.floor(index / 7), width: .3, depth: .3}));
  const scene = makeScene(layout), slots = new Map();
  for (const element of scene.elements) if (element.bindingSlot) {
    const {key, ...metadata} = element.bindingSlot;
    if (slots.has(key)) assert.deepEqual(slots.get(key), metadata);
    slots.set(key, metadata);
  }
  assert.equal(slots.size, 32);
  assert.ok(scene.elements.length <= 2000);
  assert.ok(new TextEncoder().encode(JSON.stringify(scene)).length <= 2097152);
  layout.equipment.push({...layout.equipment[0], id: 'overflow'});
  assert.match(validateLayout25d(layout).join(' '), /equipment.*28/);assert.throws(() => makeScene(layout), RangeError);
  const rooms = createDefaultLayout25d();rooms.rooms = Array.from({length: 25}, (_, i) => ({...rooms.rooms[0], id: `room-${i}`}));
  assert.match(validateLayout25d(rooms).join(' '), /rooms.*24/);
  const walls = createDefaultLayout25d();walls.walls = Array.from({length: 97}, (_, i) => ({id: `wall-${i}`, a: [0,0], b: [1,1]}));
  assert.match(validateLayout25d(walls).join(' '), /walls.*96/);
});

test('regeneration has independent IDs and only contracted display configuration', () => {
  const first = makeScene(), second = makeScene(), ids = new Set(first.elements.map(e => e.id));
  assert.ok(second.elements.every(e => !ids.has(e.id)));
  assert.doesNotMatch(JSON.stringify(first), /https?:|commandId|approved|sourceGeneration|"z"|"depth"|"camera"/);
  assert.throws(() => createLayout25dScene('../p', 's', 'n', createDefaultLayout25d()), RangeError);
  assert.throws(() => createLayout25dScene('p', 's', ' ', createDefaultLayout25d()), RangeError);
});
