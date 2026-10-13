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
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {createScreenTemplatePack} from '../features/screens/screen-templates.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {sceneCanvasHeight} from '../features/screens/scene-viewport.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty'},
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-scene-viewport-'));
let SceneSvg;
try {
  const path = join(temporary, 'SceneSvg.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({SceneSvg} = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const binding = {nodeId: 'node-1', pointId: 'point-1', property: 'state', unit: '', decimals: 0, states: []};
const make = () => {
  const scene = {...createScene('project-1', 'home', '可裁剪画面'), width: 1000, height: 900};
  scene.navigation = {placement: 'bottom', groupId: 'footer'};
  scene.elements = [
    {...createElement('rectangle', 20, 700), width: 120, height: 30, groupId: 'footer', linkScreenId: 'home'},
    {...createElement('text', 30, 705), width: 100, height: 20, groupId: 'footer', linkScreenId: 'home', text: '总览'},
    {...createElement('text', 30, 150), text: '设备标签'},
  ];
  return scene;
};
const navigationTop = scene => Math.min(...scene.elements.filter(e => e.groupId === scene.navigation.groupId).map(e => elementBounds(e).top));
const viewBox = (scene, hideNavigation) => renderToStaticMarkup(React.createElement(SceneSvg, {scene, hideNavigation})).match(/viewBox="([^"]+)"/)[1];

test('new auxiliary templates crop vacant footer reservations only in preview and keep editable scene geometry intact', () => {
  for (const name of ['示例变电站', '长站名'.repeat(24)]) {
    const pack = createScreenTemplatePack('project-1', 'auxiliary', name, 'auxiliary');
    for (const scene of pack.scenes) {
      const before = structuredClone(scene), cropped = sceneCanvasHeight(scene, true);
      assert.ok(cropped < scene.height, scene.screenId);
      assert.ok(cropped >= navigationTop(scene), 'the reservation is removed without cutting content above the footer');
      assert.equal(sceneCanvasHeight(scene, false), scene.height);
      assert.deepEqual(scene, before, 'preview dimensions never alter saved scene configuration');
    }
    const home = pack.scenes[0];
    assert.equal(viewBox(home, true), `0 0 ${home.width} ${sceneCanvasHeight(home, true)}`);
    assert.equal(viewBox(home, false), `0 0 ${home.width} ${home.height}`);
  }
});

test('legacy scenes and older explanatory content below navigation retain the complete canvas', () => {
  const scene = make(), legacy = structuredClone(scene);
  delete legacy.navigation;
  assert.equal(sceneCanvasHeight(legacy, true), legacy.height);
  scene.elements.push({...createElement('text', 20, navigationTop(scene) + 50), text: '旧画面底部说明'});
  assert.equal(sceneCanvasHeight(scene, true), scene.height);
  assert.equal(viewBox(scene, true), `0 0 ${scene.width} ${scene.height}`);
  const invalid = make(); invalid.navigation.groupId = 'missing';
  assert.equal(sceneCanvasHeight(invalid, true), invalid.height);
});

test('only semantically empty borderless full-canvas rectangles are ignored as background paint', () => {
  const background = scene => ({...createElement('rectangle', 0, 0), width: scene.width,
    height: scene.height, fill: '#071747', stroke: 'none', strokeWidth: 0});
  const plain = make(); plain.elements.unshift(background(plain));
  assert.ok(sceneCanvasHeight(plain, true) < plain.height);
  for (const semantic of [{text: '站区分布'}, {linkScreenId: 'monitor'}, {binding},
    {bindingSlot: {key: 'summary', label: '汇总状态', property: 'state', unit: '', decimals: 0}},
    {stroke: '#225587', strokeWidth: 1}, {rotation: 1}]) {
    const scene = make(); scene.elements.unshift({...background(scene), ...semantic});
    assert.deepEqual(validateScene(scene), []);
    assert.equal(sceneCanvasHeight(scene, true), scene.height, JSON.stringify(semantic));
  }
  for (const kind of ['ellipse', 'roundRectangle']) {
    const scene = make(); scene.elements.unshift({...createElement(kind), x: 0, y: 0, width: scene.width, height: scene.height, stroke: 'none', strokeWidth: 0});
    assert.equal(sceneCanvasHeight(scene, true), scene.height, `${kind}: a real full-canvas shape is preserved`);
  }
});

test('bound text and value quality indicators stay inside their bounds while shape captions reserve space', () => {
  for (const kind of ['text', 'value']) {
    const scene = make(); scene.elements.push({...createElement(kind), y: navigationTop(scene) - 30, height: 20, binding});
    assert.ok(sceneCanvasHeight(scene, true) < scene.height, `${kind}: no imaginary external caption enlarges the viewport`);
  }
  const scene = make(); scene.elements.push({...createElement('rectangle'), y: navigationTop(scene) - 30, height: 20, binding});
  assert.equal(sceneCanvasHeight(scene, true), scene.height, 'bound shape has state/quality captions outside its configured box');
});

test('bound measurement widgets reserve their external quality captions in the viewport', () => {
  for (const kind of ['bar', 'gauge', 'trend']) {
    const scene = make(); scene.elements.push({...createElement(kind), y: navigationTop(scene) - 30, height: 20, binding});
    assert.equal(sceneCanvasHeight(scene, true), scene.height, `${kind}: non-current quality captions appear below the configured box`);
  }
});

test('world bounds of rotated visible content and rotated navigation determine safe viewport trimming', () => {
  const scene = make(), shape = {...createElement('rectangle'), y: 620, width: 160, height: 20};
  scene.elements.push(shape);
  assert.ok(sceneCanvasHeight(scene, true) < scene.height);
  shape.rotation = 90;
  assert.ok(elementBounds(shape).bottom > navigationTop(scene), 'rotated corners reach below the footer despite the configured y/height');
  assert.equal(sceneCanvasHeight(scene, true), scene.height);
  const rotatedNavigation = make(); rotatedNavigation.elements[0].rotation = 90;
  rotatedNavigation.elements.push({...createElement('text'), y: 660, height: 10, text: '导航旋转后仍可见的内容'});
  assert.ok(navigationTop(rotatedNavigation) < 660);
  assert.equal(sceneCanvasHeight(rotatedNavigation, true), rotatedNavigation.height, 'navigation starts at its rotated top corner');
});

test('footer trimming retains thick shape and wire strokes without adding paint padding to invisible strokes or text', () => {
  for (const kind of ['rectangle', 'wire']) {
    const scene = make(), top = navigationTop(scene);
    const element = {...createElement(kind), y: kind === 'wire' ? top : top - 20,
      height: 20, stroke: '#225587', strokeWidth: 20,
      ...(kind === 'wire' ? {points: [{x: 0, y: 0}, {x: 120, y: 0}]} : {})};
    scene.elements.push(element);
    const cropped = sceneCanvasHeight(scene, true), paintedBottom = elementBounds(element).bottom + element.strokeWidth / 2;
    assert.ok(cropped > paintedBottom, `${kind}: the visible bottom half of its stroke and padding remain in the viewport`);
    assert.ok(cropped < scene.height, `${kind}: a stroke beside the footer does not prevent vacant reservation trimming`);
    element.stroke = 'none';
    assert.equal(sceneCanvasHeight(scene, true), top + 4, `${kind}: transparent stroke has no visible paint extension`);
  }
  const scene = make(), top = navigationTop(scene);
  scene.elements.push({...createElement('text'), y: top - 20, height: 20, strokeWidth: 20, text: '文本填色'});
  assert.equal(sceneCanvasHeight(scene, true), top + 4, 'text renders with fill rather than a stroked outline');
});
