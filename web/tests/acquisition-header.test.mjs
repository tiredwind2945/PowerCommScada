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
 assert.match(html,/aria-pressed="true" disabled="">采集点维护/);assert.match(html,/<div hidden=""><button>批量导入/);assert.match(html,/aria-pressed="false" disabled="">采集配置/);
});
test('advanced settings retain platform and auxiliary capabilities without enabling locked actions',()=>{
 const props={business:'auxiliary',canOpenEquipment:true,blocked:true,stateDisabled:true};
 const html=render(AcquisitionAdvancedSettings,props);
 for(const label of ['状态含义预设','设备与点位绑定','资料辅助建模'])assert.match(html,new RegExp('disabled="">'+label));
 assert.doesNotMatch(render(AcquisitionAdvancedSettings,{...props,canOpenEquipment:false}),/设备与点位绑定/);
 const central=render(AcquisitionAdvancedSettings,{business:'central'});assert.match(central,/状态含义预设/);assert.doesNotMatch(central,/设备与点位绑定|资料辅助建模/);
});
