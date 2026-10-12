import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createElement, createScene} from '../features/screens/model.mjs';
import {isometricSymbols} from '../features/screens/isometric/catalog.mjs';

// Compile the production renderer. React is shared with react-dom/server, rather
// than replaced with a test renderer or a hand-maintained copy of the geometry.
const require = createRequire(import.meta.url);
const compiled = await build({
  entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname,
    new URL('../features/screens/IsometricGraphic.jsx', import.meta.url).pathname],
  outdir: 'unused-render-test', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}],
});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-isometric-render-'));
let ElementGraphic, SceneSvg, IsometricGraphic;
try {
  for (const output of compiled.outputFiles) {
    if (!output.path.endsWith('.js')) continue;
    const name = basename(output.path) === 'SceneSvg.js' ? 'scene.mjs' : 'isometric.mjs';
    await writeFile(join(temporary, name), output.text);
  }
  ({ElementGraphic, SceneSvg} = await import(pathToFileURL(join(temporary, 'scene.mjs')).href));
  ({IsometricGraphic} = await import(pathToFileURL(join(temporary, 'isometric.mjs')).href));
} finally { await rm(temporary, {recursive: true, force: true}); }

const contacts = isometricSymbols.filter(symbol => symbol.contact);
const binding = (property = 'state') => ({pointId: 'point-1', nodeId: 'node-1', property, unit: '', decimals: 0, states: []});
const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null};
const live = (value = {kind: 'singlePoint', value: true}, overrides = {}) => ({confirmed: true,
  state: {availability: 'current', point: {value, quality, sourceTime: {seconds: '1791792000', nanos: 123456789},
    receivedTime: {seconds: '1791792001', nanos: 987654321}, ...overrides}}});
const element = (kind, fields = {}) => ({...createElement(kind, 0, 0), width: 240, height: 200, ...fields});
const render = (kind, fields = {}, reading, compact = false) => renderToStaticMarkup(React.createElement(ElementGraphic,
  {element: element(kind, fields), reading, compact}));
const renderBody = (kind, fields = {}, contactState = 'static') => renderToStaticMarkup(React.createElement(IsometricGraphic,
  {element: element(kind, fields), contactState, compact: true}));

function nodes(value) {
  if (Array.isArray(value)) return value.flatMap(nodes);
  if (!value || typeof value !== 'object' || !value.props) return [];
  if (typeof value.type === 'function') return nodes(value.type(value.props));
  return [value, ...nodes(value.props.children)];
}
function point(x, y, description) {
  assert.ok(Number.isFinite(x) && Number.isFinite(y), `${description}: finite coordinates`);
  assert.ok(x >= 8 - 1e-7 && x <= 232 + 1e-7 && y >= 8 - 1e-7 && y <= 192 + 1e-7,
    `${description}: (${x}, ${y}) stays inside the equipment drawing margin`);
}
function pathBounds(path, description) {
  const tokens = path.match(/[A-Za-z]|[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:e[-+]?\d+)?/gi) || [];
  let cursor = 0, x = 0, y = 0, initialX = 0, initialY = 0, command;
  while (cursor < tokens.length) {
    if (/^[A-Za-z]$/.test(tokens[cursor])) command = tokens[cursor++];
    const absolute = command === command.toUpperCase(), upper = command.toUpperCase();
    if (upper === 'Z') { x = initialX; y = initialY; command = null; continue; }
    if (upper === 'H') x = Number(tokens[cursor++]) + (absolute ? 0 : x);
    else if (upper === 'V') y = Number(tokens[cursor++]) + (absolute ? 0 : y);
    else {
      const count = {M: 1, L: 1, Q: 2, C: 3}[upper];
      assert.ok(count, `${description}: supported path command ${command}`);
      const originX = x, originY = y;
      for (let index = 0; index < count; index++) {
        x = Number(tokens[cursor++]) + (absolute ? 0 : originX);
        y = Number(tokens[cursor++]) + (absolute ? 0 : originY);
        // A Bézier curve lies within the convex hull of its control points.
        point(x, y, description);
      }
      if (upper === 'M') { initialX = x; initialY = y; command = absolute ? 'L' : 'l'; }
    }
    point(x, y, description);
  }
}
function safeMarkup(markup, description) {
  assert.doesNotMatch(markup, /NaN|Infinity/, description);
  assert.doesNotMatch(markup, /<(?:script|foreignObject|image|use|iframe|object|video|audio|animate|set)\b/i, description);
  assert.doesNotMatch(markup, /<[^>]*\s(?:href|xlink:href|src|onload|onclick|onerror)=|url\(/i, description);
  assert.doesNotMatch(markup, /<[^>]*\sdata-control(?:-|=)|<button\b/i, description);
}
const withoutIdentity = markup => markup.replace(/\sdata-(?:isometric-kind|device-kind)="[^"]*"/g, '')
  .replace(/<text\b[^>]*>[\s\S]*?<\/text>/g, '').replace(/<title\b[^>]*>[\s\S]*?<\/title>/g, '');

test('40 production illustrations have distinguishable bodies without kind IDs or plate text', () => {
  const fingerprints = new Map();
  for (const {kind} of isometricSymbols) {
    const markup = renderBody(kind);
    assert.match(markup, /<(?:path|rect|circle|ellipse)\b/, kind);
    safeMarkup(markup, kind);
    const body = withoutIdentity(markup);
    assert.equal(fingerprints.has(body), false, `${kind} differs from ${fingerprints.get(body)}`);
    fingerprints.set(body, kind);
  }
  assert.equal(fingerprints.size, 40);
});

test('all bodies and all contact positions keep finite geometry and Bézier controls within their drawing margin', () => {
  for (const {kind, contact} of isometricSymbols) {
    for (const contactState of contact ? ['static', 'open', 'closed', 'unknown'] : ['static']) {
      const tree = IsometricGraphic({element: element(kind), contactState, compact: false});
      const shapes = nodes(tree).filter(node => ['path', 'rect', 'circle', 'ellipse', 'line', 'polyline'].includes(node.type));
      assert.ok(shapes.length > 10, `${kind}: visible equipment geometry`);
      for (const {type, props} of shapes) {
        const p = {...props}, description = `${kind}/${contactState}/${type}`;
        for (const key of ['x', 'y', 'width', 'height', 'cx', 'cy', 'r', 'rx', 'ry', 'x1', 'x2', 'y1', 'y2'])
          if (p[key] !== undefined) p[key] = Number(p[key]);
        if (type === 'path') pathBounds(p.d, description);
        else if (type === 'rect') {
          assert.ok(p.width >= 0 && p.height >= 0, description);
          point(p.x, p.y, description); point(p.x + p.width, p.y + p.height, description);
        } else if (type === 'circle') {
          assert.ok(p.r >= 0, description);
          point(p.cx - p.r, p.cy - p.r, description); point(p.cx + p.r, p.cy + p.r, description);
        } else if (type === 'ellipse') {
          assert.ok(p.rx >= 0 && p.ry >= 0, description);
          point(p.cx - p.rx, p.cy - p.ry, description); point(p.cx + p.rx, p.cy + p.ry, description);
        } else if (type === 'line') { point(p.x1, p.y1, description); point(p.x2, p.y2, description); }
        else {
          const coordinates = String(p.points).split(/[\s,]+/).filter(Boolean).map(Number);
          assert.equal(coordinates.length % 2, 0, description);
          for (let index = 0; index < coordinates.length; index += 2) point(coordinates[index], coordinates[index + 1], description);
        }
      }
    }
  }
});

test('actual scene elements render safely at very small, wide, tall and rotated sizes', () => {
  for (const {kind} of isometricSymbols) {
    for (const [width, height, rotation] of [[1, 1, 0], [72, 45, 0], [40, 144, 35], [400, 120, -90], [216, 180, 180]]) {
      const markup = render(kind, {x: 45, y: 88, width, height, rotation});
      assert.match(markup, new RegExp(`rotate\\(${rotation} ${width / 2} ${height / 2}\\)`), kind);
      assert.ok(markup.includes(`scale(${width / 240} ${height / 200})`), kind);
      assert.match(markup, /data-equipment-state="static"/, kind);
      assert.doesNotMatch(markup, /data-iso-status=/, `${kind}: no invented static status`);
      safeMarkup(markup, kind);
    }
  }
});

test('the three contact devices recognize confirmed good single points, double points and enumeration codes', () => {
  const values = [
    [{kind: 'singlePoint', value: true}, 'closed'], [{kind: 'singlePoint', value: false}, 'open'],
    [{kind: 'doublePoint', value: 'on'}, 'closed'], [{kind: 'doublePoint', value: 'off'}, 'open'],
    [{kind: 'enumeration', code: '1'}, 'closed'], [{kind: 'enumeration', code: '0'}, 'open'],
  ];
  for (const {kind} of contacts) {
    for (const [value, expected] of values) {
      const markup = render(kind, {binding: binding()}, live(value));
      assert.match(markup, new RegExp(`data-switch-state="${expected}"`), kind);
      assert.match(markup, new RegExp(`data-equipment-state="${expected}"`), kind);
      assert.match(markup, new RegExp(`data-iso-status="${expected}"`), kind);
      if (kind !== 'isoCircuitBreaker') assert.match(markup, /data-iso-blade="true"/, kind);
    }
  }
  assert.notEqual(renderBody('isoDisconnector', {}, 'closed'), renderBody('isoDisconnector', {}, 'open'));
  assert.notEqual(renderBody('isoEarthingSwitch', {}, 'closed'), renderBody('isoEarthingSwitch', {}, 'open'));
  assert.equal(withoutIdentity(renderBody('isoCircuitBreaker', {}, 'closed')).replace('data-equipment-state="closed"', ''),
    withoutIdentity(renderBody('isoCircuitBreaker', {}, 'open')).replace('data-equipment-state="open"', ''),
    'the circuit breaker shell does not change shape when the contact changes');
});

test('unconfirmed, stale and uncertain source semantics never draw a definite contact blade', () => {
  const readings = [undefined, {...live(), confirmed: false}, {...live(), state: {...live().state, availability: 'stale'}},
    live(undefined, {quality: {...quality, validity: 'bad'}}), live(undefined, {quality: {...quality, validity: 'suspect'}}),
    live(undefined, {quality: {...quality, freshness: 'stale'}}), live(undefined, {quality: {...quality, freshness: 'unknown'}}),
    live(undefined, {quality: {...quality, test: true}}), live(undefined, {quality: {...quality, substituted: true}}),
    live({kind: 'doublePoint', value: 'intermediate'}), live({kind: 'doublePoint', value: 'indeterminate'}),
    live({kind: 'enumeration', code: 'unrecognised'}), live({kind: 'float64', value: 42}),
    live({kind: 'float64', value: 1}), live({kind: 'float64', value: 0}), live({kind: 'int64', value: '1'}),
    live({kind: 'uint64', value: '0'}), live({kind: 'decimal', coefficient: '1', scale: 0}), live(undefined, {quality: null})];
  for (const {kind} of contacts) {
    for (const reading of readings) {
      const markup = render(kind, {binding: binding()}, reading);
      assert.match(markup, /data-switch-state="unknown"/, kind);
      assert.match(markup, /data-equipment-state="unknown"/, kind);
      assert.match(markup, /data-iso-status="unknown"/, kind);
      assert.doesNotMatch(markup, /data-iso-blade=/, kind);
      safeMarkup(markup, kind);
    }
    const analog = render(kind, {binding: binding('value')}, live({kind: 'singlePoint', value: true}));
    assert.match(analog, /data-switch-state="unknown"/, kind);
    assert.doesNotMatch(analog, /data-iso-blade=/, kind);
  }
});

test('generic equipment state bindings preserve raw values and custom labels without guessing a contact position', () => {
  for (const {kind} of isometricSymbols.filter(symbol => !symbol.contact)) {
    for (const value of [{kind: 'singlePoint', value: true}, {kind: 'singlePoint', value: false}, {kind: 'float64', value: 42}]) {
      const markup = render(kind, {binding: binding()}, live(value));
      assert.match(markup, /data-equipment-state="current"/, kind);
      assert.doesNotMatch(markup, /data-switch-state=|data-iso-blade=|合闸|分闸/, kind);
    }
    const mapped = render(kind, {binding: {...binding(), states: [{value: 'true', label: '运行', color: '#123456'}]}}, live());
    assert.match(mapped, />运行<|>运行<\/title>/, kind);
    assert.match(mapped, /fill="#123456"/, kind);
    const bad = render(kind, {binding: binding()}, live(undefined, {quality: {...quality, validity: 'bad'}}));
    assert.match(bad, /data-equipment-state="unknown"/, kind);
    assert.match(bad, /fill="#64748b"/, kind);
    assert.doesNotMatch(bad, /合闸|分闸/, kind);
  }
});

test('equipment follows user metal fill, transparency and outline colour while retaining distinct material detail', () => {
  for (const {kind} of isometricSymbols) {
    const normal = renderBody(kind, {fill: '#abcdef', stroke: '#123456', strokeWidth: 4});
    assert.match(normal, /stroke="#123456"/, kind);
    safeMarkup(normal, kind);
    const tree = IsometricGraphic({element: element(kind, {fill: 'none', stroke: '#123456', strokeWidth: 4}), compact: true});
    const resolved = nodes(tree);
    const boxes = resolved.filter(node => node.props['data-iso-primitive'] === 'box');
    if (boxes.length) {
      const fronts = boxes.map(box => nodes(box).find(node => node.type === 'rect'));
      assert.ok(fronts.some(front => front.props.fill === 'none'), `${kind}: transparent outer metal case/base`);
    }
    const transparent = renderToStaticMarkup(tree);
    assert.match(transparent, /fill="none"/, kind);
    assert.match(transparent, /stroke="#123456"/, kind);
    safeMarkup(transparent, kind);
  }
});

test('the actual scene renderer escapes long equipment labels and keeps all equipment free of URL or control resources', () => {
  const malicious = '</title><script>alert("label")</script><foreignObject>设备</foreignObject>&"';
  const scene = createScene('project-1', 'equipment-screen', '设备展示');
  scene.width = 2400; scene.height = 2000;
  scene.elements = isometricSymbols.map(({kind}, index) => element(kind, {id: `equipment-${index}`,
    x: (index % 8) * 280, y: Math.floor(index / 8) * 300, text: malicious.repeat(8),
    binding: {...binding(), pointId: `point-${index}`}}));
  const readings = Object.fromEntries(scene.elements.map(item => [JSON.stringify(['node-1', item.binding.pointId]), live()]));
  const markup = renderToStaticMarkup(React.createElement(SceneSvg, {scene, readings, showGrid: false}));
  assert.equal((markup.match(/data-isometric-kind=/g) || []).length, 40);
  assert.match(markup, /&lt;script&gt;alert\(&quot;label&quot;\)&lt;\/script&gt;/);
  assert.match(markup, /源时间：2026-10-12 08:00:00\.123456789 UTC/);
  assert.match(markup, /接收时间：2026-10-12 08:00:01\.987654321 UTC/);
  safeMarkup(markup, 'full scene');
  assert.equal(IsometricGraphic({element: {...element('isoPowerTransformer'), kind: 'isoNonexistent'}}), null);
});
