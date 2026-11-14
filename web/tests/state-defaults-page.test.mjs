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
const require=createRequire(import.meta.url),dir=await mkdtemp(join(tmpdir(),'state-defaults-'));let StateDefaultsPage,defaultStateRules;
try {const output=await build({entryPoints:[new URL('../workspaces/engineering/StateDefaultsPage.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',plugins:[{name:'react',setup(b){b.onResolve({filter:/^react$/},()=>({path:pathToFileURL(require.resolve('react')).href,external:true}));}}]});const file=join(dir,'page.mjs');await writeFile(file,output.outputFiles[0].text);({StateDefaultsPage,defaultStateRules}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
test('预设缺失显示内置值，显式关闭与修改保留',()=>{
 assert.equal(defaultStateRules()[0].falseText,'正常');
 const rules=defaultStateRules({rules:[{category:'fault',enabled:false,falseText:'无故障',trueText:'故障'}]});
 assert.equal(rules[0].enabled,false);assert.equal(rules[0].falseText,'无故障');assert.equal(rules[1].trueText,'告警');
});
test('独立预设页表明草稿边界、默认待核对及未知结果核查',()=>{
 const html=renderToStaticMarkup(React.createElement(StateDefaultsPage,{unknown:true,message:'结果待核验'}));
 assert.match(html,/状态含义预设/);assert.match(html,/待现场核对/);assert.match(html,/已有点不会自动覆盖/);assert.match(html,/核查原保存操作/);assert.match(html,/disabled=""/);
});
test('同级页签内容仅保留两个状态输入和类别启用，不重复大标题或返回入口',()=>{
 const html=renderToStaticMarkup(React.createElement(StateDefaultsPage,{}));
 assert.match(html,/aria-label="状态含义预设"/);assert.match(html,/新点默认值/);
 assert.equal((html.match(/type="checkbox"/g)||[]).length,5);
 assert.equal((html.match(/maxLength="64"/g)||[]).length,10);
 assert.match(html,/使用说明/);assert.match(html,/data-label="原始值 0 显示"/);
 assert.doesNotMatch(html,/<h1|返回工程配置|收起预设/);
});
test('不支持的预设和非法文字保留明确错误与保存门禁',()=>{
 const render=value=>renderToStaticMarkup(React.createElement(StateDefaultsPage,{value}));
 assert.match(render({schemaVersion:2,rules:[]}),/当前预设包含此页面不支持/);
 assert.match(render({schemaVersion:1,rules:[{category:'fault',falseText:'',trueText:'故障',enabled:true}]}),/0 和 1 文字均须填写/);
});
