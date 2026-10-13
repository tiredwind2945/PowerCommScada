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
const compiled = await build({entryPoints: [new URL('../features/screens/FillStyleFields.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-fill-style-'));
let FillStyleFields, defaultFillGradient;
try {
  const path = join(temporary, 'FillStyleFields.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({FillStyleFields, defaultFillGradient} = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

function nodes(tree) {
  if (!tree || typeof tree !== 'object') return [];
  return [tree, ...React.Children.toArray(tree.props?.children).flatMap(nodes)];
}
const select = (tree, label) => nodes(tree).find(node => node.type === 'select' && node.props['aria-label'] === label);

test('gradient controls initialize valid colours and emit deletion when restoring solid fill', () => {
  for (const fields of [{fill: '#16457b'}, {fill: 'none', stroke: '#64748b'}, {fill: 'none', stroke: 'none'}]) {
    const element = {...createElement('rectangle'), ...fields}, before = structuredClone(element), values = [];
    const tree = FillStyleFields({element, onChange: value => values.push(value)});
    select(tree, '填充样式').props.onChange({target: {value: 'gradient'}});
    assert.deepEqual(values[0], defaultFillGradient(element));
    assert.match(values[0].from, /^#[0-9a-f]{6}$/i);
    assert.match(values[0].to, /^#[0-9a-f]{6}$/i);
    const gradientTree = FillStyleFields({element: {...element, fillGradient: values[0]}, onChange: value => values.push(value)});
    select(gradientTree, '填充样式').props.onChange({target: {value: 'solid'}});
    assert.equal(values[1], undefined, 'solid selection removes the field through the property editor');
    assert.deepEqual(element, before);
  }
});

test('gradient controls preserve unedited stops and disable every field while editing is unavailable', () => {
  const gradient = {direction: 'vertical', from: '#16457b', to: '#0b1630'};
  const element = {...createElement('roundRectangle'), fillGradient: gradient}, values = [];
  const tree = FillStyleFields({element, onChange: value => values.push(value)});
  select(tree, '渐变方向').props.onChange({target: {value: 'diagonal'}});
  assert.deepEqual(values[0], {...gradient, direction: 'diagonal'});
  const colors = nodes(tree).filter(node => typeof node.type === 'function');
  colors.find(node => node.props.label === '渐变起色').props.onChange('#ffffff');
  colors.find(node => node.props.label === '渐变止色').props.onChange('#101d35');
  assert.deepEqual(values[1], {...gradient, from: '#ffffff'});
  assert.deepEqual(values[2], {...gradient, to: '#101d35'});
  assert.deepEqual(element.fillGradient, gradient);
  const markup = renderToStaticMarkup(React.createElement(FillStyleFields, {element, disabled: true, onChange: () => {}}));
  assert.equal((markup.match(/disabled=""/g) || []).length, 4, 'style, direction and both stops are disabled');
});

test('unsupported kinds do not expose gradient appearance controls', () => {
  for (const kind of ['text', 'breaker', 'scFirePanel', 'isoPowerTransformer'])
    assert.equal(FillStyleFields({element: createElement(kind), onChange: () => {}}), null, kind);
});
