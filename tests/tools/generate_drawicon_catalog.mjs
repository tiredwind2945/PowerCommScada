// Author the replacement electrical symbols as reviewed, code-native geometry.
// Only category names refer to drawicon; no legacy file outlines are copied.
import {createHash} from 'node:crypto';
import {mkdir, writeFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';

const out = fileURLToPath(new URL('../../web/features/screens/assets/', import.meta.url));
const clean = n => Number(n.toFixed(5));
const point = (x, y) => ({x: clean(x), y: clean(y)});
const path = (d, options = {}) => ({type: 'path', d, fill: 'none', ...options});
const polyline = (points, options = {}) => ({type: 'polyline', points: points.map(([x, y]) => point(x, y)), fill: 'none', ...options});
const polygon = (points, options = {}) => ({type: 'polygon', points: points.map(([x, y]) => point(x, y)), fill: 'none', ...options});
const circle = (cx, cy, r) => ({type: 'circle', cx, cy, r, fill: 'none'});
const rect = (x, y, width, height, options = {}) => ({type: 'rect', x, y, width, height, rx: 0, fill: 'none', ...options});
const port = (number, x, y) => ({number, x, y, center: false, field: 0});
const star = (x, y, radius = 8) => path(`M ${x - radius * .8} ${y - radius * .7} L ${x} ${y} L ${x + radius * .8} ${y - radius * .7} M ${x} ${y} V ${y + radius}`);
const delta = (x, y, radius = 8) => polygon([[x, y - radius], [x - radius * .85, y + radius * .65], [x + radius * .85, y + radius * .65]]);
const ground = (x, y, width = 38, spacing = 7) => [
  path(`M ${x - width / 2} ${y} H ${x + width / 2}`),
  path(`M ${x - width * .32} ${y + spacing} H ${x + width * .32}`),
  path(`M ${x - width * .14} ${y + spacing * 2} H ${x + width * .14}`),
];
const standardPorts = [port(0, 50, 0), port(1, 50, 100)];

const transformer = (top, bottom) => [
  path('M 50 0 V 20 M 50 80 V 100'),
  circle(50, 38, 18), circle(50, 62, 18),
  top === 'Y' ? star(50, 37) : delta(50, 37),
  bottom === 'Y' ? star(50, 63) : delta(50, 63),
];
// A capacitor placed between two vertices: keep its plates perpendicular to
// the conductor, with an explicit open gap and separate lead segments.
function capacitorBetween(a, b, plateHalf = 10, gap = 7) {
  const dx = b[0] - a[0], dy = b[1] - a[1], length = Math.hypot(dx, dy);
  const ux = dx / length, uy = dy / length, nx = -uy, ny = ux;
  const cx = (a[0] + b[0]) / 2, cy = (a[1] + b[1]) / 2;
  const first = [cx - ux * gap / 2, cy - uy * gap / 2];
  const last = [cx + ux * gap / 2, cy + uy * gap / 2];
  return [polyline([a, first]), polyline([last, b]),
    polyline([[first[0] - nx * plateHalf, first[1] - ny * plateHalf], [first[0] + nx * plateHalf, first[1] + ny * plateHalf]]),
    polyline([[last[0] - nx * plateHalf, last[1] - ny * plateHalf], [last[0] + nx * plateHalf, last[1] + ny * plateHalf]])];
}

const symbols = [];
function add(kind, label, category, referenceName, defaultSize, primitives, terminals) {
  const geometrySha256 = createHash('sha256').update(JSON.stringify({primitives, terminals}), 'utf8').digest('hex');
  symbols.push({kind, label, category, templateVersion: 1, origin: 'redrawn',
    sourceName: referenceName, geometrySha256,
    viewBox: {x: 0, y: 0, width: 100, height: 100},
    defaultSize: {width: defaultSize[0], height: defaultSize[1]},
    primitives, terminals, invalidTerminalCount: 0});
}

add('drawiconSwitch', '开关', 'switches', '开关', [58, 78], [
  path('M 50 0 V 31 M 50 69 V 100'), rect(34, 31, 32, 38),
  path('M 41 42 L 59 58 M 59 42 L 41 58', {position: 'open'}),
  rect(34, 31, 32, 38, {fill: 'currentColor', position: 'closed'}),
], standardPorts);
add('drawiconDisconnector', '刀闸', 'switches', '刀闸', [58, 78], [
  path('M 50 0 V 26 M 50 74 V 100'), circle(50, 28, 2.4), circle(50, 72, 2.4),
  path('M 50 72 L 75 33', {position: 'open'}),
  path('M 50 72 V 28', {position: 'closed'}),
], standardPorts);
add('drawiconEarthSwitch', '地刀', 'switches', '地刀', [58, 78], [
  path('M 50 0 V 24 M 50 62 V 76'), circle(50, 27, 2.4), circle(50, 62, 2.4),
  path('M 50 62 L 75 32', {position: 'open'}),
  path('M 50 62 V 27', {position: 'closed'}), ...ground(50, 77, 42, 9),
], [port(0, 50, 0)]);
add('drawiconTruckSwitch', '小车开关', 'switches', '小车开关', [66, 84], [
  path('M 50 0 V 15 M 50 27 V 35 M 50 65 V 73 M 50 85 V 100'),
  path('M 41 16 L 50 25 L 59 16 M 41 84 L 50 75 L 59 84'),
  rect(33, 35, 34, 30), path('M 41 42 L 59 58 M 59 42 L 41 58', {position: 'open'}),
  rect(33, 35, 34, 30, {fill: 'currentColor', position: 'closed'}),
  rect(21, 29, 58, 42, {dash: [4, 4]}),
], standardPorts);
add('drawiconBusTieSwitch', '母联开关', 'switches', '母联开关', [90, 58], [
  path('M 0 50 H 34 M 66 50 H 100 M 9 19 V 81 M 91 19 V 81'),
  rect(34, 34, 32, 32), path('M 41 42 L 59 58 M 59 42 L 41 58', {position: 'open'}),
  rect(34, 34, 32, 32, {fill: 'currentColor', position: 'closed'}),
], [port(0, 0, 50), port(1, 100, 50)]);
add('drawiconYY', 'Y-Y变压器', 'transformers', 'Y-Y', [84, 84], transformer('Y', 'Y'), standardPorts);
add('drawiconYD', 'Y-D变压器', 'transformers', 'Y-D', [84, 84], transformer('Y', 'D'), standardPorts);
add('drawiconDD', 'D-D变压器', 'transformers', 'D-D', [84, 84], transformer('D', 'D'), standardPorts);
add('drawiconYYD', 'Y-Y-D变压器', 'transformers', 'Y-Y-D', [96, 96], [
  path('M 50 0 V 12 M 31 77 V 89 H 18 V 100 M 69 77 V 89 H 82 V 100'),
  circle(50, 29, 17), circle(31, 60, 17), circle(69, 60, 17),
  star(50, 28, 7), star(31, 60, 7), delta(69, 60, 7),
], [port(0, 50, 0), port(1, 18, 100), port(2, 82, 100)]);
add('drawiconAutotransformer', '自耦变', 'transformers', '自耦变', [88, 88], [
  path('M 42 0 V 17 M 42 81 V 100 M 42 49 H 100'),
  path('M 42 17 C 72 17 72 33 42 33 C 72 33 72 49 42 49 C 72 49 72 65 42 65 C 72 65 72 81 42 81'),
], [port(0, 42, 0), port(1, 42, 100), port(2, 100, 49)]);
add('drawiconPT1', '单相PT', 'transformers', 'PT1', [88, 88], [
  path('M 42 0 V 19 M 42 79 V 84 M 58 50 H 100 M 58 70 H 100'),
  circle(42, 38, 19), circle(42, 60, 19), ...ground(42, 84, 32, 6),
], [port(0, 42, 0), port(1, 100, 50), port(2, 100, 70)]);
add('drawiconPT5', '三相PT', 'transformers', 'PT5', [96, 96], [
  path('M 18 0 V 17 M 50 0 V 17 M 82 0 V 17 M 18 69 V 82 H 82 V 69 M 50 69 V 88'),
  ...[18, 50, 82].flatMap(x => [circle(x, 29, 12), circle(x, 57, 12)]),
  ...ground(50, 88, 24, 5),
], [port(0, 18, 0), port(1, 50, 0), port(2, 82, 0)]);
add('drawiconCapacitorStar', '星形电容器', 'protection', '电容器星型', [86, 86], [
  ...capacitorBetween([50, 51], [50, 0]),
  ...capacitorBetween([50, 51], [0, 100]),
  ...capacitorBetween([50, 51], [100, 100]),
  circle(50, 51, 1.6),
], [port(0, 50, 0), port(1, 0, 100), port(2, 100, 100)]);
add('drawiconCapacitorDelta', '三角形电容器', 'protection', '电容器三角形', [92, 86], [
  ...capacitorBetween([50, 9], [12, 82], 8),
  ...capacitorBetween([12, 82], [88, 82], 8),
  ...capacitorBetween([88, 82], [50, 9], 8),
  path('M 50 0 V 9 M 0 100 L 12 82 M 100 100 L 88 82'),
], [port(0, 50, 0), port(1, 0, 100), port(2, 100, 100)]);
add('drawiconSeriesCapacitor', '串联电容器', 'protection', '串联电容器', [94, 56], [
  path('M 0 50 H 43 M 57 50 H 100 M 43 30 V 70 M 57 30 V 70'),
], [port(0, 0, 50), port(1, 100, 50)]);
add('drawiconSeriesReactor', '串联电抗器', 'protection', '串联电抗器', [96, 56], [
  path('M 0 50 H 18 M 82 50 H 100'),
  path('M 18 50 C 18 30 34 30 34 50 C 34 30 50 30 50 50 C 50 30 66 30 66 50 C 66 30 82 30 82 50'),
], [port(0, 0, 50), port(1, 100, 50)]);
add('drawiconArcSuppressionCoil', '消弧线圈', 'protection', '消弧线圈2', [60, 88], [
  path('M 42 0 V 16 M 42 72 V 81'),
  path('M 42 16 C 69 16 69 30 42 30 C 69 30 69 44 42 44 C 69 44 69 58 42 58 C 69 58 69 72 42 72'),
  ...ground(42, 82, 40, 7),
], [port(0, 42, 0)]);
add('drawiconLoad', '负荷', 'sources', '负荷', [56, 76], [
  path('M 50 0 V 49'), polygon([[31, 49], [69, 49], [50, 82]]),
], [port(0, 50, 0)]);

const catalog = {schemaVersion: 1, origin: 'redrawn', symbols};
const json = JSON.stringify(catalog, null, 2) + '\n';
const module = '// Generated from the original SVG designs in tests/tools/generate_drawicon_catalog.mjs.\n'
  + '// Category references only; these are newly drawn static electrical symbols.\n'
  + `export const drawiconCatalog = ${json.trimEnd()};\n`;
const manifest = {schemaVersion: 1, origin: 'redrawn', catalogVersion: 1, sampleCount: symbols.length,
  catalogSha256: createHash('sha256').update(json, 'utf8').digest('hex'),
  description: 'New code-native electrical geometry; drawicon category names serve as references only.',
  excluded: ['Legacy file outlines', 'Legacy database IDs and bindings', 'Decision expressions and state selection',
    'SCADA and network paths', 'Actions and controls', 'External images'],
  invalidTerminalCount: 0,
  symbols: symbols.map(({kind, sourceName, geometrySha256, primitives, terminals}) => ({
    kind, referenceCategory: sourceName, geometrySha256, primitiveCount: primitives.length, terminalCount: terminals.length,
  }))};
await mkdir(out, {recursive: true});
await Promise.all([
  writeFile(out + 'drawicon-catalog.json', json, 'utf8'),
  writeFile(out + 'drawicon-catalog.mjs', module, 'utf8'),
  writeFile(out + 'drawicon-manifest.json', JSON.stringify(manifest, null, 2) + '\n', 'utf8'),
]);
console.log(JSON.stringify({symbols: symbols.length, origin: 'redrawn', terminals: symbols.reduce((n, s) => n + s.terminals.length, 0)}));
