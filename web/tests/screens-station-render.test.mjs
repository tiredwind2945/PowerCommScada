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
import {stationSymbols, stationSymbolMap, stationGroups} from '../features/screens/station/catalog.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/StationGraphic.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-station-render-'));
let StationGraphic;
try {
  const path = join(temporary, 'station.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({StationGraphic} = await import(pathToFileURL(path).href));
} finally { await rm(temporary, {recursive: true, force: true}); }
const element = (kind, overrides = {}) => ({kind, ...stationSymbolMap.get(kind).defaults,
  width: 120, height: 108, stroke: '#334155', strokeWidth: 2, ...overrides});
const render = (kind, props = {}, fields = {}) => renderToStaticMarkup(React.createElement(StationGraphic,
  {element: element(kind, fields), ...props}));
const shapeBody = markup => markup.replace(/\sdata-[\w-]+="[^"]*"/g, '')
  .replace(/<text\b[^>]*>[\s\S]*?<\/text>/g, '').replace(/<title\b[^>]*>[\s\S]*?<\/title>/g, '');

test('all 61 original station bodies are distinct without labels or identity attributes', () => {
  assert.equal(stationSymbols.length, 61);
  assert.equal(stationSymbolMap.size, 61);
  const seen = new Map();
  for (const symbol of stationSymbols) {
    assert.ok(stationGroups.some(group => group.id === symbol.category), symbol.kind);
    const markup = render(symbol.kind);
    assert.match(markup, /<(?:path|circle|rect)\b/, symbol.kind);
    assert.doesNotMatch(markup, /NaN|Infinity|<(?:script|foreignObject|image|use|video|animate|set)\b|(?:href|src|onclick)=|url\(/i, symbol.kind);
    const geometry = shapeBody(markup);
    assert.equal(seen.has(geometry), false, `${symbol.kind} must differ from ${seen.get(geometry)}`);
    seen.set(geometry, symbol.kind);
  }
});

test('contact positions preserve open, closed, intermediate, invalid and unknown distinctions', () => {
  for (const {kind} of stationSymbols.filter(symbol => symbol.contact)) {
    const outputs = new Map();
    for (const contactState of ['open','closed','intermediate','invalid','unknown']) {
      const markup = render(kind, {contactState});
      assert.match(markup, new RegExp(`data-station-contact="${contactState}"`), kind);
      assert.doesNotMatch(markup, /NaN|Infinity/, `${kind}/${contactState}`);
      outputs.set(contactState, markup);
    }
    assert.notEqual(outputs.get('closed'), outputs.get('open'), `${kind}: contact moves`);
    for (const state of ['intermediate','invalid','unknown']) {
      assert.match(outputs.get(state), /stroke="#64748b"/, `${kind}/${state}: uncertainty remains visible`);
      assert.notEqual(shapeBody(outputs.get(state)), shapeBody(outputs.get('closed')), `${kind}/${state}: does not look closed`);
    }
  }
  assert.notEqual(shapeBody(render('scThreePositionSwitch', {contactState:'earthed'})),
    shapeBody(render('scThreePositionSwitch', {contactState:'closed'})));
});

test('withdrawable breaker has independent racking and uncertainty geometry', () => {
  const status = meaning => ({meaning, status:'current', color:'#16a34a'});
  const positions = ['rackedIn','test','rackedOut'].map(meaning => render('scWithdrawableBreaker',
    {contactState:'closed', statuses:{racking:status(meaning)}}));
  assert.equal(new Set(positions.map(shapeBody)).size, 3);
  const stale = render('scWithdrawableBreaker', {contactState:'closed',
    statuses:{racking:{...status('rackedIn'),status:'stale'},trip:{...status('active'),status:'unknown'},storedEnergy:{...status('active'),status:'bad'},earthing:{...status('earthed'),status:'stale'}}});
  assert.match(stale, /data-station-racking="unknown"/);
  assert.match(stale, /data-station-trip="unknown"/);
  assert.match(stale, /data-station-stored-energy="unknown"/);
  assert.match(stale, /data-station-earthing="unknown"/);
  assert.match(stale, /data-station-indeterminate="true"/);
  assert.doesNotMatch(stale, /data-station-racking="rackedIn"|data-station-trip="active"/);
  assert.notEqual(shapeBody(render('scWithdrawableBreaker', {statuses:{earthing:status('earthed')}})),
    shapeBody(render('scWithdrawableBreaker', {statuses:{earthing:status('open')}})));
});

test('palette stays neutral despite ambient state inputs and nonsquare resizing preserves aspect', () => {
  const baseline = render('scWithdrawableBreaker', {compact:true});
  const ambient = render('scWithdrawableBreaker', {compact:true, contactState:'unknown', state:{status:'bad',color:'#dc2626'},
    statuses:{racking:{status:'current',meaning:'rackedOut'},trip:{status:'current',meaning:'active'}}}, {binding:{pointId:'p'}});
  assert.equal(ambient, baseline);
  assert.match(render('scSmokeDetector', {}, {width:240,height:108}), /translate\(60 0\) scale\(1\)/);
  assert.match(render('scSmokeDetector', {}, {width:120,height:216}), /translate\(0 54\) scale\(1\)/);
});
