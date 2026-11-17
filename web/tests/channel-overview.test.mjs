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
const out=await build({entryPoints:[new URL('../features/data/ForwardRuntimeOverview.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',plugins:[{name:'shared-react',setup(b){b.onResolve({filter:/^react$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'channel-overview-'));let ForwardRuntimeOverview;
try{const file=join(dir,'component.mjs');await writeFile(file,out.outputFiles[0].text);({ForwardRuntimeOverview}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
const channels=[{channelKey:'n/a',channelId:'a',nodeId:'n',name:'正常采集'},{channelKey:'n/b',channelId:'b',nodeId:'n',name:'异常采集'}];
const configuration={destinations:[{destinationId:'out',nodeId:'n',name:'上级转发',protocol:'iec104Server',enabled:true,iec104Server:{listenAddress:'127.0.0.1',port:2404,commonAddress:1}}]};
const runtime={started:performance.now(),result:{nodes:[{nodeId:'n',outputs:[{destinationId:'out',channelId:'c'}],observation:{status:'current',validForMillis:6000,runtimeStatistics:[{channelId:'a',state:'running',receivedPoints:'10'},{channelId:'b',state:'error',receivedPoints:'0'},{channelId:'c',state:'running',submittedRequests:'20',failedRequests:'0'}]}}]}};
const render=props=>renderToStaticMarkup(React.createElement(ForwardRuntimeOverview,{channels,configuration,runtime,onSelect(){},onDetails(){},...props}));
test('所有通道均在表格中展示，异常优先，提供点表与详情入口',()=>{
 const html=render();const body=html.slice(html.indexOf('<tbody>'));
 assert.match(html,/<table[^>]*aria-label="采集与转发通道详情"/);
 assert.equal((body.match(/<tr>/g)||[]).length,3);
 assert.ok(body.indexOf('异常采集')<body.indexOf('正常采集'));
 assert.match(body,/正常采集/);assert.match(body,/上级转发/);
 assert.match(body,/已提交请求/);assert.doesNotMatch(body,/接收成功|对端已收到/);
 assert.match(body,/查看正常采集点表/);assert.match(body,/查看正常采集详情/);
});
test('过期统计不作为当前数量，空目录、未核验、加载与错误分开显示',()=>{
 const stale=render({runtime:{...runtime,started:performance.now()-7000}});
 assert.match(stale,/待核验/);assert.doesNotMatch(stale,/20 次|10 点值/);
 assert.match(render({channels:[],configuration:{destinations:[]}}),/暂无已配置通道/);
 assert.match(render({channels:null,configuration:null,loading:true}),/正在读取通道/);
 assert.match(render({channels:null,configuration:null}),/通道目录尚未核验/);
 assert.match(render({channels:null,configuration:null,error:'当前权限已变化'}),/当前权限已变化/);
 const partial=render({partial:true});assert.match(partial,/尚未读取完整/);assert.match(partial,/已读取通道/);
});
test('本机总览使用采集与转发运行状态并在过期时清除',()=>{
 const states={observedAt:performance.now(),states:{'input:a':'running','input:b':'disconnected','output:out':'running'}};
 const html=render({runtime:null,localChannelStates:states});
 assert.match(html,/正常采集/);assert.match(html,/已断开/);assert.match(html,/上级转发/);assert.match(html,/运行中/);
 const stale=render({runtime:null,localChannelStates:{...states,observedAt:performance.now()-13000}});
 assert.doesNotMatch(stale,/>已断开</);assert.match(stale,/不可观测/);
});
