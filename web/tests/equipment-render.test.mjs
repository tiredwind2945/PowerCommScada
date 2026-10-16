import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename,join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
const require=createRequire(import.meta.url);
const compiled=await build({entryPoints:['EquipmentEditor','EquipmentRuntime','EquipmentUI'].map(name=>new URL(`../features/equipment/${name}.jsx`,import.meta.url).pathname),outdir:'unused-equipment-render',bundle:true,write:false,define:{'import.meta.glob':'auxiliaryTestGlob'},banner:{js:'const auxiliaryTestGlob=()=>({});'},format:'esm',platform:'node',logLevel:'silent',loader:{'.css':'empty','.svg':'text'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const temporary=await mkdtemp(join(tmpdir(),'powercomm-equipment-render-'));
let EquipmentEditor,EquipmentRuntime,EquipmentProjectPicker,EquipmentUnknownSave;
try{
  for(const output of compiled.outputFiles.filter(file=>file.path.endsWith('.js')))await writeFile(join(temporary,basename(output.path).replace(/\.js$/,'.mjs')),output.text);
  ({EquipmentEditor}=await import(pathToFileURL(join(temporary,'EquipmentEditor.mjs')).href));
  ({EquipmentRuntime}=await import(pathToFileURL(join(temporary,'EquipmentRuntime.mjs')).href));
  ({EquipmentProjectPicker,EquipmentUnknownSave}=await import(pathToFileURL(join(temporary,'EquipmentUI.mjs')).href));
}finally{await rm(temporary,{recursive:true,force:true});}
const render=(Component,props)=>renderToStaticMarkup(React.createElement(Component,props));
test('first runtime entry offers an accessible project picker without an acquisition or engineering selection',()=>{
  const markup=render(EquipmentRuntime,{context:{visible:true,epoch:1}});
  assert.match(markup,/aria-label="选择设备工程"/);assert.match(markup,/>选择工程<\/option>/);assert.match(markup,/选择工程后浏览已发布设备/);
  assert.doesNotMatch(markup,/设备整体正常|控制命令|额定电流/);
});
test('project paging uses granted names and bounded navigation instead of entering stable IDs',()=>{
  const markup=render(EquipmentProjectPicker,{projects:{projects:[{projectId:'p1',name:'示范站工程'}],nextAfterProjectId:'p1'},projectId:'',projectName:'',busy:false,visible:true,after:'',trail:[],onChoose:()=>{},onPrevious:()=>{},onNext:()=>{}});
  assert.match(markup,/<option value="p1">示范站工程<\/option>/);assert.match(markup,/aria-label="上一页设备工程" disabled/);assert.match(markup,/aria-label="下一页设备工程"/);
});
test('unknown save renders the original operation lookup and no resend or new operation action',()=>{
  const markup=render(EquipmentUnknownSave,{operationId:'operation-original',busy:false,onVerify:()=>{}});
  assert.match(markup,/operation-original/);assert.match(markup,/查询原保存操作/);assert.doesNotMatch(markup,/重新保存|重发|新操作|type="submit"/);
});
test('editor starts with explicit draft scope and does not manufacture a running device',()=>{
  const markup=render(EquipmentEditor,{context:{visible:true,editable:true,projectId:'p1',revisionId:'draft-1'}});
  assert.match(markup,/站点与设备草稿/);assert.match(markup,/保存设备草稿/);assert.match(markup,/选择工程草稿后/);assert.doesNotMatch(markup,/当前有效|设备整体正常/);
});

test('an editor epoch reset restores only the same actor scope pending receipt lookup',()=>{
  const existing=Object.getOwnPropertyDescriptor(globalThis,'sessionStorage');
  const reference={projectId:'p1',revisionId:'draft-1',actorUserId:'user-1',operationId:'operation-original'};
  const key='powercomm.equipment.pending:'+JSON.stringify(['user-1','p1','draft-1']);
  Object.defineProperty(globalThis,'sessionStorage',{configurable:true,value:{getItem:input=>input===key?JSON.stringify(reference):null}});
  try{
    const markup=render(EquipmentEditor,{context:{visible:true,editable:true,epoch:2,projectId:'p1',revisionId:'draft-1',actorUserId:'user-1'}});
    assert.match(markup,/operation-original/);assert.match(markup,/查询原保存操作/);assert.doesNotMatch(markup,/新建站点|额定电流|password|csrfToken/);
    const other=render(EquipmentEditor,{context:{visible:true,editable:true,epoch:3,projectId:'p1',revisionId:'draft-1',actorUserId:'other'}});
    assert.doesNotMatch(other,/operation-original|查询原保存操作/);
  }finally{if(existing)Object.defineProperty(globalThis,'sessionStorage',existing);else delete globalThis.sessionStorage;}
});
