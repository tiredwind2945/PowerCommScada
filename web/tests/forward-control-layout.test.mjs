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
const dir=await mkdtemp(join(tmpdir(),'forward-control-layout-'));let components;
try{
  const result=await build({stdin:{contents:`
    export {EngineeringForwardControlMappings} from '../features/forwarding/EngineeringForwardControlMappings.jsx';
    export {LocalControlRouteTable} from '../features/forwarding/LocalControlRoutePanel.jsx';
    export {PublishedForwardPointSelection} from '../features/forwarding/PublishedForwardPointSelection.jsx';
  `,resolveDir:new URL('.',import.meta.url).pathname},bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty','.svg':'dataurl'},
  plugins:[{name:'external-react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
  const file=join(dir,'component.mjs');
  await writeFile(file,result.outputFiles[0].text);
  components=await import(pathToFileURL(file));
}finally{await rm(dir,{recursive:true,force:true});}

const selected={destinationId:'forward',nodeId:'node',protocol:'iec104Server',iec104Server:{commonAddress:2}};
for(const [kind,action] of [['control','close'],['setpoint','setpoint']]){
  test(`遥控遥调维护共享表头、方式列和操作权限：${kind}`,()=>{
    const target={targetId:'target',pointId:'point',pointName:'测试点',nodeId:'node',action};
    const row={destinationId:'forward',targetId:target.targetId,action,ioa:7};
    const pointNames=new Map([[target.pointId,target.pointName]]);
    const render=(name,props)=>renderToStaticMarkup(React.createElement(components[name],props));
    const local=render('LocalControlRouteTable',{rows:[{peer:'fixture',point:'upstream',ca:2,ioa:7,
      target:'target',action,upstreamMode:'direct'}],targets:[target],pointNames,editable:true});
    const managed=render('EngineeringForwardControlMappings',{destination:selected,kind,mappings:[row],
      points:[target],pointNames,editable:true});
    const published=render('PublishedForwardPointSelection',{selected,kind,revisionId:'fixture',
      configuration:{projectId:'fixture',controlPoints:[target],controlMappings:[row],mappings:[],iec104Ranges:[]}});
    const headings=html=>[...html.match(/<table class="[^"]*fcr-table">[\s\S]*?<\/thead>/)[0].matchAll(/<th(?=\s|>)[^>]*>([\s\S]*?)<\/th>/g)].map(m=>m[1].replace(/<[^>]*>/g,'').trim());
    const shared=['序号','下游控制点','动作','上级公共地址 / 命令点号','上级下令方式','配置状态'];
    assert.deepEqual(headings(local),[...shared,'操作']);
    assert.deepEqual(headings(managed),[...shared,'操作']);
    assert.deepEqual(headings(published),shared);
    assert.match(local,/<td>直接执行<\/td>/);
    assert.match(managed,/<td>—<\/td>/);
    assert.match(published,/<td>—<\/td>/);
    assert.doesNotMatch(published,/>编辑<\/button>/);
  });
}
