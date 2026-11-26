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
import {publishedFixture} from './fixtures/published-configuration.mjs';
import {validatePublishedConfiguration} from '../features/project/published-client.mjs';
const require = createRequire(import.meta.url), temporary = await mkdtemp(join(tmpdir(), 'powercomm-published-render-'));
let PublishedConfiguration, PublishedConfigurationContent;
try {
  const compiled = await build({entryPoints: [new URL('../workspaces/engineering/PublishedConfiguration.jsx', import.meta.url).pathname], bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty', '.svg': 'dataurl'}, plugins: [{name: 'shared-react', setup(builder) {builder.onResolve({filter: /^react(?:-dom)?(?:\/.*)?$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true}));}}]});
  const file = join(temporary, 'published.mjs');await writeFile(file, compiled.outputFiles[0].text);({PublishedConfiguration, PublishedConfigurationContent} = await import(pathToFileURL(file).href));
} finally {await rm(temporary, {recursive: true, force: true});}
const render = section => renderToStaticMarkup(React.createElement(PublishedConfigurationContent, {data: validatePublishedConfiguration(publishedFixture(), 'project-1', 'published-1'), section}));
test('published overview offers browsing without initialization, upload, saving or control actions', () => {
  const html = render('overview');assert.match(html, /查看采集配置与点表/);assert.match(html, /查看站点与设备/);assert.match(html, /不代表设备在线/);
  assert.match(html,/点位名称识别/);assert.match(html,/筛选点名识别结果/);assert.match(html,/已发布逻辑点/);assert.match(html,/aria-label="点位名称识别说明"/);
  assert.doesNotMatch(html, /type="file"|type="submit"|保存|确认发布|开始配置当前工程/);
});
test('read-only acquisition shows stored connection and input addresses without write affordances', () => {
  const html = render('acquisition');assert.match(html, /192\.0\.2\.10/);assert.match(html, /readonly/i);assert.match(html, /IOA 10/);assert.match(html, /门磁/);
  assert.doesNotMatch(html, /添加设备|删除|保存|编辑连接参数|当前有效/);
});
test('read-only equipment uses the same stable point and slot without a second binding editor', () => {
  const html = render('equipment');assert.match(html, /门开启/);assert.match(html, /point-1/);assert.match(html, /已发布设备点位绑定/);
  assert.doesNotMatch(html, /绑定逻辑点<select|保存|移除槽|解除绑定|当前有效/);
});
test('central published configuration opens equipment without auxiliary-only labels', () => {
  const data = validatePublishedConfiguration(publishedFixture(), 'project-1', 'published-1');
  const overview = renderToStaticMarkup(React.createElement(PublishedConfigurationContent, {data, business: 'central'}));
  assert.match(overview, /查看站点与设备/);assert.doesNotMatch(overview, /辅控模块/);
  const auxiliary = renderToStaticMarkup(React.createElement(PublishedConfigurationContent, {data, business: 'auxiliary'}));
  assert.match(auxiliary, /辅控模块/);
  const page = renderToStaticMarkup(React.createElement(PublishedConfiguration, {context: {visible: true, section: 'equipment', business: 'central', project: {projectId: 'project-1', activeRevisionId: 'published-1'}}}));
  assert.match(page, /<h1>站点与设备<\/h1>/);
});
