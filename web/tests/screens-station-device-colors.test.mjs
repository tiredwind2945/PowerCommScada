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
import {createElement} from '../features/screens/model.mjs';
import {stationDeviceStyles, resolveStationDeviceStyle} from '../features/screens/station/device-style.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: ['StationGraphic.jsx', 'SceneSvg.jsx'].map(file =>
  new URL(`../features/screens/${file}`, import.meta.url).pathname), outdir: 'unused-station-colors',
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const directory = await mkdtemp(join(tmpdir(), 'station-device-colors-'));
let StationGraphic, ElementGraphic;
try {
  for (const file of compiled.outputFiles) await writeFile(join(directory, basename(file.path).replace(/\.js$/, '.mjs')), file.text);
  ({StationGraphic} = await import(pathToFileURL(join(directory, 'StationGraphic.mjs')).href));
  ({ElementGraphic} = await import(pathToFileURL(join(directory, 'SceneSvg.mjs')).href));
} finally {await rm(directory, {recursive: true, force: true});}
const body = (element, props = {}) => renderToStaticMarkup(React.createElement(StationGraphic, {element, ...props}));
const render = (element, reading, compact = false) => renderToStaticMarkup(React.createElement(ElementGraphic, {element, reading, compact}));
const colors = markup => [...markup.matchAll(/\s(?:fill|stroke)="(#[0-9a-f]{6})"/gi)].map(match => match[1].toLowerCase());
const gray = color => color.slice(1, 3) === color.slice(3, 5) && color.slice(3, 5) === color.slice(5, 7);
const binding = {nodeId: 'node', pointId: 'state', property: 'state', unit: '', decimals: 0,
  states: [{value: 'custom', label: '现场状态', color: '#ec4899', meaning: 'open'}]};
const live = patch => ({confirmed: true, state: {availability: 'current', point: {
  value: {kind: 'enumeration', code: 'custom'}, quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, ...patch},
  sourceTime: {seconds: '1', nanos: 12}, receivedTime: {seconds: '2', nanos: 34}}}});

test('all 32 environment, security, process and power devices have layered built-in colour without executable content', () => {
  assert.equal(Object.keys(stationDeviceStyles).length, 32);
  for (const kind of Object.keys(stationDeviceStyles)) {
    const markup = body(createElement(kind), {compact: true});
    const fills = new Set([...markup.matchAll(/\sfill="(#[0-9a-f]{6})"/gi)].map(match => match[1]));
    assert.ok(fills.size >= 2 && new Set(colors(markup)).size >= 3, `${kind}: separate materials stay visible`);
    assert.ok(colors(markup).some(color => !gray(color)), `${kind}: appearance has colour`);
    assert.doesNotMatch(markup, /NaN|Infinity|<(?:script|foreignObject|image|use|iframe|animate|set)\b|(?:href|src|onclick)=|url\(/i, kind);
  }
});

test('old neutral templates acquire device colours and deliberate housing/outline edits survive', () => {
  for (const [kind, style] of Object.entries(stationDeviceStyles)) {
    for (const fill of ['#e2e8f0', '#f8fafc', '#eff6ff']) {
      const element = JSON.parse(JSON.stringify({...createElement(kind), fill, stroke: '#64748b'}));
      assert.match(body(element, {compact: true}), new RegExp(`fill="${style.base}"`), `${kind}: old template default`);
    }
    const edited = body({...createElement(kind), fill: '#f59e0b', stroke: '#7c3aed'});
    assert.match(edited, /fill="#f59e0b"/, `${kind}: saved housing colour`);
    assert.match(edited, /stroke="#7c3aed"/, `${kind}: saved outline colour`);
    assert.equal(resolveStationDeviceStyle({kind, element: {fill: 'none'}}).base, 'none');
  }
});

test('only confirmed current readings retain mapping colours; stale, bad, substituted and unconfirmed readings gray the body', () => {
  const uncertain = [undefined, {...live(), confirmed: false},
    {...live(), state: {...live().state, availability: 'stale'}}, live({validity: 'bad'}), live({validity: 'suspect'}),
    live({freshness: 'stale'}), live({freshness: 'unknown'}), live({test: true}), live({substituted: true})];
  for (const kind of Object.keys(stationDeviceStyles)) {
    const element = {...createElement(kind), binding};
    assert.match(render(element, live()), /data-station-status="current"/);
    assert.match(render(element, live()), /(?:stroke|fill)="#ec4899"/, `${kind}: observed caption preserves mapping`);
    for (const reading of uncertain) {
      const markup = render(element, reading);
      assert.doesNotMatch(markup, /data-station-status="current"|(?:stroke|fill)="#ec4899"/, kind);
      // Shared quality/caption cues use their established neutral colour; housing
      // material surfaces must lose their chroma when the primary source is invalid.
      const palette = resolveStationDeviceStyle({kind, element, observed: true, state: {status: 'unknown'}});
      assert.ok(Object.entries(palette).every(([key, color]) => key === 'edge' || gray(color)), kind);
      const glyph = body(element, {state: {status: 'unknown'}, contactState: 'unknown'});
      assert.ok(colors(glyph).every(color => gray(color) || color === '#64748b'), `${kind}: actual unavailable body has no material chroma`);
      assert.match(markup, /(?:stroke|fill)="#64748b"/, `${kind}: uncertainty is visible`);
    }
  }
});

test('palette thumbnails ignore ambient readings and valve/damper unknown geometry keeps its own state', () => {
  for (const kind of Object.keys(stationDeviceStyles)) {
    const element = createElement(kind), baseline = body(element, {compact: true});
    assert.equal(body({...element, binding}, {compact: true, contactState: 'invalid', state: {status: 'bad', color: '#ec4899'}}), baseline, kind);
  }
  for (const kind of ['scValve', 'scDamper']) {
    const element = {...createElement(kind), binding};
    const closed = body(element, {contactState: 'closed', state: {status: 'current'}});
    for (const contactState of ['unknown', 'intermediate', 'invalid']) {
      const markup = body(element, {contactState, state: {status: 'unknown'}});
      assert.match(markup, new RegExp(`data-station-contact="${contactState}"`));
      assert.match(markup, /stroke="#64748b"/);
      assert.notEqual(markup, closed);
    }
  }
});
