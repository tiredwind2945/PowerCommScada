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
import {defaultStatusBinding, updateStatusBinding} from '../features/screens/equipment-status.mjs';
import {defaultEquipmentStatusRoleKeys, equipmentStatusRoleChoices, statusRoleMeaningKeys} from '../features/screens/equipment-status-roles.mjs';
import {stationSymbols} from '../features/screens/station/catalog.mjs';
import {statusRoleKeys} from '../features/screens/state-config.mjs';

const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../features/screens/StatusBindingPanel.jsx', import.meta.url).pathname],
  bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {
    builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));
  }}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-status-panel-'));
let StatusBindingPanel;
try {
  const path = join(temporary, 'StatusBindingPanel.mjs');
  await writeFile(path, compiled.outputFiles[0].text);
  ({StatusBindingPanel} = await import(pathToFileURL(path).href));
} finally {await rm(temporary, {recursive: true, force: true});}

const point = {pointId: 'fire-alarm', name: '主控室火灾告警', unit: ''};
const binding = role => defaultStatusBinding(role, point, 'node-1');
const render = (element, fields = {}) => renderToStaticMarkup(React.createElement(StatusBindingPanel,
  {element, options: [{point, nodeId: 'node-1'}], editable: true, pointsLoaded: true,
    onLoadPoints() {}, onChange() {}, ...fields}));
const keys = roles => roles.map(role => role.key);

test('fire and environmental sensors suggest monitoring flags without electrical position or energy roles', () => {
  for (const symbol of stationSymbols.filter(symbol => ['fire', 'environment', 'security'].includes(symbol.category))) {
    assert.deepEqual(defaultEquipmentStatusRoleKeys(symbol.kind), ['alarm', 'maintenance', 'blocked'], symbol.kind);
    const rows = keys(equipmentStatusRoleChoices(createElement(symbol.kind)).visible);
    assert.ok(!rows.includes('racking') && !rows.includes('storedEnergy') && !rows.includes('earthing'), symbol.kind);
  }
  const markup = render(createElement('scSmokeDetector'));
  assert.match(markup, /<summary>告警标志/);
  assert.doesNotMatch(markup, /<summary>手车位置|<summary>储能状态|<summary>接地状态/);
  assert.match(markup, /aria-label="添加设备状态"/);
});

test('withdrawable switchgear keeps position, contact auxiliaries and operating flags in its defaults', () => {
  for (const kind of ['isoSwitchgear', 'scWithdrawableBreaker', 'drawiconTruckSwitch']) {
    assert.deepEqual(keys(equipmentStatusRoleChoices(createElement(kind)).visible), statusRoleKeys, kind);
    assert.deepEqual(equipmentStatusRoleChoices(createElement(kind)).available, [], kind);
  }
  const isolator = keys(equipmentStatusRoleChoices(createElement('isoDisconnector')).visible);
  assert.deepEqual(isolator, ['local', 'blocked', 'maintenance', 'alarm']);
  assert.ok(!defaultEquipmentStatusRoleKeys('isoCircuitBreaker').includes('racking'));
});

test('legacy configured roles remain visible and untouched even on unrelated sensor kinds', () => {
  const element = {...createElement('scSmokeDetector'), statusBindings: {racking: binding('racking'), earthing: binding('earthing')}};
  const before = structuredClone(element);
  const roles = equipmentStatusRoleChoices(element);
  assert.deepEqual(keys(roles.visible), ['alarm', 'maintenance', 'blocked', 'racking', 'earthing']);
  assert.ok(!keys(roles.available).includes('racking'));
  const markup = render(element);
  assert.match(markup, /<summary>手车位置/);
  assert.match(markup, /<summary>接地状态/);
  assert.deepEqual(element, before);
  const original = {...createScene('p', 's', '状态'), elements: [element]};
  assert.deepEqual(validateScene(original), []);
  const cleared = updateStatusBinding(original, element.id, 'racking', null);
  assert.ok(!keys(equipmentStatusRoleChoices(cleared.elements[0]).visible).includes('racking'));
  assert.ok(keys(equipmentStatusRoleChoices(cleared.elements[0]).available).includes('racking'));
  assert.deepEqual(original.elements[0], before);
});

test('additional role choices are bounded, deduplicated and do not write unconfigured roles into a scene', () => {
  const element = createElement('scSmokeDetector'), before = structuredClone(element);
  const roles = equipmentStatusRoleChoices(element, ['racking', 'racking', 'unknown', 'trip']);
  assert.deepEqual(keys(roles.visible), ['alarm', 'maintenance', 'blocked', 'racking', 'trip']);
  assert.deepEqual(keys(roles.available), ['earthing', 'storedEnergy', 'local']);
  assert.deepEqual(element, before);
  assert.deepEqual(defaultEquipmentStatusRoleKeys('rectangle'), []);
  assert.deepEqual(keys(equipmentStatusRoleChoices(createElement('rectangle')).available), statusRoleKeys);
});

test('status summaries show authorized directory names and preserve unloaded current binding references', () => {
  const element = {...createElement('scSmokeDetector'), statusBindings: {alarm: binding('alarm')}};
  const markup = render(element);
  assert.match(markup, /<summary>告警标志<span title="fire-alarm · node-1">主控室火灾告警<\/span>/);
  const unloaded = render(element, {options: [], pointsLoaded: false});
  assert.match(unloaded, /fire-alarm · node-1（当前绑定）/);
  assert.match(unloaded, /先读取授权点目录，再选择状态点/);
  assert.equal(element.statusBindings.alarm.pointId, 'fire-alarm');
});

test('directory loading blocks only point choices while existing mappings remain editable', () => {
  const element = {...createElement('scSmokeDetector'), statusBindings: {alarm: binding('alarm')}};
  const markup = render(element, {pointsBusy: true, pointError: '目录暂时不可用'});
  assert.match(markup, /<button[^>]*disabled=""[^>]*>查询中…<\/button>/);
  assert.match(markup, /<select aria-label="告警标志绑定点" disabled=""/);
  assert.match(markup, /<input aria-label="告警标志文字 1"[^>]*value="告警置位"/);
  const mappingInput = markup.match(/<input aria-label="告警标志文字 1"[^>]*>/)?.[0];
  assert.doesNotMatch(mappingInput, /disabled/);
  assert.match(markup, /role="alert">目录暂时不可用/);
  assert.doesNotMatch(markup.match(/<select aria-label="添加设备状态"[^>]*>/)?.[0], /disabled/);
});

test('each role offers meanings the runtime can resolve while preserving legacy configured meanings', () => {
  for (const role of statusRoleKeys) {
    const allowed = statusRoleMeaningKeys(role);
    for (const state of binding(role).states) assert.ok(allowed.includes(state.meaning), `${role}: ${state.meaning}`);
  }
  assert.deepEqual(statusRoleMeaningKeys('racking'), ['rackedIn', 'test', 'rackedOut']);
  assert.deepEqual(statusRoleMeaningKeys('earthing'), ['earthed', 'open']);
  const element = {...createElement('scSmokeDetector'), statusBindings: {alarm: {
    ...binding('alarm'), states: [{value: '1', label: '保留已有枚举配置', color: '#64748b', meaning: 'closed'}],
  }}};
  const markup = render(element);
  const meanings = markup.match(/<select aria-label="告警标志显示语义 1"[^>]*>(.*?)<\/select>/)?.[1];
  assert.match(meanings, /value="closed" selected="">闭合（当前配置）/);
  assert.match(meanings, /value="active"/);
  assert.doesNotMatch(meanings, /value="rackedIn"/);
  assert.equal(element.statusBindings.alarm.states[0].meaning, 'closed');
});
