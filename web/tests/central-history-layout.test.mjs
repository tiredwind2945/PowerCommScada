import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
const require=createRequire(import.meta.url);
const out=await build({entryPoints:[new URL('../features/data/DataBrowser.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'central-history-'));let DataBrowser,HistoryPanel;
try {const file=join(dir,'component.mjs');await writeFile(file,out.outputFiles[0].text);({DataBrowser,HistoryPanel}=await import(pathToFileURL(file)));} finally {await rm(dir,{recursive:true,force:true});}
const point={pointId:'point-a',name:'测试点',historyRecording:'realtime',historySources:['realtime'],canReadHistory:true};
test('集控历史入口先呈现授权点位选择',()=>{
  const previous=globalThis.document;globalThis.document={hidden:false};
  try {const html=renderToStaticMarkup(React.createElement(DataBrowser,{context:{mode:'history',business:'central',visible:true,projectId:'p'}}));assert.match(html,/选择历史点位/);assert.match(html,/查询条件/);assert.match(html,/选择点位和时间后查询/);assert.match(html,/查询结果/);}
  finally {globalThis.document=previous;}
});
test('页面内历史查询保留来源、时间及真实查询，其他业务保持侧栏',()=>{
  const props={projectId:'p',points:[point],onClose(){},onAccessLost(){}};
  const inline=renderToStaticMarkup(React.createElement(HistoryPanel,{...props,inline:true}));
  assert.match(inline,/pc-data-history--inline/);assert.match(inline,/role="region"/);assert.match(inline,/更换点位/);assert.match(inline,/历史记录来源/);assert.match(inline,/历史起始时间/);assert.match(inline,/历史结束时间/);assert.match(inline,/查询历史/);
  const drawer=renderToStaticMarkup(React.createElement(HistoryPanel,props));assert.match(drawer,/role="dialog"/);assert.match(drawer,/关闭历史侧栏/);assert.doesNotMatch(drawer,/pc-data-history--inline/);
});
