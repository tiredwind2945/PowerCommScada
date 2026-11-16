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

const require=createRequire(import.meta.url),dir=await mkdtemp(join(tmpdir(),'semantic-review-'));
let SemanticReview;
try {
 const output=await build({entryPoints:[new URL('../features/point-recognition/SemanticReview.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'react',setup(b){b.onResolve({filter:/^react$/},()=>({path:pathToFileURL(require.resolve('react')).href,external:true}));}}]});
 const file=join(dir,'panel.mjs');await writeFile(file,output.outputFiles[0].text);({SemanticReview}=await import(pathToFileURL(file)));
} finally {await rm(dir,{recursive:true,force:true});}
const render=props=>renderToStaticMarkup(React.createElement(SemanticReview,props));

test('匹配依据、冲突及单位候选仅作只读检查，不猜测状态极性',()=>{
 const html=render({stale:true,candidates:[
  {pointId:'1',name:'101开关',type:'single_point',semanticMatch:{fields:[{field:'deviceConcept',value:'breaker',confirmation:'pending',evidence:[{source:'name:开关',version:'1',value:'breaker'}]}]}},
  {pointId:'2',name:'102设备',semanticMatch:{fields:[{field:'deviceConcept',value:'breaker',confirmation:'conflict',evidence:[{source:'one',value:'breaker',version:'1'},{source:'two',value:'ground-switch',version:'2'}]}]}},
  {pointId:'3',name:'电流',type:'analog',unit:'',unitRecognition:'none',unitCandidates:['A','mA'],semanticMatch:{fields:[]}},
  {pointId:'4',name:'旧服务'}
 ]});
 assert.match(html,/不能确定遥信 0 \/ 1 的现场含义/);assert.match(html,/上次检查结果/);
 assert.match(html,/设备类型.*断路器.*待核对/);assert.match(html,/点名命中「开关」.*版本 1/);
 assert.match(html,/多个来源冲突/);assert.match(html,/来源值 断路器/);assert.match(html,/来源值 接地刀闸/);
 assert.match(html,/A \/ mA/);assert.match(html,/未匹配到语义字段/);assert.match(html,/未返回检查结果/);
 assert.doesNotMatch(html,/0=|1=|应用匹配|自动确认/);
});

test('大点表分页，旧服务不伪称语义检查已执行',()=>{
 const html=render({candidates:Array.from({length:30},(_,i)=>({pointId:String(i),name:`点位${i}`}))});
 assert.match(html,/本次检查未返回语义匹配结果/);assert.match(html,/共 30 条/);assert.match(html,/第 1 \/ 2 页/);
 assert.match(html,/>点位24</);assert.doesNotMatch(html,/>点位25</);
});
