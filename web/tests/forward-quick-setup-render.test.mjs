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
const result = await build({entryPoints: [new URL('../forward/src/features/management/Iec104Setup.jsx', import.meta.url).pathname], bundle: true, write: false, format: 'esm', platform: 'node', jsx: 'automatic', loader: {'.css': 'empty'}, logLevel: 'silent', plugins: [{name: 'react', setup(builder) {builder.onResolve({filter: /^react(?:\/.*)?$/}, args => ({path: pathToFileURL(require.resolve(args.path)).href, external: true}));}}]});
const dir = await mkdtemp(join(tmpdir(), 'forward-quick-'));
let Iec104Setup;
try {const file = join(dir, 'setup.mjs'); await writeFile(file, result.outputFiles[0].text); ({Iec104Setup} = await import(pathToFileURL(file)));} finally {await rm(dir, {recursive: true, force: true});}

test('快捷生成明确接收端与点表映射，并保护现有编辑区', () => {
  const html = renderToStaticMarkup(React.createElement(Iec104Setup));
  assert.doesNotMatch(html, /<h2/);
  assert.match(html, /接收端 IP 地址/);
  assert.match(html, /UDP 接收端口/);
  assert.match(html, /报文站号/);
  assert.match(html, /id,name,type,inputIoa,monitorIndex/);
  assert.match(html, /异常质量或无法表达的值不会发送/);
  assert.match(html, /替换当前工程编辑区/);
  assert.match(html, /生成配置/);
  assert.match(html, /高级通信参数与点表说明/);
  assert.match(html, /生成后还需保存、校验并应用/);
  assert.match(html, /type="file"/);
});
