import test from 'node:test';
import assert from 'node:assert/strict';
import {CadDxfError, cadDxfLimits, listCadDxfLayers, parseCadDxf, validateCadPlan} from '../features/screens/cad-layout.mjs';

const groups = pairs => pairs.map(([code, value]) => `${code}\n${value}\n`).join('');
const entity = (type, pairs = []) => groups([[0, type], ...pairs]);
const line = (a = [0, 0], b = [10, 10], layer = 'WALL') => entity('LINE', [[8, layer], [10, a[0]], [20, a[1]], [11, b[0]], [21, b[1]]]);
const insert = (block, pairs = []) => entity('INSERT', [[2, block], ...pairs]);
const block = (name, contents, base = [0, 0]) => entity('BLOCK', [[2, name], [10, base[0]], [20, base[1]]]) + contents + entity('ENDBLK');
const polyline = (points, closed = true, layer = 'WALL') => entity('LWPOLYLINE', [[8, layer], [90, points.length], [70, closed ? 1 : 0],
  ...points.flatMap(([x, y, bulge]) => [[10, x], [20, y], ...(bulge === undefined ? [] : [[42, bulge]])])]);
const dxf = (contents, {units = 4, layers = ['0', 'WALL', 'POWER'], blocks = ''} = {}) =>
  entity('SECTION', [[2, 'HEADER'], [9, '$INSUNITS'], [70, units]]) + entity('ENDSEC')
  + entity('SECTION', [[2, 'TABLES']]) + layers.map(name => entity('LAYER', [[2, name]])).join('') + entity('ENDSEC')
  + entity('SECTION', [[2, 'BLOCKS']]) + blocks + entity('ENDSEC')
  + entity('SECTION', [[2, 'ENTITIES']]) + contents + entity('ENDSEC') + entity('EOF');
const fails = (code, fn) => assert.throws(fn, error => error instanceof CadDxfError && error.code === code);
const nearPoint = (actual, expected) => actual.forEach((value, index) => assert.ok(Math.abs(value - expected[index]) < 1e-8));

test('ASCII DXF lists bounded layer metadata and emits independent plain geometry, units, and text', () => {
  const source = dxf(line([1, 2], [10, 20]) + polyline([[0, 0], [8, 0], [8, 4], [0, 4]])
    + entity('TEXT', [[8, 'WALL'], [10, 2], [20, 3], [1, String.raw`\U+8D44\U+6599\U+5BA4 %%d`]])
    + entity('MTEXT', [[8, 'POWER'], [10, 3], [20, 5], [3, String.raw`{\C2;电池`], [1, String.raw`\P室}\S1^2;`]]));
  const info = listCadDxfLayers(source);
  assert.equal(info.schemaVersion, 1); assert.equal(info.units, 'mm'); assert.equal(info.entityCount, 4);
  assert.deepEqual(info.layers.find(layer => layer.name === 'WALL'), {name: 'WALL', count: 3});
  const plan = parseCadDxf(source);
  assert.equal(plan.segments.length, 1); assert.equal(plan.polygons.length, 1); assert.equal(plan.texts.length, 2);
  assert.equal(plan.texts[0].text, '资料室 °'); assert.equal(plan.texts[1].text, '电池\n室1/2');
  assert.deepEqual(plan.bounds, [0, 0, 10, 20]); assert.deepEqual(validateCadPlan(plan), []);
  const again = parseCadDxf(source); plan.segments[0].a[0] = -100;
  assert.equal(again.segments[0].a[0], 1);
  assert.doesNotMatch(JSON.stringify(again), /pointId|nodeId|commandId|approved/);
});

test('LINE and closed/open LWPOLYLINE filtering clips geometry to the selected CAD range without silent truncation', () => {
  const source = dxf(line([-10, -10], [10, 10]) + line([100, 100], [200, 200], 'POWER')
    + polyline([[-10, -10], [10, -10], [10, 10], [-10, 10]]) + polyline([[0, 0], [1, 1], [2, 1]], false)
    + entity('TEXT', [[10, 100], [20, 100], [1, '范围外文字']]));
  const plan = parseCadDxf(source, {layers: ['WALL'], bounds: [-1, -2, 3, 4]});
  assert.equal(plan.segments.length, 3); assert.equal(plan.polygons.length, 1); assert.equal(plan.texts.length, 0);
  nearPoint(plan.segments[0].a, [-1, -1]); nearPoint(plan.segments[0].b, [3, 3]);
  assert.deepEqual(plan.bounds, [-1, -2, 3, 4]);
  assert.ok(plan.polygons[0].points.every(([x, y]) => x >= -1 && x <= 3 && y >= -2 && y <= 4));
  assert.deepEqual(validateCadPlan(plan), []);
});

test('INSERT composes base points, nonuniform scales, rotations, inherited layer zero and nested transforms', () => {
  const contents = block('device', line([10, 20], [12, 20], '0'), [10, 20])
    + block('group', insert('DEVICE', [[10, 3], [20, 4], [41, 2], [42, 3], [50, 90]]));
  const plan = parseCadDxf(dxf(insert('group', [[8, 'POWER'], [10, 100], [20, 200]]), {blocks: contents}), {layers: ['POWER']});
  assert.equal(plan.segments.length, 1); assert.equal(plan.segments[0].layer, 'POWER');
  nearPoint(plan.segments[0].a, [103, 204]); nearPoint(plan.segments[0].b, [103, 208]);
  const reflected = parseCadDxf(dxf(insert('device', [[10, 5], [20, 6], [41, -1]]), {blocks: contents}));
  nearPoint(reflected.segments[0].a, [5, 6]); nearPoint(reflected.segments[0].b, [3, 6]);
});

test('unit conversion occurs before range selection, while undeclared units retain exact CAD ratios', () => {
  const mm = parseCadDxf(dxf(line([0, 0], [100, 100]), {units: 4})); assert.equal(mm.units, 'mm');
  assert.deepEqual(mm.bounds, [0, 0, 100, 100]);
  const metre = parseCadDxf(dxf(line([0, 0], [100, 100]), {units: 5}), {bounds: [0, 0, 1, 1]});
  assert.equal(metre.units, 'm'); assert.deepEqual(metre.bounds, [0, 0, 1, 1]);
  assert.ok(metre.warnings.some(warning => warning.includes('换算为米')));
  const relative = parseCadDxf(dxf(line([12345678, 500], [12345679, 510]), {units: 0}));
  assert.equal(relative.units, 'relative'); assert.deepEqual(relative.bounds, [12345678, 500, 12345679, 510]);
  assert.ok(relative.warnings.some(warning => warning.includes('未声明长度单位')));
  fails('CAD_UNITS_INVALID', () => parseCadDxf(dxf(line(), {units: 25})));
});

test('CIRCLE, ARC and polyline bulges produce finite bounded approximations with explicit warnings', () => {
  const source = dxf(entity('CIRCLE', [[10, 0], [20, 0], [40, 5]])
    + entity('ARC', [[10, 20], [20, 0], [40, 5], [50, 0], [51, 90]])
    + polyline([[40, 0, 1], [50, 0]], false));
  const plan = parseCadDxf(source);
  assert.equal(plan.polygons.length, 1); assert.equal(plan.polygons[0].points.length, 48);
  assert.equal(plan.segments.length, 36); assert.deepEqual(validateCadPlan(plan), []);
  assert.ok(plan.warnings.some(warning => warning.includes('折线近似')));
  assert.ok(plan.segments.some(segment => segment.a[0] > 40 && segment.a[1] < 0), 'bulge retains a curved trace');
});

test('unknown, proxy and large unsupported HATCH bodies are explicitly reported without preserving executable payloads', () => {
  const unsupported = entity('ACAD_PROXY_ENTITY', [[8, 'WALL'], [1, '<script>untrusted</script>']])
    + entity('HATCH', [[8, 'POWER'], ...Array.from({length: cadDxfLimits.maxGroupsPerEntity + 1}, () => [330, 'A'])]);
  const plan = parseCadDxf(dxf(line() + unsupported));
  assert.equal(plan.segments.length, 1); assert.ok(plan.warnings.some(warning => warning.includes('ACAD_PROXY_ENTITY') && warning.includes('HATCH')));
  assert.doesNotMatch(JSON.stringify(plan), /<script>|untrusted/);
  const external = entity('BLOCK', [[2, 'xref'], [70, 4], [1, 'https://example.invalid/remote.dwg']]) + line() + entity('ENDBLK');
  const withoutReference = parseCadDxf(dxf(line() + insert('xref'), {blocks: external}));
  assert.equal(withoutReference.segments.length, 1);
  assert.ok(withoutReference.warnings.some(warning => warning.includes('外部参照')));
  assert.doesNotMatch(JSON.stringify(withoutReference), /example.invalid/);
});

test('block cycles, missing references, unsupported array inserts and excessive nesting are rejected', () => {
  fails('CAD_BLOCK_CYCLE', () => parseCadDxf(dxf(insert('a'), {blocks: block('a', insert('b')) + block('b', insert('a'))})));
  fails('CAD_BLOCK_CYCLE', () => parseCadDxf(dxf(insert('a'), {blocks: block('a', insert('a'))}), {bounds: [100, 100, 200, 200]}));
  fails('CAD_BLOCK_MISSING', () => parseCadDxf(dxf(insert('unknown'))));
  fails('CAD_INSERT_ARRAY_UNSUPPORTED', () => parseCadDxf(dxf(insert('a', [[70, 2]]), {blocks: block('a', line())})));
  fails('CAD_INSERT_INVALID', () => parseCadDxf(dxf(insert('a', [[41, 0]]), {blocks: block('a', line())})));
  const chain = Array.from({length: 9}, (_, index) => block(`b${index}`, index === 8 ? line() : insert(`b${index + 1}`))).join('');
  fails('CAD_BLOCK_DEPTH_LIMIT', () => parseCadDxf(dxf(insert('b0'), {blocks: chain})));
});

test('far-away block extents skip expensive expansion when a CAD selection is supplied', () => {
  const blocks = block('many', Array.from({length: 8001}, () => line([0, 0], [1, 1])).join(''));
  const source = dxf(line([0, 0], [5, 5]) + insert('many', [[10, 1000], [20, 1000]]), {blocks});
  const plan = parseCadDxf(source, {bounds: [0, 0, 10, 10]});
  assert.equal(plan.segments.length, 1);
  fails('CAD_SEGMENT_LIMIT', () => parseCadDxf(source));
});

test('output limits fail explicitly and precise layer/range filtering provides a smaller valid import', () => {
  const source = dxf(Array.from({length: cadDxfLimits.maxSegments + 1}, (_, index) => line([index, 0], [index + .5, 1])).join(''));
  fails('CAD_SEGMENT_LIMIT', () => parseCadDxf(source));
  const plan = parseCadDxf(source, {bounds: [0, 0, 10, 2]});
  assert.ok(plan.segments.length <= 11); assert.deepEqual(validateCadPlan(plan), []);
  fails('CAD_POLYGON_LIMIT', () => parseCadDxf(dxf(Array.from({length: cadDxfLimits.maxPolygons + 1}, () => polyline([[0, 0], [1, 0], [1, 1]])).join(''))));
  fails('CAD_TEXT_COUNT_LIMIT', () => parseCadDxf(dxf(line() + Array.from({length: cadDxfLimits.maxTexts + 1}, () => entity('TEXT', [[1, '名称'], [10, 0], [20, 0]])).join(''))));
  const hugeBlocks = block('large', entity('POINT', [[8, 'WALL']]).repeat(100001));
  fails('CAD_ENTITY_LIMIT', () => parseCadDxf(dxf(insert('large') + insert('large') + line(), {blocks: hugeBlocks})));
});

test('malformed input, unsafe numbers, invalid filters, binary payloads and nonplanar geometry never produce an unchecked plan', () => {
  for (const invalid of ['0\nSECTION\n2\nENTITIES\n0\nLINE\n', 'hello', '0\nSECTION\n2\nENTITIES\n0\nEOF\n'])
    fails('CAD_DXF_INVALID', () => parseCadDxf(invalid));
  fails('CAD_BINARY_UNSUPPORTED', () => parseCadDxf('AutoCAD Binary DXF\r\n\0'));
  fails('CAD_COORDINATE_INVALID', () => parseCadDxf(dxf(line([NaN, 0], [1, 1]))));
  fails('CAD_COORDINATE_INVALID', () => parseCadDxf(dxf(line([1e13, 0], [1, 1]))));
  fails('CAD_POLYLINE_INVALID', () => parseCadDxf(dxf(entity('LWPOLYLINE', [[90, 2], [10, ''], [20, 1], [10, 2], [20, 3]]))));
  for (const options of [{layers: []}, {layers: ['missing']}, {bounds: [10, 0, 0, 10]}, {bounds: [0, 0, 0, 10]}, {url: 'https://example.invalid'}])
    fails('CAD_FILTER_INVALID', () => parseCadDxf(dxf(line()), options));
  fails('CAD_NO_GEOMETRY', () => parseCadDxf(dxf(line()), {bounds: [100, 100, 200, 200]}));
  const plan = parseCadDxf(dxf(line() + entity('LINE', [[10, 2], [20, 2], [11, 3], [21, 3], [210, 1]])));
  assert.equal(plan.segments.length, 1); assert.ok(plan.warnings.some(warning => warning.includes('挤出方向')));
});

test('validateCadPlan rejects forged worker or JSON shapes, point budgets and geometry outside its declared range', () => {
  const source = parseCadDxf(dxf(line())), modified = structuredClone(source);
  modified.segments[0].a = [Infinity, 0]; assert.ok(validateCadPlan(modified).length);
  modified.segments[0].a = [-100, 0]; assert.ok(validateCadPlan(modified).length);
  assert.ok(validateCadPlan({...source, execute: 'untrusted'}).length);
  assert.ok(validateCadPlan({...source, layers: [...source.layers, source.layers[0]]}).length);
  assert.ok(validateCadPlan({...source, texts: [{text: 'X', x: 0, y: 0, layer: 'WALL', pointId: 'forged'}]}).length);
  assert.ok(validateCadPlan({...source, polygons: [{layer: 'WALL', points: [undefined, [0, 0], [1, 1]]}]}).length);
  const points = Array.from({length: cadDxfLimits.maxPolygonPoints}, () => [0, 0]);
  assert.ok(validateCadPlan({...source, polygons: Array.from({length: 50}, () => ({layer: 'WALL', points}))}).some(error => error.includes('100000')));
  assert.deepEqual(validateCadPlan(source), []);
});

test('all repeated BLOCK scans share one expanded group-pair work budget', () => {
  // A small source with a dense, degenerate LINE can otherwise be scanned again
  // per INSERT without hitting entity or output counts. Assert the capacity
  // error using bounded input, rather than benchmarking an oversized attack.
  const dense = entity('LINE', [[8, 'WALL'], [10, 0], [20, 0], [11, 0], [21, 0],
    ...Array.from({length: 65005}, () => [999, '0'])]);
  const source = dxf(line() + insert('dense').repeat(120), {blocks: block('dense', dense)});
  assert.ok(source.length < 500000);
  fails('CAD_EXPANDED_GROUP_LIMIT', () => parseCadDxf(source));
});

test('a shared character budget also bounds repeated long values with few group pairs', () => {
  const payloadLength = 65536, count = Math.floor(cadDxfLimits.maxExpandedCharacters / payloadLength) + 1;
  const payload = entity('HATCH', [[8, 'WALL'], [999, 'a'.repeat(payloadLength)]]);
  const source = dxf(line() + insert('payload').repeat(count), {blocks: block('payload', payload)});
  assert.ok(source.length < 200000);
  fails('CAD_EXPANDED_CHARACTER_LIMIT', () => parseCadDxf(source));
});

test('raw CAD text limits are checked before joining chunks or interpreting incomplete MTEXT format tokens', () => {
  const oversized = String.raw`\S`.repeat(Math.ceil(cadDxfLimits.maxRawTextLength / 2) + 1);
  const source = dxf(line() + entity('MTEXT', [[1, oversized], [10, 1], [20, 1]]));
  fails('CAD_RAW_TEXT_LIMIT', () => listCadDxfLayers(source));
  fails('CAD_RAW_TEXT_LIMIT', () => parseCadDxf(source));
  const chunks = dxf(line() + entity('MTEXT', [[3, 'a'.repeat(cadDxfLimits.maxRawTextLength - 100)], [1, 'b'.repeat(101)]]));
  fails('CAD_RAW_TEXT_LIMIT', () => parseCadDxf(chunks));
  fails('CAD_RAW_TEXT_LIMIT', () => parseCadDxf(dxf(line() + entity('TEXT', [[1, 'a'.repeat(cadDxfLimits.maxRawTextLength + 1)]]))));
  const emptyFormat = String.raw`\f` + 'a'.repeat(cadDxfLimits.maxRawTextLength - 3) + ';';
  assert.equal(emptyFormat.length, cadDxfLimits.maxRawTextLength);
  assert.equal(parseCadDxf(dxf(line() + entity('MTEXT', [[1, emptyFormat]]))).texts.length, 0);
  const incomplete = String.raw`\S`.repeat(cadDxfLimits.maxTextLength / 2);
  assert.equal(parseCadDxf(dxf(line() + entity('MTEXT', [[1, incomplete]]))).texts[0].text, incomplete);
  fails('CAD_TEXT_LIMIT', () => parseCadDxf(dxf(line() + entity('TEXT', [[1, 'a'.repeat(cadDxfLimits.maxTextLength + 1)]]))));
  const escaped = parseCadDxf(dxf(line() + entity('MTEXT', [[1, String.raw`\{门禁\}\P\S1^2;\\`]])));
  assert.equal(escaped.texts[0].text, '{门禁}\n1/2\\');
});
