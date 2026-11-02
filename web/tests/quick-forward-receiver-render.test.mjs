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
const result=await build({entryPoints:[new URL('../workspaces/engineering/QuickPatrolForward.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'react',setup(builder){builder.onResolve({filter:/^react(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'receiver-render-'));let QuickPatrolForward;
try{const file=join(dir,'component.mjs');await writeFile(file,result.outputFiles[0].text);({QuickPatrolForward}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
test('暂存接收端信息进入转发核对且仍需显式保存',()=>{
  const html=renderToStaticMarkup(React.createElement(QuickPatrolForward,{context:{},initialSettings:{remoteAddress:'192.0.2.55',remotePort:9300,stationId:7},initialDirty:true}));
  assert.match(html,/value="192\.0\.2\.55"/);assert.match(html,/value="7"/);
  assert.match(html,/读取采集点并配置索引/);assert.match(html,/放弃此次转发输入/);
  assert.doesNotMatch(html,/已保存|已生效/);
});
