import test from 'node:test';
import assert from 'node:assert/strict';
import {drawiconCatalog} from '../features/screens/assets/drawicon-catalog.mjs';
import {drawiconTerminalPositions, nearestDrawiconTerminal} from '../features/screens/drawicon-geometry.mjs';

const near = (actual, expected) => assert.ok(Math.abs(actual - expected) < 1e-7,
  `${actual} should equal ${expected}`);
const connectable = drawiconCatalog.symbols.find(symbol => symbol.terminals.some(terminal => !terminal.center));
assert.ok(connectable, 'redrawn catalog must include connection terminals');
const sourceTerminal = connectable.terminals.find(terminal => !terminal.center);
const makeElement = fields => ({id: 'symbol-a', kind: connectable.kind,
  x: 100, y: 200, width: 120, height: 80, rotation: 0, ...fields});
const normalized = (symbol, terminal) => ({x: (terminal.x - symbol.viewBox.x) / symbol.viewBox.width,
  y: (terminal.y - symbol.viewBox.y) / symbol.viewBox.height});

test('drawicon terminals scale independently on both axes and translate into scene coordinates', () => {
  const element = makeElement({width: 300, height: 70});
  const positions = drawiconTerminalPositions(element);
  const position = positions.find(point => point.number === sourceTerminal.number);
  const source = normalized(connectable, sourceTerminal);
  near(position.x, 100 + source.x * 300);
  near(position.y, 200 + source.y * 70);
  assert.equal(position.elementId, element.id);
  assert.deepEqual(Object.keys(position).sort(), ['elementId', 'number', 'x', 'y']);
});

test('90 degree terminal rotation uses the resized symbol center and accepts equivalent full turns', () => {
  const element = makeElement({width: 200, height: 80, rotation: 90});
  const position = drawiconTerminalPositions(element).find(point => point.number === sourceTerminal.number);
  const source = normalized(connectable, sourceTerminal);
  near(position.x, 200 - (source.y * 80 - 40));
  near(position.y, 240 + (source.x * 200 - 100));
  const wrapped = drawiconTerminalPositions({...element, rotation: 450});
  assert.deepEqual(wrapped, drawiconTerminalPositions(element));
  const negative = drawiconTerminalPositions({...element, rotation: -270});
  assert.deepEqual(negative, drawiconTerminalPositions(element));
});

test('terminal coordinates retain fractional positions outside the scene grid', () => {
  const element = makeElement({x: 3.25, y: 7.75, width: 173.125, height: 91.375});
  const scene = {gridSize: 20, elements: [element]};
  const before = structuredClone(scene);
  const point = drawiconTerminalPositions(element).find(terminal => terminal.number === sourceTerminal.number);
  assert.ok(point.x % scene.gridSize !== 0 || point.y % scene.gridSize !== 0);
  const snapped = nearestDrawiconTerminal(scene, point);
  assert.equal(snapped.distance, 0);
  near(snapped.x, point.x); near(snapped.y, point.y);
  assert.deepEqual(scene, before);
});

test('nearest terminal wins independently of element order and is inclusive at the radius limit', () => {
  const element = makeElement();
  const point = drawiconTerminalPositions(element).find(terminal => terminal.number === sourceTerminal.number);
  const far = {...element, id: 'far', x: element.x + 10000, y: element.y + 10000};
  const close = {...element, id: 'close', x: element.x + 3, y: element.y + 4};
  const exact = {...element, id: 'exact'};
  assert.equal(nearestDrawiconTerminal({elements: [far, close, exact]}, point).elementId, 'exact');
  assert.equal(nearestDrawiconTerminal({elements: [exact, close, far]}, point).elementId, 'exact');
  const shifted = {x: point.x + 3, y: point.y + 4};
  const terminal = nearestDrawiconTerminal({elements: [element]}, shifted, 5);
  assert.equal(terminal.number, sourceTerminal.number);
  near(terminal.distance, 5);
  assert.equal(nearestDrawiconTerminal({elements: [element]}, shifted, 4.99), null);
  assert.equal(nearestDrawiconTerminal({elements: [element]}, {x: point.x + 10000, y: point.y + 10000}), null);
});

test('the shared terminal table matches all non-center terminals of the redrawn artwork', () => {
  for (const symbol of drawiconCatalog.symbols) {
    const element = makeElement({kind: symbol.kind, width: 100, height: 100});
    const positions = drawiconTerminalPositions(element);
    const expected = symbol.terminals.filter(terminal => !terminal.center);
    assert.equal(positions.length, expected.length, symbol.kind);
    for (const terminal of expected) {
      const point = positions.find(candidate => candidate.number === terminal.number);
      const local = normalized(symbol, terminal);
      near(point.x, element.x + local.x * element.width);
      near(point.y, element.y + local.y * element.height);
    }
  }
});

test('ordinary electrical symbols snap too, while buses use continuous projection and wires have no terminals', () => {
  for (const kind of ['breaker', 'transformer', 'terminal']) {
    const element = makeElement({kind});
    const positions = drawiconTerminalPositions(element);
    assert.deepEqual(positions.map(p => p.number), [1, 2]);
    assert.equal(nearestDrawiconTerminal({elements: [element]}, positions[0]).number, 1);
  }
  for (const kind of ['busbar', 'wire', 'not-a-catalog-symbol', undefined])
    assert.deepEqual(drawiconTerminalPositions(makeElement({kind})), []);
  assert.equal(nearestDrawiconTerminal({elements: [makeElement({kind: 'wire'})]}, {x: 100, y: 200}), null);
});

test('malformed elements and nonfinite inputs are ignored without modifying the scene', () => {
  const valid = makeElement();
  const position = drawiconTerminalPositions(valid)[0];
  const invalid = [null, {}, ...['x', 'y', 'width', 'height', 'rotation'].flatMap(field =>
    [NaN, Infinity, -Infinity, '10', null, undefined].map(value => ({...valid, [field]: value}))),
  ...[0, -1].flatMap(value => ['width', 'height'].map(field => ({...valid, [field]: value}))),
  {...valid, id: ''}, {...valid, id: null}, {...valid, id: 12}];
  for (const element of invalid) assert.deepEqual(drawiconTerminalPositions(element), []);
  const scene = {elements: [...invalid, valid]};
  assert.equal(nearestDrawiconTerminal(scene, position).elementId, valid.id);
  for (const radius of [0, -1, NaN, Infinity, -Infinity, '12', null])
    assert.equal(nearestDrawiconTerminal(scene, position, radius), null);
  for (const point of [null, {}, {x: NaN, y: 1}, {x: 1, y: Infinity}, {x: '1', y: 1}])
    assert.equal(nearestDrawiconTerminal(scene, point), null);
  for (const badScene of [null, {}, {elements: null}, {elements: {}}])
    assert.equal(nearestDrawiconTerminal(badScene, position), null);
  assert.equal(nearestDrawiconTerminal({elements: []}, position), null);
});
