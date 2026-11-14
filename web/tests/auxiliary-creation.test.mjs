import {test} from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {prepareAuxiliaryInput,draftFromAuxiliarySetup} from '../features/auxiliary/engineering/auxiliary-creation.mjs';
import {newAuxiliaryProject,newForwardingTarget} from '../features/auxiliary/engineering/new-project-model.mjs';
globalThis.crypto ||= webcrypto;
function draft(){const d=newAuxiliaryProject();d.name='Test project';d.stationName='本站';d.acquisitionMode='collect';d.sources[0].protocolId='iec104';return d;}
test('real preparation preserves source and file identity and only uses a unique configured node',async()=>{
 const d=draft(),source=d.sources[0];source.files=[{id:'file-1',name:'data.csv',format:'csv',size:10,needsReselect:false}];
 const saved={fileId:'file-1',name:'data.csv',format:'csv',size:10,sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{}};
 const options={projectId:'p1',draft:d,rawFiles:new Map(),summary:{sources:[{files:[saved]}],drawings:[]},identitySeed:'seed-1'};
 const input=await prepareAuxiliaryInput({...options,nodeIds:['node-1']});assert.equal(input.sources[0].channelId,source.id);assert.equal(input.sources[0].nodeId,'node-1');assert.equal(input.sources[0].remoteAddress,'');assert.equal(input.sources[0].commonAddress,0);assert.equal(input.sources[0].files[0].contentBase64,undefined);
 assert.equal((await prepareAuxiliaryInput({...options,nodeIds:['node-1','node-2']})).sources[0].nodeId,'');
 d.acquisitionMode='collect_and_forward';d.targets=[newForwardingTarget()];d.targets[0].protocolId='udp-sender';d.targets[0].connections['udp-sender'].port='9000';
 await assert.rejects(prepareAuxiliaryInput(options),/非 IEC104 采集或转发配置/);
 d.acquisitionMode='collect';await assert.rejects(prepareAuxiliaryInput(options),/非 IEC104 采集或转发配置/);
 assert.equal(d.targets[0].connections['udp-sender'].port,'9000');
});
test('saved metadata must match the original reference; raw replacement keeps file ID',async()=>{
 const d=draft();d.drawings=[{id:'pdf-1',name:'drawing.pdf',format:'pdf',size:100,needsReselect:false}];const raw={name:'drawing.pdf',size:100};
 const options={projectId:'p1',draft:d,rawFiles:new Map([['pdf-1',raw]]),identitySeed:'seed-1',readFile:async()=>({fileId:'temporary-id',name:'drawing.pdf',format:'pdf',sha256:'a'.repeat(64),contentBase64:'new'})};
 const input=await prepareAuxiliaryInput(options);assert.equal(input.drawings[0].fileId,'pdf-1');assert.equal(input.drawings[0].contentBase64,'new');
 await assert.rejects(prepareAuxiliaryInput({...options,rawFiles:new Map()}),/重新选择/);
});
test('server summary restores creation purpose, selected protocol details and file references',()=>{
 const d=draft(),s=d.sources[0];const summary={auxiliaryDraft:{stationName:'本站',acquisitionMode:'collect',forwardingTargets:[]},sources:[{channelId:s.id,name:s.name,protocolId:'modbus-tcp',nodeId:'',remoteAddress:'192.0.2.1',port:502,commonAddress:0,stationTimeZone:'UTC',protocolOptions:{unitId:'0',byteOrder:'ABCD'},files:[]}],drawings:[]};
 const restored=draftFromAuxiliarySetup(summary,'Test project');assert.equal(restored.sources[0].id,s.id);assert.equal(restored.sources[0].connections['modbus-tcp'].unitId,'0');assert.equal(restored.acquisitionMode,'collect');
});
test('XLS 工作表、表头和名称列随草稿往返，不改变文件身份',async()=>{
 const d=draft(),s=d.sources[0];s.files=[{id:'file-1',name:'legacy.xls',format:'xls',size:100,needsReselect:false,sheetName:'遥信',headerRow:2,mapping:{name:3}}];
 const old={fileId:'file-1',name:'legacy.xls',format:'xls',size:100,sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{}};
 const input=await prepareAuxiliaryInput({projectId:'p1',draft:d,rawFiles:new Map(),summary:{sources:[{files:[old]}],drawings:[]},identitySeed:'seed-1'});
 assert.equal(input.sources[0].files[0].sheetName,'遥信');assert.equal(input.sources[0].files[0].headerRow,2);assert.deepEqual(input.sources[0].files[0].mapping,{name:3});
 const restored=draftFromAuxiliarySetup({...input,auxiliaryDraft:{...input.auxiliaryDraft,forwardingTargets:[]}},'Test');assert.equal(restored.sources[0].files[0].id,'file-1');assert.deepEqual(restored.sources[0].files[0].mapping,{name:3});
});

test('旧非104来源和隐藏的转发目标阻止快捷写入，原数据保留',async()=>{
 const d=draft(),base={projectId:'p1',draft:d,rawFiles:new Map(),identitySeed:'seed-1'};
 for(const summary of [{auxiliaryDraft:{acquisitionMode:'collect',forwardingTargets:[]},sources:[{protocolId:'iec61850',files:[]}],drawings:[]},{auxiliaryDraft:{acquisitionMode:'collect',forwardingTargets:[{targetId:'t1'}]},sources:[],drawings:[]}]){
  const original=structuredClone(summary);await assert.rejects(prepareAuxiliaryInput({...base,summary}),/非 IEC104 采集或转发配置/);assert.deepEqual(summary,original);
 }
});

test('辅控新点表自动识别多工作表并随草稿往返，显式设置保持',async()=>{
 const d=draft(),source=d.sources[0];source.files=[{id:'f',name:'points.xlsx',format:'xlsx',size:10,needsReselect:false}];
 const saved={fileId:'f',name:'points.xlsx',format:'xlsx',size:10,sha256:'a'.repeat(64),sheetName:'',headerRow:1,mapping:{},defaults:{}};
 const input=await prepareAuxiliaryInput({projectId:'p',draft:d,rawFiles:new Map(),summary:{sources:[{files:[saved]}],drawings:[]},identitySeed:'seed'});
 assert.equal(input.sources[0].files[0].autoRecognize,true);
 const restored=draftFromAuxiliarySetup({...input,auxiliaryDraft:{...input.auxiliaryDraft,forwardingTargets:[]}});assert.equal(restored.sources[0].files[0].autoRecognize,true);
 restored.sources[0].files[0].autoRecognize=false;restored.sources[0].files[0].sheetName='遥信';
 const explicit=await prepareAuxiliaryInput({projectId:'p',draft:restored,rawFiles:new Map(),summary:input,identitySeed:'seed'});assert.equal(explicit.sources[0].files[0].autoRecognize,false);assert.equal(explicit.sources[0].files[0].sheetName,'遥信');
});

test('auxiliary modelling reuses shared acquisition identities, defaults and file references',async()=>{
 const summary={schemaVersion:1,projectId:'p',scheme:'auxiliary',sources:[{channelId:'c',name:'采集通道',protocolId:'iec104',nodeId:'n',remoteAddress:'192.0.2.1',port:2404,commonAddress:1,stationTimeZone:'Asia/Shanghai',category:'general',equipmentCode:'saved-device',files:[{fileId:'f',name:'p.csv',format:'csv',size:10,sha256:'a'.repeat(64),headerRow:1,mapping:{},ioaStart:12}]}],drawings:[],resolutions:{'point.p.name':'keep_manual'},historyRecordingEnabled:false,stateDefaults:{schemaVersion:1,rules:[]},generated:{points:{}},generatedTemplateVersion:1};
 const original=structuredClone(summary),draft=draftFromAuxiliarySetup(summary,'当前工程');draft.stationName='本站';
 const input=await prepareAuxiliaryInput({projectId:'p',draft,rawFiles:new Map(),summary,identitySeed:'seed',nodeIds:['n']});
 assert.equal(input.sources[0].channelId,'c');assert.equal(input.sources[0].equipmentCode,'saved-device');assert.equal(input.sources[0].files[0].fileId,'f');assert.equal(input.sources[0].files[0].ioaStart,12);
 assert.deepEqual(input.resolutions,summary.resolutions);assert.deepEqual(input.stateDefaults,summary.stateDefaults);assert.equal(input.historyRecordingEnabled,false);assert.equal(input.generatedTemplateVersion,undefined);assert.equal(input.generated,undefined);assert.deepEqual(summary,original);
});
