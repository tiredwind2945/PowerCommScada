import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp, writeFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints:[new URL('../app/WorkspaceNavigation.jsx', import.meta.url).pathname], bundle:true, write:false, format:'esm', platform:'node', logLevel:'silent', plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react$/},()=>({path:pathToFileURL(require.resolve('react')).href,external:true}));}}]});
const temporary = await mkdtemp(join(tmpdir(), 'central-runtime-navigation-'));
let WorkspaceNavigation;
try {
  const file = join(temporary, 'navigation.mjs');
  await writeFile(file, compiled.outputFiles[0].text);
  ({WorkspaceNavigation} = await import(pathToFileURL(file).href));
} finally {await rm(temporary, {recursive:true, force:true});}

const items = [{id:'ops',label:'运行监控',path:'/ops',group:'runtime'}];
const render = business => renderToStaticMarkup(React.createElement(WorkspaceNavigation,{items,modules:[],path:'/ops',business,onNavigate(){}}));

test('central runtime child navigation is mounted only for the central business', () => {
  assert.match(render('central'), /id="central-runtime-navigation"/);
  assert.doesNotMatch(render('auxiliary'), /id="central-runtime-navigation"/);
  assert.doesNotMatch(render('forward'), /id="central-runtime-navigation"/);
});

test('central child navigation is not offered when runtime workspace is unavailable', () => {
  const markup = renderToStaticMarkup(React.createElement(WorkspaceNavigation,{items:[],modules:[],path:'/engineering',business:'central',onNavigate(){}}));
  assert.doesNotMatch(markup, /id="central-runtime-navigation"/);
});

test('central runtime views follow granted modules and preserve navigation order', async () => {
  const {centralRuntimeViews} = await import('../features/project/central-runtime-navigation.mjs');
  const ids = modules => centralRuntimeViews(new Set(modules)).map(view => typeof view === 'string' ? view : view.id);
  assert.deepEqual(ids(['screens','monitoring','history','alarms','control','equipment']), ['screen','realtime','history','alarms','control','equipment','reports']);
  assert.deepEqual(ids(['monitoring','equipment']), ['realtime','equipment','reports']);
  assert.deepEqual(ids([]), []);
});

test('central runtime entry falls back when screens are unavailable', async () => {
  const {centralRuntimeDefault} = await import('../features/project/central-runtime-navigation.mjs');
  assert.equal(centralRuntimeDefault(new Set(['screens','monitoring'])), 'screen');
  assert.equal(centralRuntimeDefault(new Set(['monitoring'])), 'realtime');
  assert.equal(centralRuntimeDefault(new Set(['history'])), 'history');
});

test('each absent capability hides its corresponding central views', async () => {
  const {centralRuntimeViews, centralRuntimeDefault} = await import('../features/project/central-runtime-navigation.mjs');
  for (const [capability, expected] of [
    ['screens',['screen']], ['monitoring',['realtime','reports']], ['history',['history']],
    ['alarms',['alarms']], ['control',['control']], ['equipment',['equipment']]
  ]) assert.deepEqual(centralRuntimeViews(new Set([capability])), expected);
  assert.equal(centralRuntimeDefault(new Set()), null);
  assert.deepEqual(centralRuntimeViews(new Set(['configuration'])), []);
});
