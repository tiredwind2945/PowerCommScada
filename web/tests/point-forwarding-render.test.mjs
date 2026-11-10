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
const output=await build({entryPoints:[new URL('../features/data/PointForwarding.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'point-forwarding-'));let PointForwarding;
try{const file=join(dir,'component.mjs');await writeFile(file,output.outputFiles[0].text);({PointForwarding}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
const point={pointId:'p',sources:[{channelId:'c'}]};
const configuration={destinations:[{destinationId:'a',name:'上级',enabled:true,protocol:'iec104Server',iec104Server:{listenAddress:'127.0.0.1',port:2404}}],mappings:[{mappingId:'m',destinationId:'a',sourcePointId:'p',enabled:true,iec104Address:{ioa:42,typeId:1}}],iec104Ranges:[]};
const published={projectId:'project',revisionId:'revision',revisionRowVersion:'1',configuration};
const render=value=>renderToStaticMarkup(React.createElement(PointForwarding,{projectId:'project',revisionId:'revision',point,...value}));
test('仅展示同工程同版本映射，明确不声称上级已收到',()=>{
  const html=render({published});
  assert.match(html,/上级/);assert.match(html,/IOA 42/);assert.match(html,/暂无可确认的观测/);
  for(const wrong of [null,{...published,revisionId:'old'},{...published,projectId:'other'}]) {
    const result=render({published:wrong});assert.match(result,/无法判断此点的映射/);assert.doesNotMatch(result,/IOA 42/);
  }
});
test('区间映射未核验时不会误报没有映射',()=>{
  const html=render({published:{...published,configuration:{...configuration,mappings:[],iec104Ranges:[{sourceChannelId:'c'}]}}});
  assert.match(html,/正在核验区间映射/);assert.doesNotMatch(html,/没有转发映射/);
});
