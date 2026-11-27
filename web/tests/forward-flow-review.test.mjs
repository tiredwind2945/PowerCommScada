import {test} from 'node:test';
import assert from 'node:assert/strict';
import {readMappingReview,mappingRows,mappingCsv} from '../features/forwarding/forward-mapping-review.mjs';
import {createDestination,createMapping} from '../features/forwarding/model.mjs';
import {validateRuntime} from '../features/forwarding/runtime-model.mjs';
const context={projectId:'project',revisionId:'draft',csrfToken:'test'};
function fixture(change=false) {
  const d=createDestination('udpSender','node');d.destinationId='destination';d.enabled=true;
  const point={id:'point',name:'=SUM(A1)',type:'analog',unit:'V',sourceStatus:'active',inputs:[{bindingId:'binding',channelId:'channel',nodeId:'node',enabled:true,ioa:42,typeId:13}]};
  const m=createMapping(d,point);m.mappingId='mapping';m.enabled=true;
  let reads=0;
  const fetcher=async url=>{
    const path=new URL(url,'http://local').pathname;
    let body;
    if(path==='/api/v1/forwarding/draft')body={schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:change&&++reads>1?'3':'2',configurationRowVersion:'1',contentSha256:'a'.repeat(64),configuration:{schemaVersion:2,projectId:'project',destinations:[d],mappings:[m],iec104Ranges:[]}};
    else if(path==='/api/v1/draft-channels/list')body={schemaVersion:'1',projectId:'project',revisionId:'draft',revisionRowVersion:'2',channels:[{channelId:'channel',nodeId:'node',rowVersion:'1',role:'acquisition',protocolId:'iec104',enabled:true,iec104Client:{remoteAddress:'127.0.0.1',port:2404,commonAddress:3}}],nextAfterChannelId:null};
    else body={schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'2',nodes:[{nodeId:'node'}],points:[{pointId:point.id,name:point.name,type:point.type,unit:point.unit,sourceStatus:'active',sources:point.inputs}],nextAfterPointId:''};
    return {ok:true,json:async()=>body};
  };
  return fetcher;
}
test('full saved mapping can be reloaded without transient generation evidence and exports safely',async()=>{
  const review=await readMappingReview(context,'2',undefined,fixture());
  const rows=mappingRows(review);assert.equal(rows.length,1);assert.match(rows[0][2],/127.0.0.1:2404.*CA 3.*IOA 42/);assert.equal(rows[0][5],'point');
  assert.match(mappingCsv(review),/"'=SUM\(A1\)"/);
  review.points.push({id:'unmapped',name:'未转发',inputs:[],sourceStatus:'unbound'});assert.equal(mappingRows(review)[1][8],'未配置映射');
});
test('MMS mapping review shows the object reference and defaults to an untimed 104 measurement',async()=>{
  const review=await readMappingReview(context,'2',undefined,fixture());
  const reference='IED1/S1/LD0/MMXU1$MX$A$phsA$cVal$mag$f';
  const point=review.points[0];
  point.inputs=[{bindingId:'binding',channelId:'mms',nodeId:'node',enabled:true,protocol:'iec61850',reference,mmsType:'analog'}];
  const mapping=createMapping(createDestination('iec104Server','node'),point);
  assert.equal(mapping.iec104Address.typeId,13);
  assert.equal(mappingRows(review)[0][2],'mms / MMS '+reference);
});
test('a draft change during full mapping read rejects the entire review',async()=>{
  await assert.rejects(readMappingReview(context,'2',undefined,fixture(true)),error=>error.configurationIssue===true&&/变化/.test(error.message));
});
test('runtime telemetry must belong to the published version and fresh node scope',()=>{
  const value={schemaVersion:1,projectId:'project',revisionId:'live',nodes:[{nodeId:'node',outputs:[],observation:{status:'current',validForMillis:5000,evidence:{nodeId:'node',projectId:'project',configRevision:'live'},runtimeStatistics:[]}}]};
  assert.equal(validateRuntime(value,'project','live'),value);
  assert.throws(()=>validateRuntime(value,'project','other'),/版本/);
  value.nodes[0].observation.evidence.nodeId='other';assert.throws(()=>validateRuntime(value,'project','live'),/核验/);
  value.nodes[0].observation.status='unknown';value.nodes[0].observation.validForMillis=0;assert.equal(validateRuntime(value,'project','live'),value);
});
