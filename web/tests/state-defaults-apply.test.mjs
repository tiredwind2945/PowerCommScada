import test from 'node:test';
import assert from 'node:assert/strict';
import {build} from 'esbuild';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
const dir=await mkdtemp(join(tmpdir(),'state-apply-'));let candidateMatchesPoint,isUnknownWrite;
try{const out=await build({entryPoints:[new URL('../workspaces/engineering/StateDefaultsApply.jsx',import.meta.url).pathname],bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},logLevel:'silent'});const file=join(dir,'apply.mjs');await writeFile(file,out.outputFiles[0].text);({candidateMatchesPoint,isUnknownWrite}=await import(pathToFileURL(file)));}finally{await rm(dir,{recursive:true,force:true});}
const input={bindingId:'b',channelId:'ch',ioa:10,typeId:1,enabled:true};
const point={id:'p',name:'开关故障',type:'single_point',stateSemantics:null,inputs:[input]};
const candidate={pointId:'p',plannedPoint:{name:point.name,type:point.type,iec104Inputs:[input]},stateDefaultCandidate:{origin:'default',category:'fault',ruleVersion:'1-example',falseText:'正常',trueText:'故障'}};
test('预览仅接受同点、单点、名称与完整绑定一致且未配置的候选',()=>{
 assert.equal(candidateMatchesPoint(candidate,point),true);
 for(const changed of [{...point,id:'q'},{...point,name:'其他'},{...point,type:'analog'},{...point,stateSemantics:{schemaVersion:1}},{...point,stateSemantics:undefined},{...point,inputs:[{...input,ioa:11}]},{...point,inputs:[{...input,enabled:false}]},{...point,inputs:[]}]) assert.equal(candidateMatchesPoint(candidate,changed),false);
 assert.equal(candidateMatchesPoint({...candidate,plannedPoint:undefined},point),false);
 assert.equal(candidateMatchesPoint({...candidate,stateDefaultCandidate:{...candidate.stateDefaultCandidate,origin:'manual'}},point),false);
});

test('批量写入网络中断、超时和所有服务器错误均须先核查原点',()=>{
 for(const status of [0,408,500,501,502,503,504,505,599])assert.equal(isUnknownWrite({status}),true,`status ${status}`);
 for(const status of [400,401,403,404,409,422])assert.equal(isUnknownWrite({status}),false,`status ${status}`);
});
