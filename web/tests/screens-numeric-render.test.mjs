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

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/NumericField.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-numeric-render-'));
let NumericField;
try {
  const path = join(temporary, 'NumericField.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({default: NumericField} = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

test('numeric inspector renders precise text with an accessible field label without submitting', () => {
  let calls = 0;
  const markup = renderToStaticMarkup(React.createElement(NumericField, {value: 123.456789123456,
    'aria-label': '图元 X 坐标', min: -100000, max: 100000, onCommit: () => {calls++;}}));
  assert.match(markup, /type="text"/);
  assert.match(markup, /inputMode="decimal"/);
  assert.match(markup, /aria-label="图元 X 坐标"/);
  assert.match(markup, /value="123\.456789123456"/);
  assert.doesNotMatch(markup, /type="number"|aria-invalid="true"/);
  assert.equal(calls, 0);
});

test('mixed numeric values have a blank draft and multiple-value placeholder', () => {
  const markup = renderToStaticMarkup(React.createElement(NumericField, {value: 12, mixed: true,
    'aria-label': '图元宽度', onCommit: () => {throw new Error('Rendering must not edit');}}));
  assert.match(markup, /placeholder="多个值"/);
  assert.match(markup, /value=""/);
  assert.doesNotMatch(markup, /value="12"/);
});

test('disabled integer fields retain their exact value and native keyboard-safe textbox semantics', () => {
  const markup = renderToStaticMarkup(React.createElement(NumericField, {value: -123, disabled: true, integer: true,
    'aria-label': '图元图层'}));
  assert.match(markup, /inputMode="numeric"/);
  assert.match(markup, /disabled=""/);
  assert.match(markup, /value="-123"/);
  assert.doesNotMatch(markup, /role="spinbutton"/);
});
