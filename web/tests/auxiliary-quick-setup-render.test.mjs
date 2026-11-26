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
import {newAuxiliaryProject} from '../features/auxiliary/engineering/new-project-model.mjs';
const require=createRequire(import.meta.url);
const output=await build({entryPoints:[new URL('../features/auxiliary/engineering/NewProjectWizard.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty','.svg':'text'},logLevel:'silent',plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'aux-quick-'));let NewProjectWizard;
try{const file=join(dir,'wizard.mjs');await writeFile(file,output.outputFiles[0].text);({NewProjectWizard}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
test('辅控快捷设置首先可选点表和图纸，保存及生成仍需明确操作',()=>{
 const html=renderToStaticMarkup(React.createElement(NewProjectWizard,{service:{},initialDraft:newAuxiliaryProject(),onBack(){}}));
 assert.match(html,/辅控工程快捷设置/);assert.match(html,/选择 采集来源 1 的点表/);assert.match(html,/选择 CAD 或 PDF 图纸/);
 assert.match(html,/下一步：工程信息/);assert.match(html,/aria-label="建模保存与生成说明"/);assert.match(html,/accept=".pdf,.dwg,.dxf"/);assert.doesNotMatch(html,/class="np-safety-note"|<p>按采集来源选择/);
 assert.doesNotMatch(html,/识别平面页、楼层、房间和设备位置/);
 assert.doesNotMatch(html,/aria-label="选择 采集来源 1 的点表"[^>]*disabled/);
});
test('历史非104或转发草稿在快捷设置中只显示保留提示',()=>{
 for(const change of [d=>{d.sources[0].protocolId='iec61850';},d=>{d.acquisitionMode='collect_and_forward';},d=>{d.targets.push({id:'old-target'});}]){
  const draft=newAuxiliaryProject();change(draft);const html=renderToStaticMarkup(React.createElement(NewProjectWizard,{service:{},initialDraft:draft,onBack(){}}));
  assert.match(html,/原配置已保留/);assert.match(html,/返回工程配置/);assert.doesNotMatch(html,/保存工程草稿|检查并生成草稿/);
 }
});
