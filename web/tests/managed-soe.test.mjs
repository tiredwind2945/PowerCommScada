import test from 'node:test';
import assert from 'node:assert/strict';
import {confirmedBackfill,eventInstant,eventInstantMillis,managedSoeIncidents} from '../features/identity/managed-soe.mjs';
const pointChannels=[{nodeId:'node-a',channelId:'input',name:'进线采集'}];
const center=(n,phase,at,change={})=>({auditId:String(n),projectId:'p',moduleId:'integration.forward',action:'forward.connection.observed',
  subjectType:'node',subjectId:'node-a',occurredAt:new Date(at).toISOString(),context:{sourceId:'center-boot',configRevision:'r',requestId:`epoch:${n}`},
  details:{nodeId:'node-a',phase},...change});
const source=(n,phase,at,change={})=>({auditId:String(n),projectId:'p',moduleId:'integration.forward.protocol',action:phase==='running'?'protocol.event.observed':'protocol.event.problem',
  subjectType:'channel',subjectId:'input',occurredAt:new Date(at).toISOString(),context:{configRevision:'r'},details:{nodeId:'node-a',phase,sourceBootId:'forward-boot',protocolEventKind:'channel',protocol:'iec104'},...change});
test('device and center evidence stay separate and unauthorized projects/channels are not folded in',()=>{
  const rows=managedSoeIncidents([
    center(3,'connected',2000),source(4,'running',2500),center(1,'disconnected',1100),source(2,'disconnected',1300),
    center(5,'disconnected',3000,{projectId:'other'}),source(6,'disconnected',3100,{subjectId:'output'}),
  ],'p',pointChannels);
  assert.deepEqual(rows.map(x=>[x.kind,x.name,x.start,x.end]),[['source','进线采集',1300,2500],['center','进线采集',1100,2000]]);
});
test('recovery across a daemon restart or replaced configuration is not inferred',()=>{
  const rows=managedSoeIncidents([
    center(1,'disconnected',1000),center(2,'connected',2000,{context:{sourceId:'new-boot',configRevision:'r',requestId:'epoch:2'}}),
    source(3,'disconnected',1100),source(4,'running',2100,{context:{configRevision:'new'}}),
  ],'p',pointChannels);
  assert.equal(rows.length,2);assert.ok(rows.every(x=>x.end===null));
});
test('only an actual center ingress receipt after reconnect for a matching in-window event proves backfill',()=>{
  const [window]=managedSoeIncidents([center(1,'disconnected',1000),center(2,'connected',2000)],'p',pointChannels);
  const sample={nodeId:'node-a',event:{origin:'live',receivedTime:eventInstant(1500)},centerIngestedAt:eventInstant(2100)};
  assert.equal(confirmedBackfill(sample,window),true);
  for(const bad of [{...sample,nodeId:'node-b'},{...sample,centerIngestedAt:null},
    {...sample,centerIngestedAt:eventInstant(1800)},{...sample,event:{receivedTime:eventInstant(2000)}}])
    assert.equal(confirmedBackfill(bad,window),false);
  assert.equal(confirmedBackfill(sample,{...window,end:null}),false);
  assert.equal(confirmedBackfill(sample,{...window,kind:'source'}),false);
  assert.equal(eventInstantMillis(eventInstant(7123)),7123);
});
