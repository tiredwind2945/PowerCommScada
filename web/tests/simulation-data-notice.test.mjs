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
const dir=await mkdtemp(join(tmpdir(),'simulation-notice-'));let SimulationDataNotice, ChannelDirectory, ValueDisplay;
try{const file=join(dir,'component.mjs');await writeFile(file,out.outputFiles[0].text);({SimulationDataNotice, ChannelDirectory, ValueDisplay}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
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
  assert.match(empty,/核验工程状态后显示通道/);
  assert.doesNotMatch(empty,/查看完整标识/);
});

test('遥信单点仅显示0或1，双点与枚举保留原始类型语义',()=>{
  const show=props=>renderToStaticMarkup(React.createElement(ValueDisplay,props));
  const mapping={schemaVersion:1,falseText:'正常',trueText:'告警',origin:'default',ruleVersion:'1',category:'alarm'};
  for(const value of [false,true]) for(const compact of [false,true]) for(const current of [false,true]) for(const stateSemantics of [undefined,mapping,{...mapping,origin:'manual'}]) {
    const html=show({value:{kind:'singlePoint',value},compact,current,stateSemantics});
    assert.match(html,new RegExp(`>${value?'1':'0'}<`));
    assert.doesNotMatch(html,/正常|告警|置位|复归|预设|未配置|状态待同步/);
  }
  for(const [value,label] of [['on','合位'],['off','分位'],['intermediate','中间态'],['indeterminate','不确定态']]) assert.match(show({value:{kind:'doublePoint',value}}),new RegExp(`>${label}<`));
  assert.match(show({value:{kind:'enumeration',code:'alarm'}}),/>alarm</);
  assert.match(show({compact:true}),/>—</);
});

test('遥测列表仍简化小数，悬停及原始值保留精度',()=>{
 const show=props=>renderToStaticMarkup(React.createElement(ValueDisplay,{compact:true,...props}));
 assert.match(show({value:{kind:'float64',value:24.808916091918945}}),/title="24.808916091918945"[^>]*>24.81</);
 assert.match(show({value:{kind:'float64',value:24.808916091918945},raw:true}),/>24.808916091918945</);
});
