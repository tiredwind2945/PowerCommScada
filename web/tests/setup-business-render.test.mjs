import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,basename} from 'node:path';
import {pathToFileURL} from 'node:url';
const require=createRequire(import.meta.url);
const output=await build({entryPoints:['web/workspaces/engineering/ProjectSetup.jsx','web/workspaces/engineering/PublishedConfiguration.jsx'].map(p=>new URL('../../'+p,import.meta.url).pathname),bundle:true,write:false,define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},outdir:'unused',format:'esm',platform:'node',loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent',plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'setup-business-'));let ProjectSetup,PublishedConfigurationContent;
try{for(const f of output.outputFiles)await writeFile(join(dir,basename(f.path).replace(/\.js$/,'.mjs')),f.text);({ProjectSetup}=await import(pathToFileURL(join(dir,'ProjectSetup.mjs'))));({PublishedConfigurationContent}=await import(pathToFileURL(join(dir,'PublishedConfiguration.mjs'))));}finally{await rm(dir,{recursive:true,force:true});}
const render=(Component,props)=>renderToStaticMarkup(React.createElement(Component,props));
test('forward setup starts in the selected business without choices, CAD or other business labels',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,revisionId:'draft',onRuntime:()=>{},project:{projectId:'p',name:'采集工程',status:'active',activeRevisionId:'published'}}});
 assert.doesNotMatch(html,/<h1>采集配置<\/h1>|填写点表和采集地址|转发可在采集运行后单独配置/);assert.match(html,/点表/);assert.match(html,/保存草稿/);assert.match(html,/发布/);assert.doesNotMatch(html,/进入转发配置/);
 assert.doesNotMatch(html,/转发协议|接收端 IP 地址|本机监听 IP/);
 assert.match(html,/采集通道采集协议/);assert.match(html,/>104<\/option>/);assert.match(html,/IEC 60870-5-104 客户端：连接采集装置获取数据/);assert.match(html,/61850（暂不支持）/);
 assert.match(html,/采集区域/);assert.doesNotMatch(html,/转发区域/);
 assert.match(html,/＋ 添加采集通道/);assert.doesNotMatch(html,/＋ 添加转发目标/);
 assert.match(html,/aria-label="采集来源 1"/);assert.doesNotMatch(html,/aria-label="转发目标 1"/);
 assert.match(html,/aria-label="重命名装置 1"/);assert.doesNotMatch(html,/aria-label="重命名转发目标 1"/);
 assert.doesNotMatch(html,/为此装置追加点表/);assert.match(html,/一个采集装置只能使用一份点表/);
 assert.doesNotMatch(html,/批量采集|批量导入|当前采集装置/);
 assert.doesNotMatch(html,/更多采集装置|管理采集装置/);
  assert.doesNotMatch(html,/选择业务类型|更换业务类型|辅控系统|集控系统|CAD 文件|ps-cad|监视画面/);
  assert.doesNotMatch(html,/存储历史数据/);
  assert.doesNotMatch(html,/本业务只提供实时数据/);
  assert.doesNotMatch(html,/历史库及相关功能不启用/);
  assert.doesNotMatch(html,/ps-footer/);
  assert.doesNotMatch(html,/重新读取已保存资料|查看实时数据|ps-main-toolbar/);
  const published=render(ProjectSetup,{context:{business:'forward',visible:true,singlePage:true,onRuntime:()=>{},project:{projectId:'p',name:'采集工程',status:'active',activeRevisionId:'published'}}});
  assert.doesNotMatch(published,/查看实时数据/);
  assert.match(published,/修改工程配置/);
});
test('an unresolved publication explains why setup is locked and offers task review',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,locked:true,publicationRecovery:{publicationId:'previous-task',phase:'unknown',message:'节点实际配置尚未确认，修改和发布暂时不可用。',status:'实际状态未知'},project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/原发布任务状态/);assert.match(html,/修改和发布暂时不可用/);
 assert.match(html,/<button type="button" class="quick-add-card" disabled="">＋ 添加采集通道<\/button>/);
 assert.match(html,/<button type="button">查看发布进度<\/button>/);
  assert.match(html,/disabled=""[^>]*>发布/);
  assert.doesNotMatch(html,/存储历史数据/);
});
test('publication permission denial leaves configuration editing available and offers permission recheck',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,publicationDenied:true,publicationRecovery:{phase:'read_denied',message:'仍可编辑和保存草稿；发布请联系有权限的人员。'},project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/<button type="button" class="quick-add-card">＋ 添加采集通道<\/button>/);
 assert.match(html,/仍可编辑和保存草稿/);
 assert.match(html,/<button type="button">重新核验发布权限<\/button>/);
 assert.match(html,/disabled=""[^>]*>发布/);
});
test('central setup explains the shared draft workflow without a second business selection',()=>{
 const html=render(ProjectSetup,{context:{business:'central',visible:true,project:{projectId:'p',name:'集控工程',status:'pending_activation'}}});
 assert.match(html,/配置采集、转发和一次接线图/);
 assert.match(html,/各部分使用当前工程的同一草稿/);
 assert.match(html,/画面和转发修改需要先保存/);
 assert.doesNotMatch(html,/选择业务类型|更换业务类型/);
});
test('legacy unspecified business retains selection while forward published overview excludes auxiliary modules',()=>{
 const html=render(ProjectSetup,{context:{visible:true,project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.match(html,/选择业务类型/);assert.match(html,/辅控系统/);
 const published=render(PublishedConfigurationContent,{business:'forward',data:{channels:[],points:[]}});
 assert.match(published,/查看采集配置与点表/);assert.doesNotMatch(published,/辅控模块|查看站点与设备/);
});
