import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createElement, createScene, validateScene, sceneNavigationItems, duplicateElements,
  groupElements, ungroupElements, deleteElements} from '../features/screens/model.mjs';
import {surfaceGradient, surfaceGradientCss} from '../features/screens/surface-fill.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/SceneNavigation.jsx', import.meta.url).pathname,
  new URL('../features/screens/SceneSvg.jsx', import.meta.url).pathname],
bundle: true, write: false, outdir: 'navigation-test', format: 'esm', platform: 'node', logLevel: 'silent',
plugins: [{name: 'shared-react', setup(builder) {
  builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
}}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-screen-navigation-'));
let SceneNavigation, SceneSvg, ElementGraphic;
try {
  for (const output of compiled.outputFiles) await writeFile(join(temporary, `${basename(output.path, '.js')}.mjs`), output.text);
  ({SceneNavigation} = await import(pathToFileURL(join(temporary, 'SceneNavigation.mjs')).href));
  ({SceneSvg, ElementGraphic} = await import(pathToFileURL(join(temporary, 'SceneSvg.mjs')).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const make = (targets = [['home', '全站总览'], ['monitor', '环境监测']]) => {
  const scene = createScene('project-1', 'home', '导航画面');
  scene.navigation = {placement: 'bottom', groupId: 'navigation-fixture'};
  scene.elements = targets.flatMap(([linkScreenId, text], index) => [
    {...createElement('rectangle', 20 + index * 30, 500), groupId: scene.navigation.groupId, linkScreenId},
    {...createElement('text', 20 + index * 30, 510), groupId: scene.navigation.groupId, linkScreenId, text},
  ]);
  scene.elements.push({...createElement('text', 30, 100), text: '保留的设备标签', groupId: 'ordinary-group'});
  return scene;
};
const binding = {nodeId: 'node-1', pointId: 'point-1', property: 'state', unit: '', decimals: 0, states: []};

test('optional explicit navigation matches the contract and survives JSON import and independent cloning', async () => {
  const schema = JSON.parse(await readFile(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url), 'utf8'));
  assert.equal(schema.required.includes('navigation'), false);
  assert.equal(schema.properties.navigation.properties.placement.const, 'bottom');
  const scene = make(), imported = JSON.parse(JSON.stringify(scene)), copied = structuredClone(imported);
  assert.deepEqual(validateScene(imported), []);
  assert.deepEqual(validateScene(copied), []);
  assert.deepEqual(sceneNavigationItems(imported), [{screenId: 'home', label: '全站总览'}, {screenId: 'monitor', label: '环境监测'}]);
  copied.elements[1].text = '自定义总览';
  assert.equal(sceneNavigationItems(copied)[0].label, '自定义总览');
  assert.equal(sceneNavigationItems(imported)[0].label, '全站总览');
  assert.deepEqual(validateScene(copied), []);
  delete imported.navigation;
  imported.elements[0].binding = binding;
  assert.deepEqual(validateScene(imported), [], 'legacy graphic groups keep ordinary binding semantics');
  assert.deepEqual(sceneNavigationItems(imported), [], 'geometry and group IDs alone do not assign navigation semantics');
});

test('navigation validation rejects unknown declarations and groups that are not pure labeled screen links', () => {
  const changes = [
    ['null declaration', scene => {scene.navigation = null;}],
    ['unknown placement', scene => {scene.navigation.placement = 'top';}],
    ['unknown field', scene => {scene.navigation.targets = ['home'];}],
    ['invalid group ID', scene => {scene.navigation.groupId = 'illegal/group';}],
    ['missing group', scene => {scene.navigation.groupId = 'absent';}],
    ['member without a target', scene => {delete scene.elements[0].linkScreenId;}],
    ['member with an invalid target', scene => {scene.elements[0].linkScreenId = 'outside/path';}],
    ['bound member', scene => {scene.elements[0].binding = binding;}],
    ['status-bound member', scene => {scene.elements[0].statusBindings = {communication: binding};}],
    ['binding-slot member', scene => {scene.elements[0].bindingSlot = {key: 'slot', label: '槽', property: 'state', unit: '', decimals: 0};}],
    ['non-navigation kind', scene => {scene.elements[0].kind = 'indicator';}],
    ['blank label', scene => {scene.elements[1].text = '  ';}],
    ['oversized label', scene => {scene.elements[1].text = '字'.repeat(65);}],
    ['target without a label', scene => {scene.elements.splice(1, 1);}],
    ['two labels for one target', scene => {scene.elements.push({...createElement('text'),
      groupId: scene.navigation.groupId, linkScreenId: 'home', text: '重复标签'});}],
  ];
  for (const [label, change] of changes) {
    const scene = make(); change(scene);
    assert.ok(validateScene(scene).length > 0, label);
    assert.deepEqual(sceneNavigationItems(scene), [], label);
  }
  assert.deepEqual(validateScene(make(Array.from({length: 32}, (_, index) => [`screen-${index}`, `画面 ${index}`]))), []);
  const oversized = make(Array.from({length: 33}, (_, index) => [`screen-${index}`, `画面 ${index}`]));
  assert.ok(validateScene(oversized).length > 0);
  assert.deepEqual(sceneNavigationItems(oversized), []);
});

test('editing navigation groups keeps declarations valid and copies do not replace the designated group', () => {
  const scene = make(), selected = [scene.elements[0].id], expected = sceneNavigationItems(scene);
  const copied = duplicateElements(scene, selected);
  assert.deepEqual(validateScene(copied), []);
  assert.deepEqual(copied.navigation, scene.navigation);
  assert.deepEqual(sceneNavigationItems(copied), expected);
  assert.ok(copied.elements.slice(scene.elements.length).every(element => element.groupId !== scene.navigation.groupId));
  const regrouped = groupElements(scene, selected);
  assert.notEqual(regrouped.navigation.groupId, scene.navigation.groupId);
  assert.deepEqual(sceneNavigationItems(regrouped), expected);
  assert.deepEqual(validateScene(regrouped), []);
  for (const result of [ungroupElements(scene, selected), deleteElements(scene, selected),
    groupElements(scene, [scene.elements[0].id, scene.elements.at(-1).id])]) {
    assert.equal(Object.hasOwn(result, 'navigation'), false, 'removed or mixed groups cannot leave a stale declaration');
    assert.deepEqual(validateScene(result), []);
  }
  assert.deepEqual(sceneNavigationItems(scene), expected, 'editing results do not mutate the original scene');
});

test('the persistent component renders pure screen buttons, a single current page and disabled semantics', () => {
  const scene = make();
  const markup = renderToStaticMarkup(React.createElement(SceneNavigation, {scene, onNavigate() {}}));
  assert.match(markup, /<nav\b[^>]*aria-label="画面导航"/);
  const buttons = [...markup.matchAll(/<button\b[^>]*>/g)].map(match => match[0]);
  assert.equal(buttons.length, 2);
  assert.ok(buttons.every(button => button.includes('type="button"')));
  assert.equal(buttons.filter(button => button.includes('aria-current="page"')).length, 1);
  assert.match(markup, />全站总览<\/button>/);
  assert.match(markup, />环境监测<\/button>/);
  assert.doesNotMatch(markup, /href=|<a\b|<form\b|pointId|commandId|https?:/);
  const disabled = renderToStaticMarkup(React.createElement(SceneNavigation, {scene, disabled: true, onNavigate() {}}));
  assert.equal([...disabled.matchAll(/<button\b[^>]*disabled=""/g)].length, 2);
  const legacy = structuredClone(scene); delete legacy.navigation;
  assert.equal(renderToStaticMarkup(React.createElement(SceneNavigation, {scene: legacy})), '');
  const invalid = structuredClone(scene); invalid.elements[0].binding = binding;
  assert.equal(renderToStaticMarkup(React.createElement(SceneNavigation, {scene: invalid})), '');
});

test('navigation callbacks send only a target ID and do not reload the current page or dispatch while disabled', () => {
  const scene = make(), calls = [];
  const buttons = SceneNavigation({scene, onNavigate: (...args) => calls.push(args)}).props.children;
  buttons[0].props.onClick();
  assert.deepEqual(calls, []);
  buttons[1].props.onClick();
  assert.deepEqual(calls, [['monitor']]);
  const disabled = SceneNavigation({scene, disabled: true, onNavigate: (...args) => calls.push(args)}).props.children;
  disabled.forEach(button => button.props.onClick());
  assert.deepEqual(calls, [['monitor']]);
});

test('persistent navigation follows each declared button and scene colors for dark and light scenes', () => {
  for (const palette of [
    {background: '#07172d', fill: '#102c4b', border: '#254d75', ink: '#adc5dc',
      activeFill: '#145b91', activeBorder: '#44c9ea', activeInk: '#edfaff'},
    {background: '#f3f6fa', fill: '#ffffff', border: '#dbe3ed', ink: '#0f172a',
      activeFill: '#e8effc', activeBorder: '#93b4ed', activeInk: '#1d4ed8'},
  ]) {
    const scene = make([['arbitrary-a', '自定义首页'], ['arbitrary-b', '自定义分图']]);
    scene.screenId = 'arbitrary-a'; scene.name = '与模板命名无关'; scene.background = palette.background;
    for (const element of scene.elements.filter(item => item.groupId === scene.navigation.groupId)) {
      const current = element.linkScreenId === scene.screenId;
      if (element.kind === 'rectangle') {
        element.fill = current ? palette.activeFill : palette.fill;
        element.stroke = current ? palette.activeBorder : palette.border;
      } else element.stroke = current ? palette.activeInk : palette.ink;
    }
    assert.deepEqual(validateScene(scene), []);
    const calls = [], tree = SceneNavigation({scene, onNavigate: target => calls.push(target)});
    assert.equal(tree.props.style['--sc-navigation-background'], palette.background);
    assert.equal(tree.props.style['--sc-navigation-border'], palette.border);
    assert.equal(tree.props.style['--sc-navigation-focus'], palette.activeBorder);
    const [current, other] = tree.props.children;
    assert.deepEqual(current.props.style, {'--sc-navigation-button-background': palette.activeFill,
      '--sc-navigation-button-border': palette.activeBorder, '--sc-navigation-button-color': palette.activeInk});
    assert.deepEqual(other.props.style, {'--sc-navigation-button-background': palette.fill,
      '--sc-navigation-button-border': palette.border, '--sc-navigation-button-color': palette.ink});
    assert.equal(current.props['aria-current'], 'page');
    current.props.onClick(); other.props.onClick();
    assert.deepEqual(calls, ['arbitrary-b']);
    const markup = renderToStaticMarkup(React.createElement(SceneNavigation, {scene, disabled: true}));
    for (const value of Object.values(palette)) assert.ok(markup.includes(value), `missing declared color ${value}`);
    assert.equal([...markup.matchAll(/<button\b[^>]*disabled=""/g)].length, 2);
  }
});

test('navigation text-only groups retain light fallbacks and none paint remains transparent', () => {
  const scene = make();
  scene.elements = scene.elements.filter(element => element.kind !== 'rectangle');
  const fallback = SceneNavigation({scene}).props.children;
  assert.equal(fallback[0].props.style['--sc-navigation-button-background'], '#e8effc');
  assert.equal(fallback[1].props.style['--sc-navigation-button-background'], '#ffffff');
  const painted = make();
  painted.elements[0].fill = 'none'; painted.elements[0].stroke = 'none';
  const transparent = SceneNavigation({scene: painted});
  assert.equal(transparent.props.children[0].props.style['--sc-navigation-button-background'], 'transparent');
  assert.equal(transparent.props.children[0].props.style['--sc-navigation-button-border'], 'transparent');
  assert.equal(transparent.props.style['--sc-navigation-focus'], '#2563eb', 'transparent borders retain a visible focus outline');
});

test('runtime SVG suppression hides only the declared navigation group and editing keeps it visible', () => {
  const scene = make(), group = scene.elements.filter(element => element.groupId === scene.navigation.groupId);
  const render = (value, hideNavigation) => renderToStaticMarkup(React.createElement(SceneSvg, {scene: value, hideNavigation}));
  const editing = render(scene, false), runtime = render(scene, true);
  for (const element of group) {
    assert.ok(editing.includes(`data-element-id="${element.id}"`));
    assert.equal(runtime.includes(`data-element-id="${element.id}"`), false);
  }
  assert.ok(runtime.includes(`data-element-id="${scene.elements.at(-1).id}"`), 'ordinary equipment graphics remain visible');
  const legacy = structuredClone(scene); delete legacy.navigation;
  const unmarked = render(legacy, true);
  assert.ok(group.every(element => unmarked.includes(`data-element-id="${element.id}"`)), 'unmarked legacy groups stay in the canvas');
});

const gradient = {direction: 'vertical', from: '#16457b', to: '#0b1630'};
const renderElement = (element, reading) => renderToStaticMarkup(React.createElement('svg', null,
  React.createElement(ElementGraphic, {element, reading})));

test('all four supported shapes render local bounded gradient definitions and paint references', () => {
  for (const kind of ['rectangle', 'roundRectangle', 'polygon', 'ellipse']) {
    const element = {...createElement(kind), id: `surface-${kind}`, fillGradient: gradient};
    const markup = renderElement(element);
    assert.match(markup, /<linearGradient\b[^>]*x1="0%"[^>]*y1="0%"[^>]*x2="0%"[^>]*y2="100%"/, kind);
    assert.match(markup, /<stop offset="0%" stop-color="#16457b"/, kind);
    assert.match(markup, /<stop offset="100%" stop-color="#0b1630"/, kind);
    const id = markup.match(/<linearGradient id="([^"]+)"/)[1];
    assert.ok(markup.includes(`fill="url(#${id})"`), `${kind}: the actual shape uses its local definition`);
  }
  for (const [direction, coordinates, css] of [['horizontal', ['100%', '0%'], '90deg'], ['diagonal', ['100%', '100%'], '135deg']]) {
    const element = {...createElement('rectangle'), fillGradient: {...gradient, direction}};
    const paint = surfaceGradient(element);
    assert.deepEqual([paint.x2, paint.y2], coordinates);
    assert.equal(surfaceGradientCss(element), `linear-gradient(${css}, #16457b, #0b1630)`);
  }
});

test('state and quality colors retain priority and transparent shapes never become gradient surfaces', () => {
  const configured = {...binding, states: [{value: 'true', color: '#d62641', label: '触发'}]};
  const reading = {confirmed: true, state: {availability: 'current', point: {value: {kind: 'singlePoint', value: true},
    quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false},
    sourceTime: {seconds: '1', nanos: 0}, receivedTime: {seconds: '2', nanos: 0}}}};
  for (const kind of ['rectangle', 'roundRectangle', 'polygon', 'ellipse']) {
    const element = {...createElement(kind), fillGradient: gradient, binding: configured};
    const live = renderElement(element, reading);
    assert.doesNotMatch(live, /linearGradient|fill="url\(/, kind);
    assert.match(live, /fill="#d62641"/, `${kind}: mapped live state supplies the shape fill`);
    const bad = {...reading, state: {...reading.state, point: {...reading.state.point,
      quality: {...reading.state.point.quality, validity: 'bad'}}}};
    assert.match(renderElement(element, bad), /fill="#64748b"/, `${kind}: bad quality retains the unknown color`);
    for (const shape of [element, {...element, binding: undefined}]) {
      const transparent = renderElement({...shape, fill: 'none'}, reading);
      assert.doesNotMatch(transparent, /linearGradient|fill="url\(/, kind);
      assert.match(transparent, /fill="none"/, kind);
    }
  }
});

test('surface paint ignores unsupported kinds, invalid fields and external paint URLs', () => {
  const rectangle = createElement('rectangle');
  const invalid = [null, [], 'url(https://example.test/surface.svg)', {...gradient, direction: 'radial'},
    {...gradient, from: 'url(https://example.test/surface.svg)'}, {...gradient, to: 'none'},
    {...gradient, from: '#123'}, {...gradient, unknown: '#ffffff'}];
  for (const fillGradient of invalid) {
    const element = {...rectangle, fillGradient};
    assert.equal(surfaceGradient(element), null);
    assert.equal(surfaceGradientCss(element), null);
    const markup = renderElement(element);
    assert.doesNotMatch(markup, /linearGradient|example\.test|fill="url\(/);
  }
  for (const kind of ['text', 'breaker', 'isoPowerTransformer'])
    assert.equal(surfaceGradient({...createElement(kind), fillGradient: gradient}), null, kind);
});

test('two simultaneous scene instances isolate every surface paint ID even with identical element IDs', () => {
  const scene = {...createScene('project-1', 'surface', '渐变画面'), elements:
    ['rectangle', 'roundRectangle', 'polygon', 'ellipse'].map(kind => ({...createElement(kind), id: kind, fillGradient: gradient}))};
  const markup = renderToStaticMarkup(React.createElement(React.Fragment, null,
    React.createElement(SceneSvg, {scene}), React.createElement(SceneSvg, {scene})));
  const definitions = [...markup.matchAll(/<linearGradient id="([^"]+)"/g)].map(match => match[1]);
  const references = [...markup.matchAll(/fill="url\(#([^)]+)\)"/g)].map(match => match[1]);
  assert.equal(definitions.length, 8);
  assert.equal(new Set(definitions).size, 8, 'same saved IDs are scoped to each mounted scene');
  assert.deepEqual(new Set(references), new Set(definitions));
});

test('persistent navigation preserves declared gradients without changing target-only callbacks or disabled behavior', () => {
  const scene = make(), calls = [];
  scene.elements[0].fillGradient = gradient;
  scene.elements[2].fillGradient = {...gradient, direction: 'horizontal', from: '#225587'};
  assert.deepEqual(validateScene(scene), []);
  const tree = SceneNavigation({scene, onNavigate: (...args) => calls.push(args)}), [current, other] = tree.props.children;
  assert.equal(current.props.style['--sc-navigation-button-background'], 'linear-gradient(180deg, #16457b, #0b1630)');
  assert.equal(other.props.style['--sc-navigation-button-background'], 'linear-gradient(90deg, #225587, #0b1630)');
  current.props.onClick(); other.props.onClick();
  assert.deepEqual(calls, [['monitor']]);
  SceneNavigation({scene, disabled: true, onNavigate: (...args) => calls.push(args)}).props.children.forEach(button => button.props.onClick());
  assert.deepEqual(calls, [['monitor']]);
  scene.elements[0].fill = 'none';
  scene.elements[2].fillGradient = {...gradient, to: 'url(https://example.test/paint.svg)'};
  const fallback = SceneNavigation({scene});
  assert.equal(fallback.props.children[0].props.style['--sc-navigation-button-background'], 'transparent');
  assert.equal(fallback.props.children[1].props.style['--sc-navigation-button-background'], scene.elements[2].fill);
});
