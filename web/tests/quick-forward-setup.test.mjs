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
const out=await build({entryPoints:[new URL('../src/engineering/QuickForwardSetup.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'quick-forward-'));let QuickForwardSetup;
try{const file=join(dir,'component.mjs');await writeFile(file,out.outputFiles[0].text);({QuickForwardSetup}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
const render=props=>renderToStaticMarkup(React.createElement(QuickForwardSetup,{onForwarding(){},...props}));
test('快捷设置以采集装置为主，补充说明默认折叠',()=>{const html=render({children:React.createElement('div',null,'装置表单与点表'),canOpenForwarding:true});assert.match(html,/采集装置、点表、接收端装置/);assert.match(html,/装置表单与点表/);assert.match(html,/<details class="quick-forward-more"><summary>更多说明与操作/);assert.match(html,/索引按点表顺序从 1 编号/);assert.match(html,/已有转发配置不会被快捷设置覆盖/);assert.doesNotMatch(html,/type="radio"|仅采集|仅转发|配置用途/);assert.doesNotMatch(html,/请先保存采集资料/);});
test('草稿不可用或存在未保存编辑时，转发入口受保护',()=>{const html=render({canOpenForwarding:false});assert.match(html,/请先保存采集资料/);assert.match(html,/disabled=""[^>]*>进入转发配置/);assert.match(html,/一键操作将生成并发布配置/);});
