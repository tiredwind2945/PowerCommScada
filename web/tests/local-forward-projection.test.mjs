import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {localChannelsForEngineering,applyLocalChannelEdits} from '../features/project/local-forward-projection.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const config={schemaVersion:1,channels:[{id:'c1',name:'A',enabled:true,protocol:'iec104',address:'192.0.2.1',port:2404,commonAddress:1,timeZone:'UTC',reconnectIntervalMs:1000}],points:[{id:'p1',channelId:'c1',name:'P',type:'single_point',address:1,typeId:1}],destinations:[{id:'d1'}],mappings:[{id:'m1',pointId:'p1',destinationId:'d1'}]};
test('original view receives channel settings and a transient point-count marker',()=>{
 const [source]=localChannelsForEngineering(config);assert.equal(source.channelId,'c1');assert.equal(source.remoteAddress,'192.0.2.1');assert.equal(source.files[0].name,'已保存点表（1 点）');assert.equal(source.files[0].localNormalized,true);
});
test('channel editing keeps points, mappings and extra protocol settings',()=>{
 const sources=localChannelsForEngineering(config);sources[0].remoteAddress='192.0.2.2';
 const changed=applyLocalChannelEdits(config,sources);assert.equal(changed.channels[0].address,'192.0.2.2');assert.equal(changed.channels[0].reconnectIntervalMs,1000);assert.deepEqual(changed.points,config.points);assert.deepEqual(changed.mappings,config.mappings);assert.equal(config.channels[0].address,'192.0.2.1');assert.equal('files' in changed.channels[0],false);
});
test('channel deletion refuses to discard an existing forwarding mapping',()=>{
 assert.throws(()=>applyLocalChannelEdits(config,[]),/转发映射/);
 const noMappings={...config,mappings:[]};const updated=applyLocalChannelEdits(noMappings,[]);assert.deepEqual(updated.points,[]);assert.deepEqual(updated.channels,[]);
});
test('duplicate channel identities are rejected',()=>{
 const sources=localChannelsForEngineering(config);assert.throws(()=>applyLocalChannelEdits(config,[sources[0],sources[0]]),/标识无效或重复/);
});

test('removing or replacing a point table cannot silently keep the old points',()=>{
 const sources=localChannelsForEngineering(config);sources[0].files=[];assert.throws(()=>applyLocalChannelEdits(config,sources),/点表已移除或替换/);
});
