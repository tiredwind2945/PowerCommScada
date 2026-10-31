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
const out=await build({entryPoints:[new URL('../features/data/DataBrowser.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'simulation-notice-'));let SimulationDataNotice, ChannelDirectory;
try{const file=join(dir,'component.mjs');await writeFile(file,out.outputFiles[0].text);({SimulationDataNotice, ChannelDirectory}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
const render=props=>renderToStaticMarkup(React.createElement(SimulationDataNotice,props));
const base={simulation:{projectId:'p',simulatedInputDeclared:true},projectId:'p',selectedProjectId:'p',purpose:'realtime',visible:true};
test('仅对匹配工程展示部署方声明，且不声称系统验证采集来源',()=>{
  assert.match(render(base),/部署方声明：当前工程采集源为模拟测试，系统未验证采集来源/);
  for(const change of [{simulation:null},{simulation:{projectId:'p'}},{simulation:{projectId:'p',simulatedInputDeclared:false}},{projectId:'other'},{selectedProjectId:'other'},{projectId:''},{purpose:'history'},{visible:false}]) assert.equal(render({...base,...change}),'');
});

test('通道目录使用简洁名称，完整标识仅保留在折叠详情，名称不进入稳定筛选键',()=>{
  const channel={channelId:'channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48',nodeId:'fresh-simulation-node',channelKey:'stable-key',name:'channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48',archived:false};
  const html=renderToStaticMarkup(React.createElement(ChannelDirectory,{channels:[channel],channelKey:'stable-key',projectId:'p',selectChannel(){}}));
  assert.match(html,/>采集通道</);
  assert.doesNotMatch(html.split('class="pc-data-identifiers"')[0], /fresh-simulation-node|channel-4e5da577|4e5da5|fresh-…node/);
  assert.match(html,/查看完整标识/);
  assert.match(html,/>节点：fresh-simulation-node</);
  assert.match(html,/>通道：channel-4e5da577-5234-4703-b6c1-ccc3f4a53c48</);
  assert.match(html,/aria-pressed="true"/);
  const empty=renderToStaticMarkup(React.createElement(ChannelDirectory,{selectChannel(){}}));
  assert.match(empty,/选择工程后显示通道/);
  assert.doesNotMatch(empty,/查看完整标识/);
});
