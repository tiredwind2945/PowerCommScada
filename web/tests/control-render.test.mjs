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
const result=await build({entryPoints:['ControlEditor','ControlRuntime','ControlUI','PermissiveEditor','ProtocolEditor'].map(name=>new URL(`../features/control/${name}.jsx`,import.meta.url).pathname),outdir:'unused-control-render',bundle:true,write:false,format:'esm',platform:'node',logLevel:'silent',loader:{'.css':'empty'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react$/},()=>({path:pathToFileURL(require.resolve('react')).href,external:true}));}}]});
const temporary=await mkdtemp(join(tmpdir(),'powercomm-control-render-'));let ControlEditor,ControlRuntime,UnknownCommand,ControlConfirmation,PermissiveEditor,ProtocolEditor;
try{for(const output of result.outputFiles.filter(file=>file.path.endsWith('.js')))await writeFile(join(temporary,basename(output.path).replace(/\.js$/,'.mjs')),output.text);({ProtocolEditor}=await import(pathToFileURL(join(temporary,'ProtocolEditor.mjs')).href));({PermissiveEditor}=await import(pathToFileURL(join(temporary,'PermissiveEditor.mjs')).href));({ControlEditor}=await import(pathToFileURL(join(temporary,'ControlEditor.mjs')).href));({ControlRuntime}=await import(pathToFileURL(join(temporary,'ControlRuntime.mjs')).href));({UnknownCommand,ControlConfirmation}=await import(pathToFileURL(join(temporary,'ControlUI.mjs')).href));}finally{await rm(temporary,{recursive:true,force:true});}
const render=(Component,props)=>renderToStaticMarkup(React.createElement(Component,props));
test('runtime defaults to closed control capability and shows only independently authorized entry points',()=>{
  const markup=render(ControlRuntime,{context:{visible:true,projectId:'project-1',actorUserId:'actor-1'}});
  assert.match(markup,/设备控制默认关闭/);assert.match(markup,/aria-label="控制工程 ID"/);assert.match(markup,/查询命令/);assert.doesNotMatch(markup,/当前设备正常|控制成功|已发送|确认审批/);
});
test('preview disables control mutation and never manufactures a successful command',()=>{
  const markup=render(ControlRuntime,{context:{visible:true,preview:true,projectId:'project-1',actorUserId:'actor-1'}});
  assert.match(markup,/页面预览/);assert.match(markup,/申请、审批与取消均已禁用/);assert.match(markup,/type="submit" disabled="">读取工程/);assert.doesNotMatch(markup,/控制成功|模拟已完成/);
});
test('unknown acknowledgement renders only original lookup without replay or new command',()=>{
  const markup=render(UnknownCommand,{commandId:'command-original',busy:false,onVerify:()=>{}});
  assert.match(markup,/command-original/);assert.match(markup,/查询原命令/);assert.match(markup,/网络超时不代表设备没有动作/);assert.doesNotMatch(markup,/重新发送|确认申请|type="submit"/);
});
test('command reference restoration remains scoped to the original actor',()=>{
  const existing=Object.getOwnPropertyDescriptor(globalThis,'sessionStorage'),reference={projectId:'project-1',actorUserId:'actor-1',commandId:'command-original'},key='powercomm.control.pending:'+JSON.stringify(['actor-1','project-1']);
  Object.defineProperty(globalThis,'sessionStorage',{configurable:true,value:{getItem:input=>input===key?JSON.stringify(reference):null}});
  try{assert.match(render(ControlRuntime,{context:{visible:true,projectId:'project-1',actorUserId:'actor-1'}}),/command-original/);assert.doesNotMatch(render(ControlRuntime,{context:{visible:true,projectId:'project-1',actorUserId:'another'}}),/command-original/);}finally{if(existing)Object.defineProperty(globalThis,'sessionStorage',existing);else delete globalThis.sessionStorage;}
});
test('engineering editor states draft and simulation boundaries without active controls',()=>{
  const markup=render(ControlEditor,{context:{visible:true,editable:true,projectId:'project-1',revisionId:'draft-1',actorUserId:'actor-1'}});
  assert.match(markup,/控制目标草稿/);assert.match(markup,/保存目标草稿/);assert.match(markup,/导入、预览与发布配置均不产生控制命令/);assert.doesNotMatch(markup,/确认申请|已发布目标正常/);
});
test('confirmation has named modal and explicit review and submit actions',()=>{
  const markup=render(ControlConfirmation,{title:'确认模拟控制申请',children:React.createElement('p',null,'工程 p1 · 分闸 · 修订 r1'),busy:false,onClose:()=>{},onConfirm:()=>{}});
  assert.match(markup,/role="dialog" aria-modal="true" aria-labelledby=/);assert.match(markup,/工程 p1 · 分闸 · 修订 r1/);assert.match(markup,/返回核对/);assert.match(markup,/确认申请/);
});

test('permissive editor shows explicit polarity and disables changes for readonly context',()=>{
 const markup=render(PermissiveEditor,{target:{equipmentId:'fan',permissives:[{role:'maintenance',pointId:'maintenance',bindingId:'binding',sourceGeneration:'1',expectedValue:false}]},editable:false,onChange:()=>{}});
 assert.match(markup,/<fieldset disabled=""/);assert.match(markup,/检修状态/);assert.match(markup,/value="false" selected=""/);assert.match(markup,/所有条件均满足才允许执行/);
});

test('protocol editor distinguishes command IOA from telemetry and honors readonly context',()=>{
 const markup=render(ProtocolEditor,{target:{executionMode:'protocol',protocolControl:{channelId:'input-1',commonAddress:1,ioa:500,close:false}},editable:false,onChange:()=>{}});
 assert.match(markup,/<fieldset[^>]*disabled=""/);assert.match(markup,/命令 IOA/);assert.match(markup,/value="500"/);assert.match(markup,/协议控制默认关闭/);assert.match(markup,/不会从遥信地址推断/);
});
