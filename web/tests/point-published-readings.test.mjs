import test from 'node:test';
import assert from 'node:assert/strict';
import {resolvePublishedPoints,loadPublishedReadings} from '../features/points/published-readings.mjs';

const meta=(pointId,extra={})=>({pointId,valueKind:'analog',unit:'kV',metadataRevisionId:'published',metadataUnavailable:false,sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'node-1',channelId:'channel-1',bindingId:'binding-1',enabled:true}],...extra});
test('published readings resolve the authorized published source, not the changed draft input',async()=>{
  const requests=[],published=meta('p1');
  const client={async points(fields){requests.push(fields);return {points:[published],nextAfterPointId:null};},async pointSet(refs,revision,points){
    assert.deepEqual(refs,[{nodeId:'node-1',pointId:'p1'}]);assert.equal(revision,'published');assert.equal(points[0],published);
    return {points:[{pointId:'p1',nodeId:'node-1',availability:'current',state:{availability:'current',configRevision:'published',point:{value:{kind:'float64',value:12.5},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},receivedTime:{seconds:'0',nanos:0}}}}]};
  }};
  const points=[{id:'p1',type:'analog',unit:'V',inputs:[{channelId:'new-draft-channel'}]}];
  const metadata=await resolvePublishedPoints(client,{projectId:'p',revisionId:'published',points});
  const readings=await loadPublishedReadings(client,{revisionId:'published',metadata});
  assert.equal(requests[0].expectedActiveRevisionId,'published');assert.equal(readings.p1.value,'12.5');assert.equal(readings.p1.unit,'kV');assert.equal(readings.p1.status,'当前有效');
});
test('sparse pages use exact lookups, omit type mismatches and do not show old-revision values',async()=>{
  const calls=[];const client={async points(fields){calls.push(fields);return fields.exactPointId?{points:[meta(fields.exactPointId,{valueKind:fields.exactPointId==='p2'?'single_point':'analog'})],nextAfterPointId:null}:{points:[],nextAfterPointId:null};},async pointSet(refs){return {points:refs.map(ref=>({...ref,availability:'stale',state:{availability:'stale',configRevision:'old',point:{value:{kind:'float64',value:2},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},receivedTime:{seconds:'0',nanos:0}}}}))};}};
  const metadata=await resolvePublishedPoints(client,{projectId:'p',revisionId:'published',points:[{id:'p1',type:'analog'},{id:'p2',type:'analog'}]});
  assert.deepEqual(metadata.map(p=>p.pointId),['p1']);assert.equal(calls.filter(c=>c.exactPointId).length,2);
  const result=await loadPublishedReadings(client,{revisionId:'published',metadata});assert.equal(result.p1.value,'—');assert.equal(result.p1.status,'旧版本 / 待同步');assert.equal(result.p2,undefined);
});
