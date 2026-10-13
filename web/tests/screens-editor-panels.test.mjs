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
const compiled = await build({entryPoints: [new URL('../features/screens/EditorPanels.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-editor-panels-'));
let EditorTabs, PanelResizeHandle, editorTabIds, editorTabKeyIndex, clampPanelWidth, panelKeyWidth, panelPointerWidth;
try {
  const path = join(temporary, 'EditorPanels.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({EditorTabs, PanelResizeHandle, editorTabIds, editorTabKeyIndex, clampPanelWidth, panelKeyWidth, panelPointerWidth}
    = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const items = [{id: 'palette', label: '图元库'}, {id: 'components', label: '组件库'}, {id: 'objects', label: '对象 6'}];
const renderTabs = value => renderToStaticMarkup(React.createElement(EditorTabs,
  {id: 'editor-left', label: '左侧面板', items, value, onChange() {}}));

test('each editor tab controls the panel whose accessible name points back to that tab', () => {
  for (const item of items) {
    const ids = editorTabIds('editor-left', item.id);
    const markup = renderToStaticMarkup(React.createElement(React.Fragment, null,
      React.createElement(EditorTabs, {id: 'editor-left', label: '左侧面板', items, value: item.id, onChange() {}}),
      React.createElement('div', {role: 'tabpanel', id: ids.panel, 'aria-labelledby': ids.tab}, '内容')));
    assert.match(markup, /role="tablist" aria-label="左侧面板" aria-orientation="horizontal"/);
    assert.match(markup, new RegExp(`id="${ids.tab}" role="tab" aria-selected="true" aria-controls="${ids.panel}" tabindex="0"`));
    assert.match(markup, new RegExp(`role="tabpanel" id="${ids.panel}" aria-labelledby="${ids.tab}"`));
  }
});

test('only the selected tab enters sequential keyboard focus, including after changing the selection', () => {
  for (const item of items) {
    const markup = renderTabs(item.id);
    const buttons = [...markup.matchAll(/<button\b[^>]*>/g)].map(match => match[0]);
    assert.equal(buttons.length, items.length);
    assert.equal(buttons.filter(button => button.includes('tabindex="0"')).length, 1);
    for (let index = 0; index < items.length; index++) {
      assert.ok(buttons[index].includes(`tabindex="${items[index].id === item.id ? 0 : -1}"`));
      assert.ok(buttons[index].includes(`aria-selected="${items[index].id === item.id}"`));
    }
  }
});

test('tab arrow navigation follows DOM order and wraps while Home and End select the first and last tabs', () => {
  let index = 0;
  const forward = [];
  for (let step = 0; step < 4; step++) {index = editorTabKeyIndex('ArrowRight', index, items.length);forward.push(index);}
  assert.deepEqual(forward, [1, 2, 0, 1]);
  assert.equal(editorTabKeyIndex('ArrowLeft', 0, items.length), 2);
  assert.equal(editorTabKeyIndex('Home', 2, items.length), 0);
  assert.equal(editorTabKeyIndex('End', 0, items.length), 2);
  assert.equal(editorTabKeyIndex('ArrowRight', 0, 1), 0);
  for (const key of ['Tab', 'Enter', 'ArrowDown', 'Delete', ' ', 'toString']) assert.equal(editorTabKeyIndex(key, 1, items.length), undefined);
  for (const [index, count] of [[0, 0], [-1, 3], [3, 3], [0.5, 3], [0, 1.5]])
    assert.equal(editorTabKeyIndex('ArrowRight', index, count), undefined);
});

test('panel separators expose orientation, width and bounded keyboard access', () => {
  for (const [side, label, value] of [['left', '调整图库宽度', 210], ['right', '调整属性宽度', 282]]) {
    const markup = renderToStaticMarkup(React.createElement(PanelResizeHandle, {side, value, onChange() {}}));
    assert.match(markup, new RegExp(`role="separator" aria-label="${label}"`));
    assert.match(markup, /aria-orientation="vertical" aria-valuemin="180" aria-valuemax="420"/);
    assert.match(markup, new RegExp(`aria-valuenow="${value}" aria-valuetext="${value} 像素" tabindex="0"`));
  }
});

test('resize pointer and arrow movement tracks the physical boundary on each side and remains bounded', () => {
  assert.equal(panelPointerWidth('left', 210, 100, 132), 242);
  assert.equal(panelPointerWidth('right', 282, 100, 132), 250);
  assert.equal(panelKeyWidth('left', 210, 'ArrowRight'), 226);
  assert.equal(panelKeyWidth('left', 210, 'ArrowLeft'), 194);
  assert.equal(panelKeyWidth('right', 282, 'ArrowRight'), 266);
  assert.equal(panelKeyWidth('right', 282, 'ArrowLeft'), 298);
  for (const side of ['left', 'right']) {
    assert.equal(panelKeyWidth(side, 250, 'Home'), 180);
    assert.equal(panelKeyWidth(side, 250, 'End'), 420);
    assert.equal(panelKeyWidth(side, 250, 'Enter'), undefined);
  }
  assert.equal(panelPointerWidth('left', 210, 100, -10000), 180);
  assert.equal(panelPointerWidth('right', 282, 100, -10000), 420);
  assert.equal(clampPanelWidth(209.6), 210);
  assert.equal(clampPanelWidth(-1), 180);
  assert.equal(clampPanelWidth(1000), 420);
});
