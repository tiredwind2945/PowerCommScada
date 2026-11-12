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
import {readingKey} from '../features/screens/equipment-status.mjs';

const require = createRequire(import.meta.url);
const result = await build({entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname],
  outdir: 'unused-station-scene-test', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', plugins: [{name: 'react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const directory = await mkdtemp(join(tmpdir(), 'station-scene-render-'));
let ElementGraphic, SceneSvg;
try {
  const file = join(directory, 'render.mjs');
  await writeFile(file, result.outputFiles.find(output => output.path.endsWith('.js') || output.path === '<stdout>').text);
  ({ElementGraphic, SceneSvg} = await import(pathToFileURL(file).href));
} finally {await rm(directory, {recursive: true, force: true});}
const binding = (pointId = 'position', states = []) => ({nodeId: 'node', pointId, property: 'state', unit: '', decimals: 0, states});
const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false};
const live = (value, q = {}) => ({confirmed: true, state: {availability: 'current', point: {
  value, quality: {...quality, ...q}, sourceTime: {seconds: '1', nanos: 12}, receivedTime: {seconds: '2', nanos: 34}}}});
const render = (e, reading, readings = {}) => renderToStaticMarkup(React.createElement(ElementGraphic, {element: e, reading, readings}));

test('explicit meaning drives every shipped contact family while legacy mappings remain compatible', () => {
  for (const kind of ['breaker', 'disconnector', 'drawiconSwitch', 'drawiconTruckSwitch', 'isoCircuitBreaker', 'scWithdrawableBreaker']) {
    const e = {...createElement(kind), binding: binding('position', [{value: '1', label: '分位', color: '#16a34a', meaning: 'open'}])};
    assert.match(render(e, live({kind: 'enumeration', code: '1'})), /data-switch-state="open"/, kind);
    e.binding.states = [{value: 'custom', label: '合位', color: '#dc2626', meaning: 'closed'}];
    assert.match(render(e, live({kind: 'enumeration', code: 'custom'})), /data-switch-state="closed"/, kind);
  }
  const legacy = {...createElement('breaker'), binding: binding()};
  assert.match(render(legacy, live({kind: 'enumeration', code: '1'})), /data-switch-state="closed"/);
});

test('unknown and native contradictory contact captions never claim normal positions', () => {
  const e = {...createElement('scThreePositionSwitch'), binding: binding()};
  const unknown = render(e, live({kind: 'enumeration', code: '1'}));
  assert.match(unknown, /data-switch-state="unknown"/); assert.match(unknown, />位置未知<\/text>/);
  assert.doesNotMatch(unknown, /fill="#dc2626"/);
  e.binding.states = [{value: 'intermediate', label: '合闸', color: '#dc2626', meaning: 'closed'}];
  const middle = render(e, live({kind: 'doublePoint', value: 'intermediate'}));
  assert.match(middle, /data-switch-state="intermediate"/); assert.match(middle, />中间位<\/text>/);
  assert.doesNotMatch(middle, />合闸<\/text>/);
});

test('collector switch without centralized semantics stays unknown for live values',()=>{
  const e={...createElement('breaker'),binding:binding(),bindingSlot:{key:'switch',label:'高压刀闸',property:'state',unit:'',decimals:0}};
  for(const value of [{kind:'singlePoint',value:true},{kind:'singlePoint',value:false},{kind:'doublePoint',value:'on'}]) {
    const output=render(e,live(value));
    assert.match(output,/data-switch-state="unknown"/);
    assert.match(output,/>位置未知<\/text>/);
  }
});

test('SceneSvg forwards all independent readings to the production equipment renderer', () => {
  const e = {...createElement('scWithdrawableBreaker'), binding: binding(), statusBindings: {
    racking: binding('racking', [{value: 'test-position', color: '#1768e8', label: '试验位置', meaning: 'test'}]),
    trip: binding('trip'), storedEnergy: binding('energy'), earthing: binding('earth'),
  }};
  const scene = {...createScene('p', 's', '设备'), elements: [e]};
  const readings = {[readingKey(e.binding)]: live({kind: 'singlePoint', value: false}),
    [readingKey(e.statusBindings.racking)]: live({kind: 'enumeration', code: 'test-position'}),
    [readingKey(e.statusBindings.trip)]: live({kind: 'singlePoint', value: true}),
    [readingKey(e.statusBindings.storedEnergy)]: live({kind: 'singlePoint', value: false}),
    [readingKey(e.statusBindings.earthing)]: live({kind: 'singlePoint', value: true})};
  const markup = renderToStaticMarkup(React.createElement(SceneSvg, {scene, readings}));
  assert.match(markup, /data-station-racking="test"/);
  assert.match(markup, /data-station-trip="active"/);
  assert.match(markup, /data-station-stored-energy="inactive"/);
  assert.match(markup, /data-station-earthing="earthed"/);
  for (const role of Object.keys(e.statusBindings)) assert.match(markup, new RegExp(`data-equipment-badge="${role}"`));
  assert.doesNotMatch(markup, /NaN|Infinity|<script\b|foreignObject/);
});

test('all quality flags coexist and numeric table cells keep their existing unobtrusive quality cues', () => {
  const reading = live({kind: 'singlePoint', value: true}, {validity: 'bad', freshness: 'stale', test: true, substituted: true});
  const e = {...createElement('scCamera'), binding: binding()};
  const markup = render(e, reading);
  for (const key of ['bad', 'stale', 'test', 'substituted']) assert.match(markup, new RegExp(`data-equipment-badge="${key}"`));
  const cell = {...createElement('value'), binding: {...binding(), property: 'value'}};
  assert.doesNotMatch(render(cell, live({kind: 'float64', value: 12}, {validity: 'bad'})), /data-equipment-badge=/);
});
