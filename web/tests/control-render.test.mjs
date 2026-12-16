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
const result=await build({entryPoints:['ControlEditor','ControlRuntime','ControlUI','PermissiveEditor','ProtocolEditor','FeedbackEditor','ControlInvestigation'].map(name=>new URL(`../features/control/${name}.jsx`,import.meta.url).pathname),outdir:'unused-control-render',bundle:true,write:false,format:'esm',platform:'node',logLevel:'silent',loader:{'.css':'empty'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^(react|react-dom)(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const temporary=await mkdtemp(join(tmpdir(),'powercomm-control-render-'));let ControlEditor,ControlRuntime,UnknownCommand,ControlConfirmation,ControlNotice,PermissiveEditor,ProtocolEditor,FeedbackEditor,ControlInvestigation,ReleaseReviewForm;
try{for(const output of result.outputFiles.filter(file=>file.path.endsWith('.js')))await writeFile(join(temporary,basename(output.path).replace(/\.js$/,'.mjs')),output.text);({ControlInvestigation,ReleaseReviewForm}=await import(pathToFileURL(join(temporary,'ControlInvestigation.mjs')).href));({FeedbackEditor}=await import(pathToFileURL(join(temporary,'FeedbackEditor.mjs')).href));({ProtocolEditor}=await import(pathToFileURL(join(temporary,'ProtocolEditor.mjs')).href));({PermissiveEditor}=await import(pathToFileURL(join(temporary,'PermissiveEditor.mjs')).href));({ControlEditor}=await import(pathToFileURL(join(temporary,'ControlEditor.mjs')).href));({ControlRuntime}=await import(pathToFileURL(join(temporary,'ControlRuntime.mjs')).href));({UnknownCommand,ControlConfirmation,ControlNotice}=await import(pathToFileURL(join(temporary,'ControlUI.mjs')).href));}finally{await rm(temporary,{recursive:true,force:true});}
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
test('engineering editor groups draft actions without routine explanations or active controls',()=>{
  const markup=render(ControlEditor,{context:{visible:true,editable:true,projectId:'project-1',revisionId:'draft-1',actorUserId:'actor-1'}});
  assert.match(markup,/控制目标草稿/);assert.match(markup,/保存目标草稿/);assert.match(markup,/aria-label="控制策略工具"/);assert.doesNotMatch(markup,/控制默认关闭|导入、预览与发布配置均不产生控制命令|确认申请|已发布目标正常/);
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

test('enabled protocol notice identifies its execution mode and separates feedback conditions',()=>{
 const markup=render(ControlNotice,{enabled:true,simulationOnly:false,preview:false});
 assert.match(markup,/隔离环境协议控制验证/);assert.match(markup,/协议回执与独立反馈分别显示/);assert.match(markup,/反馈匹配仅表示点状态满足预期/);assert.doesNotMatch(markup,/模拟设备控制验证|设备动作成功/);
 assert.match(render(ControlNotice,{enabled:true,simulationOnly:true,preview:false}),/模拟设备控制验证/);
});

test('feedback editor names independent point and unknown outcomes without implying physical causation',()=>{
 const markup=render(FeedbackEditor,{target:{equipmentId:'fan',feedback:{pointId:'fan-running',bindingId:'running-binding',sourceGeneration:'1',expectedValue:true,timeoutMillis:5000}},editable:false,onChange:()=>{}});
 assert.match(markup,/<fieldset[^>]*disabled=""/);assert.match(markup,/协议回执完成后等待新的实时增量/);assert.match(markup,/超时或断线按结果未知查证/);assert.match(markup,/不证明命令与设备动作的因果/);assert.match(markup,/value="fan-running"/);
});

test('linkage runtime reuses central command lookup without a second project selector or individual-action editor',()=>{
 const markup=render(ControlRuntime,{context:{visible:true,projectId:'project-1',actorUserId:'actor-1'},linkage:true});
 assert.match(markup,/联动方案与执行记录/);assert.match(markup,/查询命令/);assert.doesNotMatch(markup,/aria-label="控制工程 ID"|type="submit"[^>]*>读取工程/);
});
test('unknown-release view offers evidence review and original lookup, never a separate execute-release action',()=>{
 const markup=render(ControlInvestigation,{context:{visible:true,projectId:'project-1',actorUserId:'actor-1'},command:{commandId:'unknown-1',rowVersion:'2',status:'result_unknown',archived:false},capabilities:{investigation:true,release:true}});
 assert.match(markup,/只读核查节点原命令/);assert.match(markup,/核对并申请解除复核/);assert.match(markup,/查询原解除申请/);assert.match(markup,/原命令结果保持未知/);assert.doesNotMatch(markup,/>执行解除<|>设备动作成功<|>重新发送</);
 const disabled=render(ControlInvestigation,{context:{visible:true,projectId:'project-1',actorUserId:'actor-1',preview:true},command:{commandId:'unknown-1',rowVersion:'2',status:'result_unknown'},capabilities:{investigation:true,release:true}});
 assert.match(disabled,/disabled="">只读核查节点原命令/);
});

test('release review form labels a new review on its original operation and stops applications after completion',()=>{
 const form={verificationMethod:'on_site_check',observedState:'现场已核对停止',evidenceReference:'check:24',reason:'复核过期后重新核查'},operation={operationId:'original-operation',reviewVersion:'9007199254740993',status:'reconciliation_required'};
 const markup=render(ReleaseReviewForm,{form,operation,disabled:true,onSubmit:()=>{},onChange:()=>{}});
 assert.match(markup,/重新核查并申请新轮次/);assert.match(markup,/original-operation/);assert.match(markup,/9007199254740993/);assert.match(markup,/disabled="">重新核查并申请新轮次/);assert.match(markup,/现场已核对停止/);
 const completed=render(ReleaseReviewForm,{form,operation:{...operation,status:'completed'},disabled:false,onSubmit:()=>{},onChange:()=>{}});
 assert.match(completed,/新的设备动作必须创建新命令/);assert.doesNotMatch(completed,/<form|<button|申请新轮次/);
});

test('device-scoped runtime retains original command verification without project switching or scenes',()=>{
 const markup=render(ControlRuntime,{equipmentId:'light-1',context:{visible:true,projectId:'project-1',actorUserId:'actor-1'}});
 assert.match(markup,/查询控制命令 ID/);assert.match(markup,/设备控制默认关闭/);
 assert.doesNotMatch(markup,/aria-label="控制工程 ID"|联动方案与执行记录/);
});
test('an auxiliary action intent is named explicitly while unavailable targets stay closed',()=>{
 const intent={projectId:'project-1',revisionId:'revision-1',equipmentId:'light-1',action:'close',label:'开启'};
 const markup=render(ControlRuntime,{equipmentId:'light-1',intent,context:{visible:true,projectId:'project-1',revisionId:'revision-1',actorUserId:'actor-1'}});
 assert.match(markup,/所选操作：开启/);assert.match(markup,/仅列出此设备对应的已发布动作/);
 assert.doesNotMatch(markup,/确认模拟控制申请|确认申请<|核对并申请模拟合闸/);
});
test('lighting-only configuration retains draft recovery and has a way to discard unsaved scene edits',()=>{
 const markup=render(ControlEditor,{sceneOnly:true,context:{visible:true,editable:true,projectId:'project-1',revisionId:'draft-1',actorUserId:'actor-1'}});
 assert.match(markup,/保存照明场景草稿/);assert.match(markup,/取消未保存改动/);
 assert.match(markup,/<button[^>]*hidden=""[^>]*>(?:(?!<\/button>)[\s\S])*新增目标<\/button>/);
});
