import {test} from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {prepareAuxiliaryInput,draftFromAuxiliarySetup} from '../src/engineering/auxiliary-creation.mjs';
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
 const withTarget=await prepareAuxiliaryInput(options);assert.equal(withTarget.auxiliaryDraft.forwardingTargets[0].port,9000);
 d.acquisitionMode='collect';assert.equal((await prepareAuxiliaryInput(options)).auxiliaryDraft.forwardingTargets.length,0);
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
