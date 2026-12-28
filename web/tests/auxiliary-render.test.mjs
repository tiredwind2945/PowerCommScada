import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
const require=createRequire(import.meta.url),temporary=await mkdtemp(join(tmpdir(),'powercomm-auxiliary-render-'));
let AuxiliaryView;
try{
  const compiled=await build({entryPoints:[new URL('../features/auxiliary/AuxiliaryView.jsx',import.meta.url).pathname],bundle:true,write:false,define:{'import.meta.glob':'auxiliaryTestGlob'},banner:{js:'const auxiliaryTestGlob=()=>({});'},format:'esm',platform:'node',logLevel:'silent',loader:{'.glb':'empty','.css':'empty','.svg':'dataurl','.png':'dataurl'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
  const target=join(temporary,'view.mjs');await writeFile(target,compiled.outputFiles[0].text);({AuxiliaryView}=await import(pathToFileURL(target).href));
}finally{await rm(temporary,{recursive:true,force:true});}
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'真实试验站'}],areas:[],equipment:[{equipmentId:'e',stationId:'s',areaId:'',category:'environment',name:'温湿度设备',configurationStatus:'ready',slots:[{slotId:'t',name:'温度',unit:'C'}],pointBindings:[{slotId:'t',pointId:'p1'}]}]};
const render=props=>renderToStaticMarkup(React.createElement(AuxiliaryView,{directory,revisionId:'r',...props}));
test('the React host defers rendering to the original native page without exposing fixture data',()=>{
  const html=render({});assert.match(html,/辅控运行监控/);assert.match(html,/正在读取辅控监控画面/);assert.doesNotMatch(html,/北山|南溪|25\.6|演示场景|localStorage/);
});
test('the native host marks a draft before mounting and never SSRs supplied live values',()=>{
  const html=render({preview:true,readings:{'test':{value:99.9}}});assert.match(html,/草稿预览 · 待发布/);assert.doesNotMatch(html,/99\.9/);
});
