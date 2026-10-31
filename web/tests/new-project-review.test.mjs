import {test} from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {newAuxiliaryProject,newAcquisitionSource,newForwardingTarget,newProjectIssues,reviewFileMetadata,mergeReviewFiles,serializeNewProject,restoreNewProject,activeForwardingTargets} from '../features/auxiliary/engineering/new-project-model.mjs';
globalThis.crypto ||= webcrypto;
const initial=()=>{const d=newAuxiliaryProject();d.name='单站辅控工程';d.stationName='本站';d.acquisitionMode='collect';return d;};
test('TXT point-table metadata survives a draft round trip and still requires selecting the original file',()=>{
 const d=initial();d.sources[0].files=[reviewFileMetadata({name:'points.TXT',size:20})];
 const restored=restoreNewProject(serializeNewProject(d));assert.equal(restored.sources[0].files[0].format,'txt');assert.equal(restored.sources[0].files[0].needsReselect,true);
});
test('unselected protocol blocks import, missing connection parameters defer to publication',()=>{
 const d=initial();assert.equal(d.sources[0].protocolId,'iec104');d.sources[0].protocolId='';assert.ok(newProjectIssues(d).some(i=>i.phase==='draft'&&i.path.endsWith('.protocolId')));
 d.sources[0].protocolId='iec104';const issues=newProjectIssues(d);assert.equal(issues.filter(i=>i.phase==='draft').length,0);
 assert.ok(issues.some(i=>i.path.endsWith('.host')&&i.phase==='publish'));assert.ok(issues.some(i=>i.path.endsWith('.files')&&i.phase==='generate'));
 d.sources[0].connections.iec104.host='192.168.1.1:2404';assert.ok(newProjectIssues(d).some(i=>i.phase==='draft'&&i.path.endsWith('.host')));
});
test('each source requires its own protocol and preserves protocol-specific parameters',()=>{
 const d=initial();d.sources.push(newAcquisitionSource(2));assert.equal(d.sources[1].protocolId,'iec104');d.sources[1].protocolId='';d.sources[0].protocolId='iec104';d.sources[0].connections.iec104.commonAddress='2';
 assert.ok(newProjectIssues(d).some(i=>i.path===`source.${d.sources[1].id}.protocolId`&&i.phase==='draft'));
 d.sources[0].protocolId='modbus-tcp';d.sources[0].connections['modbus-tcp'].unitId='0';assert.equal(newProjectIssues(d).some(i=>i.path.endsWith('.unitId')),false);
 d.sources[0].protocolId='iec104';assert.equal(d.sources[0].connections.iec104.commonAddress,'2');assert.equal(d.sources[0].connections['modbus-tcp'].unitId,'0');
});
test('collect-only mode excludes saved forwarding targets without destroying their draft',()=>{
 const d=initial();const t=newForwardingTarget();t.protocolId='udp-sender';t.connections['udp-sender'].host='192.0.2.10';d.targets.push(t);
 assert.deepEqual(activeForwardingTargets(d),[]);assert.equal(newProjectIssues(d).some(i=>i.path.startsWith('target.')),false);
 d.acquisitionMode='collect_and_forward';assert.equal(activeForwardingTargets(d).length,1);assert.ok(newProjectIssues(d).some(i=>i.path.endsWith('.port')&&i.phase==='publish'));
 assert.equal(restoreNewProject(serializeNewProject(d)).targets[0].connections['udp-sender'].host,'192.0.2.10');
});
test('unknown protocol requires a name rather than silently becoming IEC104',()=>{
 const d=initial();d.sources[0].protocolId='other';assert.ok(newProjectIssues(d).some(i=>i.path.endsWith('.protocolName')));
 d.sources[0].connections.other.name='厂家协议';assert.equal(newProjectIssues(d).some(i=>i.path.endsWith('.protocolName')),false);
 assert.ok(newProjectIssues(d).some(i=>i.path.endsWith('.protocolId')&&i.phase==='publish'));
});
test('saved node identifiers retain their references but never substitute for deployment verification',()=>{
 const d=initial();d.sources[0].protocolId='iec104';d.sources[0].nodeId='previous-node';
 d.acquisitionMode='collect_and_forward';d.targets=[newForwardingTarget()];d.targets[0].protocolId='udp-sender';d.targets[0].nodeId='previous-node';
 const restored=restoreNewProject(serializeNewProject(d));
 assert.equal(restored.sources[0].nodeId,'previous-node');assert.equal(restored.targets[0].nodeId,'previous-node');
 const nodeIssues=newProjectIssues(restored).filter(i=>i.path.endsWith('.nodeId'));
 assert.equal(nodeIssues.length,2);assert.ok(nodeIssues.every(i=>i.phase==='publish'&&i.message.includes('待部署核验')));
 restored.sources[0].nodeId='';const issues=newProjectIssues(restored);
 assert.ok(issues.some(i=>i.path===`source.${restored.sources[0].id}.nodeId`&&i.phase==='publish'));
 assert.equal(issues.some(i=>i.phase==='draft'&&i.path.endsWith('.nodeId')),false);
});
test('file metadata respects format and size boundaries; restored files require reselection',()=>{
 const d=initial(),file=reviewFileMetadata({name:'point.xlsx',size:200});d.sources[0].protocolId='iec104';d.sources[0].files.push(file);d.drawings.push(reviewFileMetadata({name:'plan.pdf',size:110*1024*1024},true));
 const before=structuredClone(d),restored=restoreNewProject(serializeNewProject(d));assert.deepEqual(d,before);assert.equal(restored.sources[0].files[0].needsReselect,true);assert.equal(restored.drawings[0].needsReselect,true);
 assert.ok(newProjectIssues(restored).some(i=>i.phase==='generate'&&i.path.endsWith('.files')));
 const legacy=reviewFileMetadata({name:'point.XLS',size:200});d.sources[0].files.push(legacy);assert.equal(restoreNewProject(serializeNewProject(d)).sources[0].files[1].format,'xls');
 assert.throws(()=>reviewFileMetadata({name:'point.rcd',size:200}),/CSV/);assert.throws(()=>reviewFileMetadata({name:'point.xlsx',size:2*1024*1024+1}),/2 MiB/);
 assert.throws(()=>reviewFileMetadata({name:'plan.pdf',size:128*1024*1024+1},true),/128/);
});
test('malformed review copies are rejected rather than crashing the wizard',()=>{
 assert.equal(restoreNewProject('{'),null);const d=initial();delete d.sources[0].connections.other.name;assert.equal(restoreNewProject(JSON.stringify(d)),null);
 const duplicate=initial();duplicate.sources.push(structuredClone(duplicate.sources[0]));assert.equal(restoreNewProject(JSON.stringify(duplicate)),null);
 const oversized=initial();oversized.sources[0].files=[{id:'file-1',name:'large.xlsx',format:'xlsx',size:3*1024*1024}];assert.equal(restoreNewProject(JSON.stringify(oversized)),null);
});

test('reselecting a restored file resolves its pending state and retains its reference',()=>{
 const d=initial();d.sources[0].protocolId='iec104';d.sources[0].files=[reviewFileMetadata({name:'point.xlsx',size:200})];d.drawings=[reviewFileMetadata({name:'plan.pdf',size:500},true)];
 const restored=restoreNewProject(serializeNewProject(d)),originalId=restored.sources[0].files[0].id;
 assert.ok(newProjectIssues(restored).some(i=>i.path==='drawings'&&i.phase==='generate'));
 restored.sources[0].files=mergeReviewFiles(restored.sources[0].files,[reviewFileMetadata({name:'point.xlsx',size:210})]);
 restored.drawings=mergeReviewFiles(restored.drawings,[reviewFileMetadata({name:'plan.pdf',size:510},true)]);
 assert.equal(restored.sources[0].files.length,1);assert.equal(restored.sources[0].files[0].id,originalId);assert.equal(restored.sources[0].files[0].needsReselect,false);
 assert.equal(newProjectIssues(restored).filter(i=>i.phase==='generate').length,0);
});
