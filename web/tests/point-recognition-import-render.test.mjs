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
import {recognizePointName,pointStructure} from '../shared/point-recognition/index.mjs';
const require=createRequire(import.meta.url),temporary=await mkdtemp(join(tmpdir(),'powercomm-recognition-import-'));
let PointRecognitionPanel;
try{
 const compiled=await build({entryPoints:[new URL('../features/point-recognition/PointRecognitionPanel.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',logLevel:'silent',loader:{'.css':'empty'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
 const file=join(temporary,'panel.mjs');await writeFile(file,compiled.outputFiles[0].text);({PointRecognitionPanel}=await import(pathToFileURL(file).href));
}finally{await rm(temporary,{recursive:true,force:true});}
test('import review uses server results, shows automatic application and focuses unresolved records',()=>{
 const row=(name,application)=>{const recognition=recognizePointName({name,sheet:'遥信'});return {name,sheet:'遥信',recognition,structure:{...pointStructure(recognition),application}};};
 const records=[row('空调适配器1','generated'),row('未知点名','separate'),row('温湿度2#温度','preserved')];
 // The server owns the result even when a different front-end vocabulary is cached.
 records[1].recognition={...records[1].recognition,originalName:'服务端保留原名',ruleVersion:'server-version'};
 const html=renderToStaticMarkup(React.createElement(PointRecognitionPanel,{records}));
 assert.match(html,/自动生成分组 1 条 · 沿用原设备 1 条/);
 assert.match(html,/服务端保留原名/);assert.match(html,/保留独立点槽/);
 assert.doesNotMatch(html,/空调适配器1<\/td>|温湿度2#温度<\/td>/);
 assert.match(html,/共 1 条/);assert.match(html,/第 1 \/ 1 页/);assert.doesNotMatch(html,/保存|确认发布|执行控制/);
});
