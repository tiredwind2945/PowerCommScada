import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createElement, kinds} from '../features/screens/model.mjs';
import {drawiconCatalog} from '../features/screens/assets/drawicon-catalog.mjs';

// Compile the actual renderer, using the same JSX transform as Vite.
// Resolve React to the installed package so the server renderer shares its copy.
const require = createRequire(import.meta.url);
const compiled = await build({
  entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname],
  outdir: 'unused-symbol-render', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}],
});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-symbol-test-'));
let ElementGraphic;
try {
  const modulePath = join(temporary, 'renderer.mjs');
  await writeFile(modulePath, compiled.outputFiles.find(output => output.path.endsWith('.js')).text);
  ({ElementGraphic} = await import(pathToFileURL(modulePath).href));
} finally { await rm(temporary, {recursive: true, force: true}); }
const electricalKinds = ['earthingSwitch', 'loadSwitch', 'fuse', 'currentTransformer', 'voltageTransformer',
  'threeWindingTransformer', 'capacitor', 'reactor', 'surgeArrester', 'battery', 'acSource', 'dcSource', 'relay', 'terminal', 'junction'];
const binding = {pointId: 'switch-point', nodeId: 'node-1', property: 'state', unit: '', decimals: 0, states: []};
const live = (value = {kind: 'doublePoint', value: 'on'}, overrides = {}) => ({confirmed: true,
  state: {availability: 'current', point: {value, quality: {validity: 'good', freshness: 'fresh', test: false,
    substituted: false, raw: null}, ...overrides}}});

function nodes(value) {
  if (Array.isArray(value)) return value.flatMap(nodes);
  if (!value || typeof value !== 'object' || !value.props) return [];
  return [value, ...nodes(value.props.children)];
}
function assertPoint(x, y, width, height, description) {
  assert.ok(Number.isFinite(x) && Number.isFinite(y), `${description}: finite coordinates`);
  assert.ok(x >= -1e-8 && x <= width + 1e-8 && y >= -1e-8 && y <= height + 1e-8,
    `${description}: (${x}, ${y}) lies within ${width} × ${height}`);
}
function assertPathBounds(path, width, height, description) {
  const tokens = path.match(/[A-Za-z]|[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:e[-+]?\d+)?/gi) || [];
  let cursor = 0, x = 0, y = 0;
  while (cursor < tokens.length) {
    const command = tokens[cursor++];
    if (command === 'Z') continue;
    if (command === 'H') x = Number(tokens[cursor++]);
    else if (command === 'V') y = Number(tokens[cursor++]);
    else {
      const count = {M: 1, L: 1, C: 3, Q: 2}[command];
      assert.ok(count, `${description}: supported SVG path command ${command}`);
      for (let index = 0; index < count; index++) {
        x = Number(tokens[cursor++]); y = Number(tokens[cursor++]);
        // Bézier curves stay within the convex hull of their control points.
        assertPoint(x, y, width, height, description);
      }
    }
    assertPoint(x, y, width, height, description);
  }
}

test('all new electrical symbols are available and render bounded, distinct geometry at varied aspect ratios', () => {
  const registered = new Set(kinds.map(item => item.kind));
  const fingerprints = new Set();
  for (const kind of electricalKinds) {
    assert.ok(registered.has(kind), kind);
    for (const [width, height] of [[64, 80], [80, 40], [32, 96]]) {
      const element = {...createElement(kind), x: 0, y: 0, width, height, stroke: '#123456', strokeWidth: 3};
      const tree = ElementGraphic({element, compact: true});
      const geometry = nodes(tree).filter(node => ['path', 'circle', 'ellipse', 'rect', 'line', 'polyline'].includes(node.type));
      assert.ok(geometry.length > 0, `${kind}: visible geometry`);
      for (const node of geometry) {
        const p = node.props, description = `${kind}/${node.type}`;
        assert.equal(p.stroke, '#123456', `${description}: configured colour`);
        assert.equal(p.strokeWidth, 3, `${description}: configured line width`);
        assert.equal(p.vectorEffect, 'non-scaling-stroke');
        if (node.type === 'path') assertPathBounds(p.d, width, height, description);
        else if (node.type === 'circle') {
          assertPoint(p.cx - p.r, p.cy - p.r, width, height, description);
          assertPoint(p.cx + p.r, p.cy + p.r, width, height, description);
        } else if (node.type === 'rect') {
          assertPoint(p.x, p.y, width, height, description);
          assertPoint(p.x + p.width, p.y + p.height, width, height, description);
        }
      }
      const markup = renderToStaticMarkup(React.createElement('svg', {viewBox: `0 0 ${width} ${height}`}, tree));
      assert.doesNotMatch(markup, /NaN|Infinity|<script|<foreignObject|onload=|href=/);
      assert.doesNotMatch(markup, /逻辑点|待同步|合闸|分闸/, `${kind}: static palette has no invented live state`);
      if (width === 64 && height === 80) fingerprints.add(markup);
    }
  }
  assert.equal(fingerprints.size, electricalKinds.length, 'different electrical functions have distinguishable shapes');
});

test('new switches show closure only for a confirmed, current and interpretable contact state', () => {
  for (const kind of ['breaker', 'disconnector', 'earthingSwitch', 'loadSwitch']) {
    const element = {...createElement(kind), binding};
    const render = reading => ElementGraphic({element, reading});
    assert.equal(render(live()).props['data-switch-state'], 'closed');
    assert.equal(render(live({kind: 'singlePoint', value: false})).props['data-switch-state'], 'open');
    assert.equal(render(live({kind: 'enumeration', code: 'closed'})).props['data-switch-state'], 'closed');
    for (const reading of [undefined, {...live(), confirmed: false},
      {...live(), state: {...live().state, availability: 'stale'}},
      live({kind: 'doublePoint', value: 'intermediate'}), live({kind: 'doublePoint', value: 'indeterminate'}),
      live({kind: 'float64', value: 42}), live({kind: 'enumeration', code: 'unrecognised'}),
      live(undefined, {quality: {...live().state.point.quality, validity: 'bad'}}),
      live(undefined, {quality: {...live().state.point.quality, test: true}}),
      live(undefined, {quality: {...live().state.point.quality, substituted: true}})]) {
      const tree = render(reading);
      assert.equal(tree.props['data-switch-state'], 'unknown', `${kind}: uncertain contact`);
      for (const shape of nodes(tree).filter(node => ['path', 'circle'].includes(node.type)))
        assert.equal(shape.props.stroke, '#64748b', `${kind}: uncertain contact uses neutral colour`);
      assert.match(renderToStaticMarkup(tree), />\?<\/text>/, `${kind}: unknown cannot look like a definitive open state`);
    }
    const staticTree = ElementGraphic({element: createElement(kind)});
    assert.equal(staticTree.props['data-switch-state'], 'static');
    assert.match(renderToStaticMarkup(staticTree), /静态图元/);
    const analogTree = ElementGraphic({element: {...element, binding: {...binding, property: 'value'}},
      reading: live({kind: 'float64', value: 1})});
    assert.equal(analogTree.props['data-switch-state'], 'unknown', 'an analog value must not become a switch position');
  }
});

test('redrawn library renders distinct safe geometry and editor-only terminal markers', () => {
  const drawings = new Set();
  for (const symbol of drawiconCatalog.symbols) {
    const element = createElement(symbol.kind, 0, 0);
    const staticGraphic = renderToStaticMarkup(React.createElement(ElementGraphic, {element, compact: true}));
    assert.match(staticGraphic, /<(?:path|polyline|rect|circle|ellipse|line)\b/);
    assert.doesNotMatch(staticGraphic, /NaN|Infinity|<script|<foreignObject|href=|onload=|合闸|分闸|待同步/);
    assert.doesNotMatch(staticGraphic, /data-terminal-number=/);
    const editorGraphic = renderToStaticMarkup(React.createElement(ElementGraphic, {element, showTerminals: true}));
    assert.match(editorGraphic, /data-terminal-number=/, `${symbol.label}: editor exposes designed ports`);
    drawings.add(staticGraphic);
  }
  assert.equal(drawings.size, drawiconCatalog.symbols.length);
});

test('redrawn switch movement depends on confirmed contact position and suppresses uncertain movement', () => {
  for (const kind of ['drawiconSwitch', 'drawiconDisconnector', 'drawiconEarthSwitch', 'drawiconTruckSwitch', 'drawiconBusTieSwitch']) {
    const element = {...createElement(kind), binding};
    const render = reading => renderToStaticMarkup(React.createElement(ElementGraphic, {element, reading}));
    const closed = render(live()), open = render(live({kind: 'singlePoint', value: false}));
    assert.match(closed, /data-switch-state="closed"/);
    assert.match(open, /data-switch-state="open"/);
    assert.match(closed, /data-position="closed"/);
    assert.match(open, /data-position="open"/);
    assert.notEqual(closed, open);
    for (const reading of [undefined, {...live(), confirmed: false},
      {...live(), state: {...live().state, availability: 'stale'}},
      live({kind: 'doublePoint', value: 'intermediate'}),
      live(undefined, {quality: {...live().state.point.quality, validity: 'bad'}})]) {
      const unknown = render(reading);
      assert.match(unknown, /data-switch-state="unknown"/);
      assert.match(unknown, />\?<\/text>/);
      assert.doesNotMatch(unknown, /data-position="(?:open|closed)"/);
    }
  }
});

test('new symbols preserve common rotation, escaped labels and source-time quality detail', () => {
  for (const kind of electricalKinds) {
    const element = {...createElement(kind), x: 17, y: 29, rotation: 90, text: '<script>alert(1)</script>', binding};
    const reading = live({kind: 'singlePoint', value: true}, {
      sourceTime: {seconds: '1791777600', nanos: 123456789, precision: 'nanosecond', trust: 'trusted'},
      receivedTime: {seconds: '1791777601', nanos: 987654321},
    });
    const tree = ElementGraphic({element, reading});
    assert.equal(tree.props.transform, `translate(17 29) rotate(90 ${element.width / 2} ${element.height / 2})`);
    const markup = renderToStaticMarkup(tree);
    assert.match(markup, /源时间：.*123456789/);
    assert.match(markup, /接收时间：.*987654321/);
    assert.match(markup, /&lt;script&gt;/);
    assert.doesNotMatch(markup, /<script>/);
    const strokes = nodes(tree).filter(node => ['path', 'circle', 'rect'].includes(node.type)).map(node => node.props.stroke);
    assert.ok(strokes.length > 0 && strokes.every(color => color === '#dc2626'), `${kind}: bound colour follows current contact`);
  }
});

test('an unconfigured switch slot stays unknown after replacement across terminal numbering schemes', () => {
  for (const kind of ['breaker','disconnector','loadSwitch','drawiconSwitch','drawiconDisconnector','drawiconTruckSwitch']) {
    const element = {...createElement(kind),binding,
      bindingSlot:{key:'position',label:'位置',property:'state',unit:'',decimals:0}};
    const reading = live({kind:'singlePoint',value:true});
    const render = e => ElementGraphic({element:e,reading,connected:true}).props['data-switch-state'];
    assert.equal(render(element),'unknown',kind);
    const inverted = {...binding,states:[{value:'1',label:'分',meaning:'open',color:'#16803c'}]};
    assert.equal(render({...element,binding:inverted}),'open',kind);
  }
});
