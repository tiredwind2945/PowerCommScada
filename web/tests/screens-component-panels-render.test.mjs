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
import {createElement} from '../features/screens/model.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/ComponentPanels.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty'},
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react(?:-dom)?$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-component-panel-render-'));
let BatchBindingDialog, SaveComponentDialog;
try {
  const path = join(temporary, 'ComponentPanels.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({BatchBindingDialog, SaveComponentDialog} = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const props = {slots: [{key: 'u', label: '电压', property: 'value'}],
  choices: [{pointId: 'server-matched', name: '母线电压', nodes: ['node']}], loaded: true,
  onLoad: () => {}, onClose: () => {}, onApply: () => {throw new Error('Rendering must not apply');}};

test('batch binding displays server-matched results without a second client-side search filter', () => {
  const markup = renderToStaticMarkup(React.createElement(BatchBindingDialog, {...props, search: 'remote-normalized-query', onSearch: () => {}}));
  assert.match(markup, /value="remote-normalized-query"/);
  assert.match(markup, /母线电压/);
  assert.match(markup, /server-matched/);
  assert.match(markup, /aria-label="批量绑定搜索点位"/);
});

test('directory loading and errors are local and disable selecting or submitting stale results', () => {
  const markup = renderToStaticMarkup(React.createElement(BatchBindingDialog, {...props, busy: true, directoryError: '点目录读取失败，请重试。'}));
  assert.match(markup, /role="status"[^>]*>正在读取匹配点位/);
  assert.match(markup, /role="alert"[^>]*>点目录读取失败/);
  assert.match(markup, /<select[^>]*aria-label="批量绑定 电压"[^>]*disabled=""/);
  assert.match(markup, /<button[^>]*type="submit"[^>]*disabled=""/);
});

test('component precision uses the same local numeric drafts as the scene inspector', () => {
  const element = {...createElement('value', 0, 0), id: 'meter', bindingSlot: {key: 'u', label: '电压', property: 'value', unit: 'kV', decimals: 2}};
  const template = {schemaVersion: 1, id: 'component', name: '主变量测', width: 200, height: 100, elements: [element], resources: []};
  const markup = renderToStaticMarkup(React.createElement(SaveComponentDialog, {template, onClose: () => {}, onSave: () => {}}));
  assert.match(markup, /aria-label="插槽精度 meter"[^>]*type="text"[^>]*inputMode="numeric"/);
  assert.doesNotMatch(markup, /type="number"/);
});
