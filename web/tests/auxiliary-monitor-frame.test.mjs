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
const require=createRequire(import.meta.url),directory=await mkdtemp(join(tmpdir(),'pc-aux-monitor-frame-'));
let Frame;
try {
 const result=await build({entryPoints:[new URL('../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react$/},()=>({path:pathToFileURL(require.resolve('react')).href,external:true}));builder.onLoad({filter:/native-assets\.mjs$/},()=>({contents:"export const auxiliaryAsset=name=>'/assets/'+name;",loader:'js'}));}}]});
 const file=join(directory,'frame.mjs');await writeFile(file,result.outputFiles[0].text);({AuxiliaryBusinessFrame:Frame}=await import(pathToFileURL(file).href));
} finally {await rm(directory,{recursive:true,force:true});}
const render=(path,opsView)=>renderToStaticMarkup(React.createElement(Frame,{path,state:{opsView},context:{business:'auxiliary',workspaces:[]},session:{}},React.createElement('div',{id:'shared-controller-content'},'正式业务页面')));
test('the auxiliary prototype frame is limited to its monitoring screen',()=>{
 const html=render('/ops','screen');assert.match(html,/aux-app aux-v2-frame/);assert.match(html,/<details class="aux-v2-monitor-recovery">/);assert.match(html,/shared-controller-content/);assert.doesNotMatch(html,/topbar|选择界面外观|cfg-sidebar|review-workspace/);
});
test('engineering, maintenance, system information and other runtime views keep shared content without a prototype shell',()=>{
 for(const [path,view] of [['/engineering','screen'],['/diagnostics','screen'],['/system-info','screen'],['/ops','realtime'],['/ops','history'],['/ops','control']]){
  const html=render(path,view);assert.match(html,/shared-controller-content/);assert.doesNotMatch(html,/aux-app|aux-v2-frame|topbar|cfg-sidebar|data-theme|辅控工程/);
 }
});
