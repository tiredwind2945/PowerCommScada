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
const require=createRequire(import.meta.url),dir=await mkdtemp(join(tmpdir(),'acquisition-header-'));
let AcquisitionHeader,AcquisitionAdvancedSettings;
try {
 const result=await build({entryPoints:[new URL('../workspaces/engineering/AcquisitionHeader.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty','.svg':'text'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
 const file=join(dir,'header.mjs');await writeFile(file,result.outputFiles[0].text);({AcquisitionHeader,AcquisitionAdvancedSettings}=await import(pathToFileURL(file).href));
} finally {await rm(dir,{recursive:true,force:true});}
const render=(component,props)=>renderToStaticMarkup(React.createElement(component,props));
test('the acquisition header has the same two tabs and one action area for every business',()=>{
 const props={page:'acquisition',pointsDisabled:true,actions:React.createElement('button',null,'添加采集通道')};
 const expected=render(AcquisitionHeader,props);
 for(const business of ['forward','auxiliary','central'])assert.equal(render(AcquisitionHeader,{...props,business}),expected);
 assert.equal((expected.match(/class="pc-tab"/g)||[]).length,2);assert.match(expected,/采集配置内容/);assert.equal((expected.match(/添加采集通道/g)||[]).length,1);
 assert.doesNotMatch(expected,/状态含义|建模|设备与点位/);
});
test('point maintenance hides channel actions and respects edit navigation locks',()=>{
 const html=render(AcquisitionHeader,{page:'points',blocked:true,pointsDisabled:true,actions:React.createElement('button',null,'批量导入')});
 assert.match(html,/aria-pressed="true" disabled="">(?:<svg[^]*?<\/svg>)?采集点维护/);assert.match(html,/<div hidden=""><button>批量导入/);assert.match(html,/aria-pressed="false" disabled="">(?:<svg[^]*?<\/svg>)?采集配置/);
});
test('advanced settings keep site and state settings, expose only a simple history period and remove auxiliary shortcuts',()=>{
 const props={business:'auxiliary',onStationInfo(){},onHistoryRetentionDays(){},historyRetentionDays:365,blocked:true,stateDisabled:true};
 const html=render(AcquisitionAdvancedSettings,props);
 for(const label of ['站点信息','状态含义预设'])assert.match(html,new RegExp('disabled="">'+label));
 assert.match(html,/历史数据保存期限/);assert.match(html,/id="history-retention-days"[^>]*disabled=""[^>]*value="365"/);
 assert.doesNotMatch(html,/设备与点位绑定|资料辅助建模|站点平面图|逻辑点 ID|原任务|创建.*任务/);
 assert.doesNotMatch(render(AcquisitionAdvancedSettings,{...props,business:'forward'}),/history-retention-days/);
 const central=render(AcquisitionAdvancedSettings,{...props,business:'central',blocked:false,stateDisabled:false});
 assert.match(central,/value="365"/);
 assert.match(central,/自动清理过期历史/);
 assert.doesNotMatch(central,/type="checkbox"[^>]*checked/);
 assert.match(render(AcquisitionAdvancedSettings,{...props,historyAutoCleanupEnabled:true}),/type="checkbox"[^>]*checked/);assert.doesNotMatch(central,/设备与点位绑定|资料辅助建模|站点平面图/);
});
test('published configurations offer editing instead of displaying an invented default period',()=>{
 const props={business:'auxiliary',editingRequired:true,onHistoryRetentionDays(){},onEditHistory(){}};
 const html=render(AcquisitionAdvancedSettings,props);assert.match(html,/设置保存期限/);assert.doesNotMatch(html,/history-retention-days|1095/);
 assert.match(render(AcquisitionAdvancedSettings,{...props,onEditHistory:undefined}),/disabled="">设置保存期限/);
});
