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
import {stationSymbols} from '../features/screens/station/catalog.mjs';

// Render the production scene path as well as its icon body, using real React.
const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname,
  new URL('../features/screens/StationGraphic.jsx', import.meta.url).pathname],
  outdir: 'unused-fire-render-test', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-fire-render-'));
let ElementGraphic, StationGraphic;
try {
  for (const file of compiled.outputFiles)
    await writeFile(join(temporary, basename(file.path).replace(/\.js$/, '.mjs')), file.text);
  ({ElementGraphic} = await import(pathToFileURL(join(temporary, 'SceneSvg.mjs')).href));
  ({StationGraphic} = await import(pathToFileURL(join(temporary, 'StationGraphic.mjs')).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const fire = stationSymbols.filter(symbol => symbol.category === 'fire');
const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false};
const mappingColor = '#ec4899';
const binding = {nodeId: 'node', pointId: 'fire-state', property: 'state', decimals: 0, unit: '',
  states: [{value: 'detected', label: '现场定义的探测状态', color: mappingColor}]};
const live = (patch = {}) => ({confirmed: true, state: {availability: 'current', point: {
  value: {kind: 'enumeration', code: 'detected'}, quality: {...quality, ...patch},
  sourceTime: {seconds: '1', nanos: 1}, receivedTime: {seconds: '2', nanos: 2}}}});
const body = (element, props = {}) => renderToStaticMarkup(React.createElement(StationGraphic, {element, ...props}));
const sceneElement = (element, reading, compact = false) => renderToStaticMarkup(React.createElement(ElementGraphic,
  {element, reading, compact}));
const geometry = markup => markup.replace(/\sdata-[\w-]+="[^"]*"/g, '')
  .replace(/<(?:text|title)\b[^>]*>[\s\S]*?<\/(?:text|title)>/g, '')
  .replace(/\s(?:fill|stroke|color|opacity|style)="[^"]*"/g, '');
const fills = markup => [...markup.matchAll(/\sfill="(#[0-9a-f]{6})"/gi)].map(match => match[1].toLowerCase());
const safe = (markup, message) => {
  assert.doesNotMatch(markup, /NaN|Infinity/, message);
  assert.doesNotMatch(markup, /<(?:script|foreignObject|image|use|iframe|object|animate|set)\b/i, message);
  assert.doesNotMatch(markup, /<[^>]*\s(?:href|xlink:href|src|onload|onclick|onerror)=|url\(/i, message);
};

test('fire equipment remains recognizable by eight distinct silhouettes and device palettes', () => {
  assert.equal(fire.length, 8);
  const silhouettes = new Set(), baseColors = new Set();
  for (const {kind} of fire) {
    const element = createElement(kind), markup = body(element, {compact: true});
    assert.match(markup, /<(?:path|rect|circle|ellipse)\b/, kind);
    safe(markup, kind);
    silhouettes.add(geometry(markup));
    baseColors.add(element.fill);
    assert.ok(new Set(fills(markup)).size >= 2, `${kind}: device details remain visible`);
  }
  assert.equal(silhouettes.size, 8, 'shape identity survives removing colors, labels and kind attributes');
  assert.ok(baseColors.size >= 4, 'detectors, manual buttons, sounders and control cabinets have distinct device colors');
});

test('legacy shared pink defaults are redrawn while deliberate fill and contour edits remain editable', () => {
  const legacyPalettes = new Set();
  for (const {kind} of fire) {
    legacyPalettes.add(JSON.stringify([...new Set(fills(body({...createElement(kind), fill: '#fff1f2'}, {compact: true})))]));
    const customized = body({...createElement(kind), fill: '#a3e635', stroke: '#7c3aed', strokeWidth: 3});
    assert.match(customized, /fill="#a3e635"/, `${kind}: user-selected housing color`);
    assert.match(customized, /stroke="#7c3aed"/, `${kind}: user-selected outline color`);
    safe(customized, kind);
  }
  assert.ok(legacyPalettes.size >= 4, 'saved icons with the old uniform default also gain hardware-specific palettes');
});

test('saved previous device defaults adopt the modern drawing while custom styles still survive scene reload', () => {
  const savedDefaults = {
    scSmokeDetector: ['#f8fafc', '#486071'], scHeatDetector: ['#fffaf2', '#705947'],
    scFlameDetector: ['#dc8e3b', '#70523d'], scAspiratingDetector: ['#f5faf9', '#425e69'],
    scManualCallPoint: ['#cf484a', '#7c3a45'], scSounderBeacon: ['#edf0f3', '#596371'],
    scFirePanel: ['#35485b', '#293d50'], scFireZone: ['#f4f9f8', '#526d78'],
  };
  for (const {kind} of fire) {
    const element = createElement(kind), [fill, stroke] = savedDefaults[kind];
    const reloaded = JSON.parse(JSON.stringify({...element, fill, stroke}));
    assert.equal(body(reloaded, {compact: true}), body(element, {compact: true}),
      `${kind}: existing saved default gains the same modern appearance as a new instance`);
    const custom = JSON.parse(JSON.stringify({...reloaded, fill: '#a3e635', stroke: '#7c3aed'}));
    const markup = body(custom, {compact: true});
    assert.match(markup, /fill="#a3e635"/, `${kind}: saved custom fill survives`);
    assert.match(markup, /stroke="#7c3aed"/, `${kind}: saved custom contour survives`);
  }
});

test('live mapping colors are honored only for confirmed current readings through ElementGraphic', () => {
  const uncertain = [undefined, {...live(), confirmed: false}, {...live(), state: {...live().state, availability: 'stale'}},
    live({validity: 'bad'}), live({validity: 'suspect'}), live({freshness: 'stale'}), live({freshness: 'unknown'}),
    live({test: true}), live({substituted: true})];
  for (const {kind} of fire) {
    const element = {...createElement(kind), binding};
    const current = sceneElement(element, live());
    assert.match(current, /data-station-status="current"/, kind);
    assert.match(current, /(?:stroke|fill)="#ec4899"/, `${kind}: current binding color survives the redraw`);
    for (const reading of uncertain) {
      const markup = sceneElement(element, reading);
      assert.doesNotMatch(markup, /data-station-status="current"/, `${kind}: uncertain data cannot look current`);
      assert.doesNotMatch(markup, /(?:stroke|fill)="#ec4899"/, `${kind}: uncertainty suppresses the observed mapping color`);
      assert.match(markup, /(?:stroke|fill)="#64748b"/, `${kind}: neutral uncertainty cue remains visible`);
      safe(markup, kind);
    }
  }
});

test('compact fire palettes ignore bindings and ambient live state', () => {
  for (const {kind} of fire) {
    const element = createElement(kind), baseline = body(element, {compact: true});
    const ambient = body({...element, binding}, {compact: true, state: {status: 'bad', color: mappingColor},
      statuses: {alarm: {status: 'current', meaning: 'active', color: '#dc2626'}}});
    assert.equal(ambient, baseline, kind);
    assert.equal(sceneElement({...element, binding}, live({validity: 'bad'}), true),
      sceneElement(element, undefined, true), `${kind}: shipped thumbnail path also stays static`);
  }
});

test('bound uncertain equipment desaturates the device body and keeps a neutral state cue', () => {
  for (const {kind} of fire) {
    const element = {...createElement(kind), binding};
    for (const status of ['unknown', 'stale', 'bad', 'suspect', 'test', 'substituted']) {
      const markup = body(element, {state: {status, color: '#64748b'}});
      assert.match(markup, new RegExp(`data-station-status="${status}"`), kind);
      for (const color of fills(markup)) {
        if (color === '#64748b') continue; // Shared explicit uncertainty marker.
        assert.equal(color.slice(1, 3), color.slice(3, 5), `${kind}/${status}/${color}: no coloured housing suggests current data`);
        assert.equal(color.slice(3, 5), color.slice(5, 7), `${kind}/${status}/${color}: no coloured housing suggests current data`);
      }
      safe(markup, `${kind}/${status}`);
    }
  }
});

test('fire bodies remain finite and resource-free at allowed scene size limits and extreme aspect ratios', () => {
  for (const {kind} of fire)
    for (const [width, height] of [[1, 1], [1, 10000], [10000, 1], [10000, 10000]]) {
      const element = {...createElement(kind), width, height, rotation: 45};
      safe(body(element), `${kind}/${width}/${height}`);
      safe(sceneElement(element, undefined), `${kind}/${width}/${height}/scene`);
    }
});
