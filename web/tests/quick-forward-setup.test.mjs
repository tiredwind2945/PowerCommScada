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
test('单页保留装置表单和折叠说明，不提供第二个转发页面入口',()=>{
 const html=render({children:React.createElement('div',null,'装置表单与点表')});
 assert.match(html,/采集转发工程设置/);assert.match(html,/装置表单与点表/);
 assert.match(html,/<details class="quick-forward-more"><summary>协议与点号说明/);
 assert.match(html,/优先使用点表中的监控索引/);assert.match(html,/修改工程保留已有点位和索引/);
 assert.doesNotMatch(html,/进入转发配置|配置用途|type="radio"/);
});
