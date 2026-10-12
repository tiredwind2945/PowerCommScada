import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, rm, writeFile, readFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createElement, createScene, displayState} from '../features/screens/model.mjs';
import {monitoringSymbols, monitoringRangeKinds} from '../features/screens/monitoring-catalog.mjs';
import {monitoringTerminalPositions} from '../features/screens/drawicon-geometry.mjs';
import {flowDirection, monitoringArc, monitoringRatio} from '../features/screens/monitoring-values.mjs';

// Exercise the shipped JSX, with real React/ReactDOM and the actual model.
const require = createRequire(import.meta.url);
const compiled = await build({
  entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname,
    new URL('../features/screens/MonitoringGraphic.jsx', import.meta.url).pathname],
  outdir: 'unused-monitoring-render', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}],
});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-monitoring-render-'));
let ElementGraphic, SceneSvg, MonitoringGraphic;
try {
  for (const output of compiled.outputFiles.filter(file => file.path.endsWith('.js')))
    await writeFile(join(temporary, basename(output.path).replace(/\.js$/, '.mjs')), output.text);
  ({ElementGraphic, SceneSvg} = await import(pathToFileURL(join(temporary, 'SceneSvg.mjs')).href));
  ({MonitoringGraphic} = await import(pathToFileURL(join(temporary, 'MonitoringGraphic.mjs')).href));
} finally { await rm(temporary, {recursive: true, force: true}); }

const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null};
const binding = (property = 'value') => ({pointId: 'point-1', nodeId: 'node-1', property, unit: '', decimals: 3, states: []});
const live = (value = {kind: 'float64', value: 42}, pointFields = {}) => ({confirmed: true,
  state: {availability: 'current', point: {value, quality, sourceTime: {seconds: '1791792000', nanos: 123456789},
    receivedTime: {seconds: '1791792001', nanos: 987654321}, ...pointFields}}});
const element = (kind, fields = {}) => ({...createElement(kind, 0, 0), ...fields});
const render = (kind, fields = {}, reading, compact = false, showTerminals = false) => renderToStaticMarkup(React.createElement(ElementGraphic,
  {element: element(kind, fields), reading, compact, showTerminals}));
const renderBody = (kind, fields = {}) => renderToStaticMarkup(React.createElement(MonitoringGraphic,
  {element: element(kind, fields), compact: true}));
const stripLabels = markup => markup.replace(/\sdata-(?:monitoring-kind|monitoring-version)="[^"]*"/g, '')
  .replace(/<text\b[^>]*>[\s\S]*?<\/text>/g, '').replace(/<title\b[^>]*>[\s\S]*?<\/title>/g, '');
const safe = (markup, message) => {
  assert.doesNotMatch(markup, /NaN|Infinity/, message);
  assert.doesNotMatch(markup, /<(?:script|foreignObject|image|use|iframe|object|animate|set)\b/i, message);
  assert.doesNotMatch(markup, /<[^>]*\s(?:href|xlink:href|src|onload|onclick|onerror)=|url\(/i, message);
  assert.doesNotMatch(markup, /<[^>]*\sdata-control(?:-|=)|<button\b/i, message);
};
function nodes(value) {
  if (Array.isArray(value)) return value.flatMap(nodes);
  if (!value || typeof value !== 'object' || !value.props) return [];
  if (typeof value.type === 'function') return nodes(value.type(value.props));
  return [value, ...nodes(value.props.children)];
}

test('all 20 additions have distinct production geometry without textual labels or kind identifiers', () => {
  const fingerprints = new Set();
  for (const {kind} of monitoringSymbols) {
    const markup = renderBody(kind), fingerprint = stripLabels(markup);
    assert.match(markup, /<(?:path|rect|circle|polygon)\b/, kind);
    safe(markup, kind);
    assert.equal(fingerprints.has(fingerprint), false, `${kind} is distinct`);
    fingerprints.add(fingerprint);
  }
  assert.equal(fingerprints.size, 20);
  assert.equal(MonitoringGraphic({element: {...element('arrowLine'), kind: '__proto__'}}), null);
});

test('new renderers stay finite for minimum, maximum, extreme aspect ratios and rotated elements', () => {
  for (const {kind} of monitoringSymbols) {
    for (const [width, height, rotation] of [[1, 1, 0], [1, 10000, -360], [10000, 1, 360], [10000, 10000, 45]]) {
      const fields = {x: 17, y: 29, width, height, rotation};
      if (kind === 'polygon') fields.points = [{x: 0, y: 0}, {x: width, y: 0}, {x: width / 2, y: height}];
      const markup = render(kind, fields);
      assert.ok(markup.includes(`rotate(${rotation} ${width / 2} ${height / 2})`), kind);
      safe(markup, `${kind}/${width}/${height}`);
      const tree = MonitoringGraphic({element: element(kind, fields), compact: true});
      for (const {type, props} of nodes(tree)) {
        if (['rect', 'circle', 'ellipse'].includes(type)) {
          for (const key of ['x', 'y', 'cx', 'cy', 'width', 'height', 'r', 'rx', 'ry'])
            if (props[key] !== undefined) assert.ok(Number.isFinite(Number(props[key])) && Number(props[key]) >= 0, `${kind}/${type}/${key}`);
        }
      }
    }
  }
});

test('live numeric direction recognizes positive, negative and zero values without relying on truthiness', () => {
  for (const [value, direction] of [[{kind: 'float64', value: 7}, 'forward'], [{kind: 'float64', value: -7}, 'reverse'],
    [{kind: 'float64', value: 0}, 'zero'], [{kind: 'int64', value: '-14'}, 'reverse'],
    [{kind: 'uint64', value: '14'}, 'forward'], [{kind: 'decimal', coefficient: '-250', scale: 2}, 'reverse']]) {
    const markup = render('flowLine', {binding: binding()}, live(value));
    assert.match(markup, new RegExp(`data-flow-direction="${direction}"`));
    assert.match(markup, new RegExp(`data-flow-animation="${direction === 'zero' ? 'stopped' : 'active'}"`));
    if (direction === 'reverse') assert.match(markup, /sc-monitoring-flow-reverse/);
    if (direction === 'zero') assert.doesNotMatch(markup, /sc-monitoring-flow-active/);
  }
  for (const mode of ['forward', 'reverse', 'both']) {
    const markup = render('flowLine', {binding: binding(), flow: {mode, animated: true}}, live());
    assert.match(markup, new RegExp(`data-flow-direction="${mode}"`));
    assert.match(markup, /data-flow-animation="active"/);
  }
  assert.equal(flowDirection(element('flowLine', {binding: binding(), flow: {mode: 'value', animated: false}}), live()).animated, false);
});

test('uncertain quality, reconnect, nonnumeric values and wrong binding properties stop all motion and direction', () => {
  const uncertain = [undefined, {...live(), confirmed: false}, {...live(), state: {...live().state, availability: 'stale'}},
    live(undefined, {quality: {...quality, validity: 'bad'}}), live(undefined, {quality: {...quality, validity: 'suspect'}}),
    live(undefined, {quality: {...quality, freshness: 'stale'}}), live(undefined, {quality: {...quality, freshness: 'unknown'}}),
    live(undefined, {quality: {...quality, test: true}}), live(undefined, {quality: {...quality, substituted: true}}),
    live(undefined, {quality: null}), live({kind: 'singlePoint', value: true}), live({kind: 'doublePoint', value: 'on'}),
    live({kind: 'enumeration', code: '1'}), live({kind: 'text', value: '7'}), live({kind: 'int64', value: '9007199254740993'})];
  for (const reading of uncertain) {
    for (const mode of ['value', 'forward', 'reverse', 'both']) {
      const markup = render('flowLine', {binding: binding(), flow: {mode, animated: true}}, reading);
      assert.match(markup, /data-flow-direction="unknown"/);
      assert.match(markup, /data-flow-animation="stopped"/);
      assert.doesNotMatch(markup, /sc-monitoring-flow-active/);
      assert.match(markup, /方向未知/);
      assert.match(markup, /stroke="#64748b"/);
    }
    for (const kind of monitoringRangeKinds) {
      const markup = render(kind, {binding: binding()}, reading);
      assert.match(markup, /data-monitoring-ratio="unknown"/, kind);
      assert.doesNotMatch(markup, /data-monitoring-value=/, kind);
    }
  }
  const stateBinding = render('flowLine', {binding: binding('state')}, live());
  assert.match(stateBinding, /data-flow-direction="unknown"/);
  for (const kind of monitoringRangeKinds) assert.doesNotMatch(render(kind, {binding: binding('state')}, live()), /data-monitoring-value=/);
});

test('palette previews and unbound equipment never consume accidental live readings', () => {
  for (const kind of ['flowLine', ...monitoringRangeKinds]) {
    const unbound = render(kind, {}, live()), compact = render(kind, {binding: binding()}, live(), true);
    for (const markup of [unbound, compact]) {
      assert.match(markup, /data-monitoring-status="static"/, kind);
      assert.doesNotMatch(markup, /data-monitoring-value=|sc-monitoring-flow-active|42\.000/, kind);
      safe(markup, kind);
    }
  }
  const staticFlow = render('flowLine', {flow: {mode: 'reverse', animated: true}}, live());
  assert.match(staticFlow, /data-flow-direction="reverse"/);
  assert.match(staticFlow, /data-flow-animation="stopped"/);
});

test('all instruments clamp geometry, preserve exact unsafe integer text, and apply configured zones', () => {
  for (const kind of monitoringRangeKinds) {
    for (const [value, expected] of [[-25, 0], [25, .25], [125, 1], [1e308, 1]]) {
      const markup = render(kind, {binding: binding(), range: {minimum: 0, maximum: 100}}, live({kind: 'float64', value}));
      assert.match(markup, new RegExp(`data-monitoring-ratio="${String(expected).replace('.', '\\.')}"`), kind);
      assert.match(markup, /data-monitoring-value=/, kind);
      safe(markup, kind);
    }
    const unsafe = render(kind, {binding: binding()}, live({kind: 'int64', value: '9007199254740993'}));
    assert.match(unsafe, /9007199254740993/, kind);
    assert.doesNotMatch(unsafe, /data-monitoring-value=/, kind);
    const decimal = render(kind, {binding: binding()}, live({kind: 'decimal', coefficient: '1234500', scale: 4}));
    assert.match(decimal, /123\.4500/, kind);
  }
  for (const kind of ['thermometer', 'liquidLevel', 'dialGauge']) {
    for (const [value, band, color] of [[40, 'normal', '#123456'], [70, 'warning', '#d97706'], [90, 'danger', '#dc2626']]) {
      const markup = render(kind, {binding: binding(), stroke: '#123456', range: {minimum: 0, maximum: 100}, zones: {warning: 70, danger: 90}}, live({kind: 'float64', value}));
      assert.match(markup, new RegExp(`data-monitoring-band="${band}"`), kind);
      assert.match(markup, new RegExp(`(?:fill|stroke)="${color}"`), kind);
    }
  }
  assert.equal(monitoringRatio(element('dialGauge', {binding: binding(), range: {minimum: -1e12, maximum: 1e12}}), live({kind: 'float64', value: 0})), .5);
});

test('all six signs remain display-only and preserve raw status or explicit mapping labels', () => {
  for (const kind of monitoringSymbols.filter(symbol => symbol.category === 'tags').map(symbol => symbol.kind)) {
    const raw = render(kind, {binding: binding('state'), stroke: '#123456'}, live({kind: 'singlePoint', value: true}));
    assert.match(raw, />true<|>true<\/title>/, kind);
    assert.doesNotMatch(raw, /合闸|分闸|>合<|>分</, kind);
    const mapped = render(kind, {binding: {...binding('state'), states: [{value: 'true', label: '执行中', color: '#abcdef'}]}}, live({kind: 'singlePoint', value: true}));
    assert.match(mapped, /执行中/, kind);
    assert.match(mapped, /stroke="#abcdef"/, kind);
    const bad = render(kind, {binding: binding('state')}, live({kind: 'singlePoint', value: true}, {quality: {...quality, validity: 'bad'}}));
    assert.match(bad, /质量无效/, kind);
    safe(mapped, kind); safe(bad, kind);
  }
});

test('parametric polygons, signed arcs, full circles and rounded corners use bounded geometry', () => {
  const polygon = render('polygon', {width: 60, height: 40, points: [{x: 0, y: 0}, {x: 60, y: 0}, {x: 30, y: 40}], fill: 'none'});
  assert.match(polygon, /points="0,0 60,0 30,40"/);
  for (const spanAngle of [-360, -270, -180, -1, 1, 180, 270, 360]) {
    const path = monitoringArc(30, 20, 30, 20, 90, spanAngle);
    assert.equal((path.match(/ A /g) || []).length, Math.abs(spanAngle) === 360 ? 2 : 1);
    const markup = render('arc', {width: 60, height: 40, arc: {startAngle: 90, spanAngle}});
    assert.ok(markup.includes(`d="${path}"`)); safe(markup, `arc/${spanAngle}`);
  }
  assert.match(render('roundRectangle', {width: 200, height: 100, cornerRadius: 50}), /rx="50"/);
  assert.match(render('roundRectangle', {width: 200, height: 100, cornerRadius: 0}), /rx="0"/);
});

test('fixed electrical connection markers match the shared snapping terminal positions', () => {
  for (const kind of ['arrowLine', 'flowLine', 'feederLine', 'tieLine', 'stationNode', 'deviceNode', 'bayNode']) {
    const e = element(kind), terminals = monitoringTerminalPositions({...e, x: 0, y: 0, rotation: 0});
    const tree = MonitoringGraphic({element: e, showTerminals: true});
    const groups = nodes(tree).filter(node => node.props['data-terminal-number'] !== undefined);
    assert.equal(groups.length, terminals.length, kind);
    for (const group of groups) {
      const terminal = terminals.find(point => point.number === group.props['data-terminal-number']);
      const marker = nodes(group).find(node => node.type === 'circle');
      assert.equal(marker.props.cx, terminal.x, kind); assert.equal(marker.props.cy, terminal.y, kind);
    }
    assert.doesNotMatch(render(kind, {}, undefined, true, true), /data-terminal-number=/, `${kind}: palette does not show editor ports`);
  }
});

test('the actual scene escapes labels, retains exact source/received time, and respects reduced-motion CSS', async () => {
  const hostile = '</title><script>alert("x")</script><foreignObject>图元</foreignObject>&';
  const scene = createScene('project-1', 'screen-1', '监测画面');
  scene.width = 4000; scene.height = 2000;
  scene.elements = monitoringSymbols.map(({kind}, index) => element(kind, {id: `monitoring-${index}`, text: hostile.repeat(5),
    x: index % 5 * 650, y: Math.floor(index / 5) * 360, binding: {...binding(kind.startsWith('tag') ? 'state' : 'value'), pointId: `point-${index}`}}));
  const readings = Object.fromEntries(scene.elements.map(e => [JSON.stringify(['node-1', e.binding.pointId]), live({kind: 'decimal', coefficient: '1234500', scale: 4})]));
  const markup = renderToStaticMarkup(React.createElement(SceneSvg, {scene, readings}));
  assert.equal((markup.match(/data-monitoring-kind=/g) || []).length, 20);
  assert.match(markup, /&lt;script&gt;alert\(&quot;x&quot;\)&lt;\/script&gt;/);
  assert.match(markup, /源时间：2026-10-12 08:00:00\.123456789 UTC/);
  assert.match(markup, /接收时间：2026-10-12 08:00:01\.987654321 UTC/);
  assert.match(markup, /123\.4500/);
  safe(markup, 'actual monitoring scene');
  const css = await readFile(new URL('../features/screens/monitoring.css', import.meta.url), 'utf8');
  assert.match(css, /@media\s*\(prefers-reduced-motion:\s*reduce\)/);
  assert.match(css, /animation:\s*none/);
  assert.doesNotMatch(css, /url\(/i);
  assert.ok(compiled.outputFiles.some(file => file.path.endsWith('.css') && file.text.includes('sc-monitoring-flow')));
  const e = element('dialGauge', {binding: binding()});
  assert.equal(displayState(e, readings[JSON.stringify(['node-1', 'point-0'])].state, true).text, '123.4500');
});
