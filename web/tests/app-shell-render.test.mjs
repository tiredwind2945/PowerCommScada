import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp, writeFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, basename} from 'node:path';
import {pathToFileURL} from 'node:url';
const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: [new URL('../app/AppShell.jsx', import.meta.url).pathname, new URL('../features/common/AcquisitionWorkbench.jsx', import.meta.url).pathname, new URL('../hosts/forward/ForwardWorkspace.jsx', import.meta.url).pathname], bundle: true, write: false, outdir: 'unused-app-shell', format: 'esm', platform: 'node', loader: {'.css': 'empty'}, logLevel: 'silent',
  plugins: [{name: 'shared-react', setup(builder) {builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));}}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-app-shell-')); let LoginForm, PasswordForm, AcquisitionWorkbench, ForwardWorkspace;
try {
  for (const file of compiled.outputFiles) await writeFile(join(temporary, basename(file.path).replace(/\.js$/, '.mjs')), file.text);
  ({LoginForm, PasswordForm} = await import(pathToFileURL(join(temporary, 'AppShell.mjs')).href));
  ({AcquisitionWorkbench} = await import(pathToFileURL(join(temporary, 'AcquisitionWorkbench.mjs')).href));
  ({default: ForwardWorkspace} = await import(pathToFileURL(join(temporary, 'ForwardWorkspace.mjs')).href));
} finally {await rm(temporary, {recursive: true, force: true});}
const render = (Component, props) => renderToStaticMarkup(React.createElement(Component, props));

test('one common login form keeps credentials in inputs and exposes no demo or node-address switch', () => {
  const forward = render(LoginForm, {bearer: true, busy: false, onSubmit() {}});
  assert.match(forward, /管理令牌/); assert.match(forward, /仅保留在本页内存/); assert.match(forward, /type="password"/); assert.match(forward, /autoComplete="off"/);
  assert.doesNotMatch(forward, /演示|节点地址|name="username"|localStorage|sessionStorage/);
  const scada = render(LoginForm, {busy: false, onSubmit() {}});
  assert.match(scada, /id="username"/); assert.match(scada, /id="login-button"/); assert.doesNotMatch(scada, /管理令牌|name="token"/);
});

test('mandatory password change has no route around it and keeps existing form selectors', () => {
  const markup = render(PasswordForm, {session: {minimumPasswordCharacters: 15, user: {passwordChangeRequired: true}}, busy: false, onSubmit() {}});
  assert.match(markup, /id="current-password"/); assert.match(markup, /id="new-password"/); assert.match(markup, /id="confirm-password"/); assert.match(markup, /id="save-password-button"/);
  assert.doesNotMatch(markup, /id="back-from-password"/);
});

test('common acquisition workbench renders host-specific draft stage and navigation without inventing activation', () => {
  const props = {title: '采集配置', views: [{id: 'channels', label: '通道配置'}, {id: 'points', label: '点表配置', disabled: true}], activeView: 'channels', contextSummary: '本地 Forward · 草稿 9007199254740993', editResult: {stage: 'buffered', revision: '9007199254740993', message: '已写入编辑区，尚未保存或应用。'}, children: React.createElement('input', {id: 'actual-channel-form'})};
  const buffered = render(AcquisitionWorkbench, props);
  assert.match(buffered, /aria-label="采集配置视图"/); assert.match(buffered, /aria-pressed="true"/); assert.match(buffered, /disabled=""[^>]*>点表配置/);
  assert.match(buffered, /data-configuration-stage="buffered"/); assert.match(buffered, /尚未保存或应用/); assert.match(buffered, /id="actual-channel-form"/);
  const persisted = render(AcquisitionWorkbench, {...props, contextSummary: '中心工程 · 草稿 revision-2', editResult: {stage: 'draftPersisted', revision: 'revision-2', message: '草稿已保存，尚未发布或应用。'}});
  assert.match(persisted, /data-configuration-stage="draftPersisted"/); assert.match(persisted, /尚未发布或应用/); assert.doesNotMatch(persisted, /已生效|发布成功|应用成功/);
});

test('Forward deep route cannot mount an unadvertised configuration module', () => {
  const markup = render(ForwardWorkspace, {session: {token: 'memory'}, context: {modules: ['acquisition']}, path: '/configuration', onNavigate() {}});
  assert.match(markup, /当前模块不可用/); assert.doesNotMatch(markup, /工程 JSON|保存草稿|校验草稿|应用草稿/);
});
