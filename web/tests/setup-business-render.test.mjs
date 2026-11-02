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
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/<h1>工程配置<\/h1>/);assert.match(html,/点表/);assert.match(html,/保存草稿/);assert.match(html,/发布并运行/);assert.doesNotMatch(html,/进入转发配置/);
 assert.match(html,/转发协议/);assert.match(html,/UDP 点值转发：向接收端地址发送数据/);assert.match(html,/IEC 60870-5-104 服务端/);
 assert.match(html,/采集通道采集协议/);assert.match(html,/>104<\/option>/);assert.match(html,/IEC 60870-5-104 客户端：连接采集装置获取数据/);assert.match(html,/61850（暂不支持）/);
 assert.match(html,/<div class="ps-toolbar ps-main-toolbar"[^>]*>[\s\S]*?添加采集装置/);assert.doesNotMatch(html,/更多采集装置|管理采集装置/);
 assert.doesNotMatch(html,/选择业务类型|更换业务类型|辅控系统|集控系统|CAD 文件|ps-cad|监视画面/);
});
test('an unresolved publication explains why setup is locked and offers task review',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,locked:true,publicationRecovery:{publicationId:'previous-task'},project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/上次发布结果待核查/);assert.match(html,/修改和发布暂时不可用/);
 assert.match(html,/<button type="button" class="ps-add-source" disabled="">＋ 添加采集装置<\/button>/);
 assert.match(html,/<button type="button">查看原发布任务<\/button>/);
 assert.match(html,/disabled=""[^>]*>发布并运行/);
});
test('legacy unspecified business retains selection while forward published overview excludes auxiliary modules',()=>{
 const html=render(ProjectSetup,{context:{visible:true,project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.match(html,/选择业务类型/);assert.match(html,/辅控系统/);
 const published=render(PublishedConfigurationContent,{business:'forward',data:{channels:[],points:[]}});
 assert.match(published,/查看采集配置与点表/);assert.doesNotMatch(published,/辅控模块|查看站点与设备/);
});
