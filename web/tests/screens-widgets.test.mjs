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
import {createElement, createScene} from '../features/screens/model.mjs';
import {advanceMeasurementReadings} from '../features/screens/measurements.mjs';

// Compile the shipped components rather than a test renderer, sharing React with SSR.
const require = createRequire(import.meta.url);
const bundle = await build({
  entryPoints: {
    widget: new URL('../features/screens/MeasurementGraphic.jsx', import.meta.url).pathname,
    scene: new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname,
  },
  outdir: 'renderers', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}],
});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-widget-test-'));
let MeasurementGraphic, SceneSvg;
try {
  for (const output of bundle.outputFiles) {
    if (!output.path.endsWith('.js')) continue;
    const filename = output.path.endsWith('/widget.js') ? 'widget.mjs' : 'scene.mjs';
    await writeFile(join(temporary, filename), output.text);
  }
  ({MeasurementGraphic} = await import(pathToFileURL(join(temporary, 'widget.mjs')).href));
  ({SceneSvg} = await import(pathToFileURL(join(temporary, 'scene.mjs')).href));
} finally { await rm(temporary, {recursive: true, force: true}); }

const kinds = ['bar', 'gauge', 'trend'];
const colour = '#245baf';
const binding = {pointId: 'measurement-point', nodeId: 'node-1', property: 'value', unit: 'A', decimals: 2, states: []};
const readingKey = JSON.stringify([binding.nodeId, binding.pointId]);
const live = (value = {kind: 'float64', value: 25}, fields = {}) => ({confirmed: true,
  state: {availability: 'current', point: {value,
    quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null},
    sourceTime: {seconds: '1791777600', nanos: 123456789, precision: 'nanosecond', trust: 'trusted'},
    receivedTime: {seconds: '1791777601', nanos: 987654321}, ...fields}}});
const widget = (kind, fields = {}) => ({...createElement(kind, 0, 0), stroke: colour, binding, ...fields});
const tree = (element, reading) => MeasurementGraphic({element, reading, color: colour});
const markup = (element, reading) => renderToStaticMarkup(React.createElement('svg', {
  viewBox: `0 0 ${element.width} ${element.height}`,
}, React.createElement(MeasurementGraphic, {element, reading, color: colour})));

function nodes(element) {
  if (Array.isArray(element)) return element.flatMap(nodes);
  if (!element || typeof element !== 'object' || !element.props) return [];
  return [element, ...nodes(element.props.children)];
}
const near = (actual, expected) => assert.ok(Math.abs(actual - expected) < 1e-7, `${actual} ≈ ${expected}`);
function assertPoint(x, y, width, height, detail) {
  assert.ok(Number.isFinite(x) && Number.isFinite(y), `${detail}: coordinates are finite`);
  assert.ok(x >= -1e-8 && y >= -1e-8 && x <= width + 1e-8 && y <= height + 1e-8,
    `${detail}: (${x}, ${y}) within ${width} × ${height}`);
}
function assertPassive(element, reading, detail) {
  const graphic = tree(element, reading), shapes = nodes(graphic);
  if (element.kind === 'bar') {
    assert.equal(graphic.props['data-ratio'], 'unknown', detail);
    assert.equal(shapes.filter(node => node.type === 'rect').length, 1, `${detail}: background only`);
  } else if (element.kind === 'gauge') {
    assert.equal(graphic.props['data-ratio'], 'unknown', detail);
    assert.equal(shapes.filter(node => node.type === 'circle').length, 1, `${detail}: background ring only`);
    assert.equal(shapes.some(node => node.props.strokeDasharray !== undefined), false, detail);
  } else {
    assert.equal(graphic.props['data-sample-count'], 0, detail);
    assert.equal(shapes.some(node => node.type === 'polyline' || node.type === 'circle'), false, `${detail}: no sampled geometry`);
  }
}

test('unconfirmed, stale and abnormal quality readings never paint measurement fills or curves', () => {
  const good = live();
  const quality = good.state.point.quality;
  const failures = [undefined, {...good, confirmed: false}, {...good, state: {...good.state, availability: 'stale'}},
    live(undefined, {quality: {...quality, validity: 'bad'}}), live(undefined, {quality: {...quality, validity: 'suspect'}}),
    live(undefined, {quality: {...quality, freshness: 'stale'}}), live(undefined, {quality: {...quality, test: true}}),
    live(undefined, {quality: {...quality, substituted: true}}), live(undefined, {quality: null})];
  for (const kind of kinds) for (const [index, failure] of failures.entries()) {
    const reading = failure ? {...failure, trail: [{value: 10}, {value: 20}]} : undefined;
    assertPassive(widget(kind), reading, `${kind}: invalid input ${index}`);
    assert.doesNotMatch(markup(widget(kind), reading), /NaN|Infinity|<polyline/);
  }
});

test('static unbound widgets ignore accidental readings and never invent active measurement geometry', () => {
  for (const kind of kinds) {
    const element = createElement(kind, 0, 0);
    assertPassive(element, undefined, `${kind}: static template`);
    assertPassive(element, {...live(), trail: [{value: 10}, {value: 20}]}, `${kind}: static reading ignored`);
    assert.match(markup(element), /—/);
  }
});

test('confirmed current measurements paint the configured ratio, including safe integers and clamped limits', () => {
  for (const kind of ['bar', 'gauge']) {
    const element = widget(kind, {width: 200, height: 100, range: {minimum: -100, maximum: 100}});
    for (const [value, ratio] of [[{kind: 'float64', value: -50}, .25], [{kind: 'int64', value: '0'}, .5],
      [{kind: 'uint64', value: '50'}, .75], [{kind: 'float64', value: -1e308}, 0], [{kind: 'float64', value: 1e308}, 1]]) {
      const graphic = tree(element, live(value));
      near(graphic.props['data-ratio'], ratio);
      if (kind === 'bar') {
        const filled = nodes(graphic).filter(node => node.type === 'rect')[1];
        near(filled.props.width, element.width * ratio);
        assert.equal(filled.props.fill, colour);
      } else {
        const ring = nodes(graphic).find(node => node.type === 'circle' && node.props.strokeDasharray);
        const [painted, circumference] = ring.props.strokeDasharray.split(' ').map(Number);
        near(painted / circumference, ratio); assert.equal(ring.props.stroke, colour);
      }
      assert.doesNotMatch(markup(element, live(value)), /NaN|Infinity/);
    }
  }
});

test('real renderer uses exactly the latest 64 authorized samples and retains the precise latest text', () => {
  let readings = {};
  for (let index = 0; index < 90; index++) readings = advanceMeasurementReadings(readings,
    {[readingKey]: live({kind: 'float64', value: index}, {sourceTime: {seconds: '1791777600', nanos: index,
      precision: 'nanosecond', trust: 'trusted'}})});
  const element = widget('trend'), graphic = tree(element, readings[readingKey]);
  assert.equal(graphic.props['data-sample-count'], 64);
  const line = nodes(graphic).find(node => node.type === 'polyline');
  assert.equal(line.props.points.split(' ').length, 64);
  assert.match(markup(element, readings[readingKey]), /89\.00 A/);
  assert.match(markup(element, readings[readingKey]), /64\/64 次更新/);
  const scene = {...createScene('p', 's', '量测场景'), elements: [element]};
  const rendered = renderToStaticMarkup(React.createElement(SceneSvg, {scene, readings}));
  assert.match(rendered, /data-measurement-kind="trend" data-sample-count="64"/);
  assert.match(rendered, /源时间：.*000000089/);
});

test('unsafe 64-bit values remain exact text and cannot become rounded fills or trend samples', () => {
  for (const [kind, value] of [['uint64', '18446744073709551615'], ['int64', '9007199254740993']]) {
    const source = live({kind, value});
    const readings = advanceMeasurementReadings({}, {[readingKey]: source});
    for (const type of kinds) {
      const element = widget(type);
      assertPassive(element, readings[readingKey], `${type}: ${kind}`);
      const result = markup(element, readings[readingKey]);
      assert.ok(result.includes(value), `${type}: exact source digits`);
      assert.equal(result.includes(String(Number(value))), false, `${type}: no rounded numeric display`);
      assert.doesNotMatch(result, /<polyline|NaN|Infinity/);
    }
  }
});

test('trend normalization keeps both signs of extreme finite values inside the drawing bounds', () => {
  const element = widget('trend');
  let readings = {};
  for (const value of [-1e308, 0, 1e308]) readings = advanceMeasurementReadings(readings,
    {[readingKey]: live({kind: 'float64', value})});
  const graphic = tree(element, readings[readingKey]);
  const line = nodes(graphic).find(node => node.type === 'polyline');
  const points = line.props.points.split(' ').map(point => point.split(',').map(Number));
  assert.equal(points.length, 3);
  for (const [x, y] of points) assertPoint(x, y, element.width, element.height, 'extreme trend');
  assert.ok(points[0][1] > points[1][1] && points[1][1] > points[2][1]);
  assert.doesNotMatch(markup(element, readings[readingKey]), /NaN|Infinity/);
});

test('widget geometry remains bounded for one-unit dimensions and extreme valid aspect ratios', () => {
  for (const kind of kinds) for (const [width, height] of [[1, 1], [1, 10000], [10000, 1], [13, 997], [997, 13]]) {
    const element = widget(kind, {width, height});
    const reading = {...live(), trail: [{value: -1e308}, {value: 0}, {value: 1e308}]};
    const graphic = tree(element, reading);
    for (const node of nodes(graphic)) {
      const props = node.props, detail = `${kind}/${node.type}/${width}x${height}`;
      if (node.type === 'rect') {
        assertPoint(props.x ?? 0, props.y ?? 0, width, height, detail);
        assertPoint((props.x ?? 0) + props.width, (props.y ?? 0) + props.height, width, height, detail);
      } else if (node.type === 'circle') {
        assertPoint(props.cx - props.r, props.cy - props.r, width, height, detail);
        assertPoint(props.cx + props.r, props.cy + props.r, width, height, detail);
      } else if (node.type === 'polyline') {
        for (const point of props.points.split(' ')) assertPoint(...point.split(',').map(Number), width, height, detail);
      } else if (node.type === 'text') {
        assertPoint(props.x, props.y, width, height, detail);
        assert.ok(Number.isFinite(props.fontSize) && props.fontSize > 0, `${detail}: valid font size`);
      } else if (node.type === 'path') {
        const values = props.d.match(/[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:e[-+]?\d+)?/gi).map(Number);
        assertPoint(values[0], values[1], width, height, detail);
        assertPoint(values[2], values[1], width, height, detail);
      }
    }
    assert.doesNotMatch(markup(element, reading), /NaN|Infinity/);
  }
});

test('actual widget and scene renderers escape point text, units and scene names', () => {
  const hostile = '<script>alert("x")</script><img src=x onerror=evil>';
  for (const kind of kinds) {
    const element = widget(kind, {text: hostile, binding: {...binding, unit: hostile}});
    const readings = {[readingKey]: live({kind: 'text', value: hostile})};
    const scene = {...createScene('p', 's', hostile), elements: [element]};
    const result = renderToStaticMarkup(React.createElement(SceneSvg, {scene, readings}));
    assert.match(result, /&lt;script&gt;/);
    assert.match(result, /&lt;img/);
    assert.doesNotMatch(result, /<script|<img\b|<foreignObject|onerror="|onload="/);
    assertPassive(element, readings[readingKey], `${kind}: text source has no numeric geometry`);
  }
});
