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

test('all businesses mount the shared runtime navigation', () => {
  assert.match(render('central'), /id="central-runtime-navigation"/);
  assert.match(render('auxiliary'), /id="central-runtime-navigation"/);
  assert.match(render('forward'), /id="central-runtime-navigation"/);
  for(const business of ['forward','auxiliary','central']){
    assert.match(render(business), /id="central-runtime-navigation"[^>]*><div id="realtime-navigation-group" role="group" aria-labelledby="ops-tab-realtime"><div id="realtime-navigation-tab-slot"><\/div><div id="forward-runtime-navigation"/);
  }
});

test('central child navigation is not offered when runtime workspace is unavailable', () => {
  const markup = renderToStaticMarkup(React.createElement(WorkspaceNavigation,{items:[],modules:[],path:'/engineering',business:'central',onNavigate(){}}));
  assert.doesNotMatch(markup, /id="central-runtime-navigation"/);
});

test('central runtime views follow granted modules and preserve navigation order', async () => {
  const {centralRuntimeViews} = await import('../features/project/central-runtime-navigation.mjs');
  const ids = modules => centralRuntimeViews(new Set(modules)).map(view => typeof view === 'string' ? view : view.id);
  assert.deepEqual(ids(['screens','monitoring','history','alarms','control','equipment']), ['realtime','screen','history','reports','alarms','control','equipment']);
  assert.deepEqual(ids(['monitoring','equipment']), ['realtime','reports','equipment']);
  assert.deepEqual(ids([]), []);
});

test('central runtime entry falls back when screens are unavailable', async () => {
  const {centralRuntimeDefault} = await import('../features/project/central-runtime-navigation.mjs');
  assert.equal(centralRuntimeDefault(new Set(['screens','monitoring'])), 'realtime');
  assert.equal(centralRuntimeDefault(new Set(['screens'])), 'screen');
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


test('all businesses use the same direct runtime group', () => {
  const central = render('central');
  assert.match(central, /aria-label="运行监控"/);
  assert.match(central, /<h2>运行监控<\/h2>/);
  assert.doesNotMatch(central, /href="\/ops"/);
  assert.doesNotMatch(render('auxiliary'), /href="\/ops"/);
  assert.match(render('auxiliary'), /<h2>运行监控<\/h2>/);
  assert.doesNotMatch(render('forward'), /href="\/ops"/);
});

test('locked central runtime does not permit bypassing the navigation guard', () => {
  const markup = renderToStaticMarkup(React.createElement(WorkspaceNavigation,{items,modules:[],path:'/engineering',business:'central',locked:true,onNavigate(){}}));
  assert.match(markup, /id="central-runtime-navigation" inert=""/);
});

test('central runtime group is used for ungrouped host navigation without changing workspace selector', () => {
  const plainItems = [{id:'ops',label:'运行监控',path:'/ops'}];
  const markup = renderToStaticMarkup(React.createElement(WorkspaceNavigation,{items:plainItems,modules:[],path:'/engineering',business:'central',onNavigate(){}}));
  assert.match(markup, /<h2>运行监控<\/h2>/);
  const selector = renderToStaticMarkup(React.createElement(WorkspaceNavigation,{id:'workspace-list',items:plainItems,modules:[],path:'/workspaces',business:'central',onNavigate(){}}));
  assert.match(selector, /href="\/ops"/);
});

test('system maintenance uses the same users and diagnostics grouping for every business',()=>{
 for(const business of ['forward','auxiliary','central']){
  const html=renderToStaticMarkup(React.createElement(WorkspaceNavigation,{business,items:[...items,{id:'centralDiagnostics',label:'日志与事件',path:'/diagnostics',group:'maintenance'}],modules:['identity'],path:'/ops',centralCanOpenUsers:true,onNavigate(){}}));
  assert.match(html,/aria-label="系统维护"/);assert.match(html,/id="central-maintenance-users-slot"/);assert.match(html,/日志与事件/);
 }
});
