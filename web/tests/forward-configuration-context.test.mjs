import test from 'node:test';
import assert from 'node:assert/strict';
import {runtimeChannelReference, resolveDraftChannel} from '../forward/src/features/management/configurationContext.mjs';

test('runtime references follow service roles and preserve stable string IDs', () => {
  for (const [role, number, section] of [['client',0,'acquisition'],['server',1,'forwarding'],['sender',2,'forwarding'],['receiver',3,'acquisition']]) {
    assert.deepEqual(runtimeChannelReference({id:'9007199254740993',role,password:'not copied'},'status'),{from:'status',id:'9007199254740993',role:number,section});
  }
  assert.equal(runtimeChannelReference({id:'x',role:'unknown'},'status'),null);
  assert.equal(runtimeChannelReference({id:'x',role:'client'},'https://elsewhere'),null);
  assert.equal(runtimeChannelReference({id:12,role:'client'},'acquisition'),null);
});
test('draft lookup does not match by name or replace draft with runtime settings', () => {
  const reference=runtimeChannelReference({id:'target',role:'server'},'forwarding');
  const project={schemaVersion:6,channels:[{id:'other',name:'target',role:1},{id:'target',name:'已改名',role:1,config:{port:2405}}],extension:{keep:true}};
  const text=JSON.stringify(project);
  const found=resolveDraftChannel(text,reference);
  assert.equal(found.status,'ready');assert.equal(found.channel.config.port,2405);assert.equal(found.channel.name,'已改名');
  assert.equal(JSON.stringify(project),text);
  assert.equal(resolveDraftChannel(JSON.stringify({...project,channels:[project.channels[0]]}),reference).status,'missing');
});
test('duplicate IDs, changed roles and invalid drafts cannot auto-select a channel', () => {
  const reference=runtimeChannelReference({id:'target',role:'server'},'status');
  for (const [channels,status] of [[[{id:'target',role:0}],'changed'],[[{id:'target',role:1},{id:'target',role:0}],'ambiguous']])
    assert.equal(resolveDraftChannel(JSON.stringify({schemaVersion:6,channels}),reference).status,status);
  assert.equal(resolveDraftChannel('{',reference).status,'unavailable');
  assert.equal(resolveDraftChannel('{"schemaVersion":5,"channels":[]}',reference).status,'unavailable');
});
