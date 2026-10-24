'use strict';
const test=require('node:test'),assert=require('node:assert/strict');
const {testHelpers}=require('./cross-project.cjs');
function data(){
 const original={equipmentId:'source-equipment',name:'source',category:'breaker',code:'E1-QF',stationId:'source-station',areaId:'',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[],projectTemplate:{schemaVersion:1,templateId:'source-template',versionId:'a'.repeat(64),slots:[],attributes:[]}};
 const runtime=structuredClone(original);delete runtime.projectTemplate;
 const sourceDraft={directory:{equipment:[original]}},exported={sourceTemplateId:'source-template',versionId:'a'.repeat(64),sourceDraft,sourceDraftAfter:structuredClone(sourceDraft)};
 const published={projectId:'default-project',revisionId:'loop-revision',directory:{equipment:[runtime]}};
 return {published,exported};
}
test('published source validation uses only its current published endpoint and checks the original fixed definition',async()=>{
 const {published,exported}=data(),reads=[],context={request:{get:async url=>{reads.push(url);assert.equal(new URL(url).pathname,'/api/v1/equipment/published');return {status:()=>200,json:async()=>published,text:async()=>JSON.stringify(published)};}}};
 const proof=await testHelpers.verifyPublishedSource(context,'https://127.0.0.1',published,exported);
 assert.equal(reads.length,1);assert.deepEqual(proof.after,published);assert.equal(proof.pin.templateId,exported.sourceTemplateId);assert.ok(proof.frozenFields.includes('pointBindings'));
});
test('source export side effects, changed pins and changed runtime fields fail without reopening its draft',async()=>{
 for(const fault of ['export','pin','runtime']){
  const {published,exported}=data(),changed=structuredClone(published);let reads=0;
  if(fault==='export')exported.sourceDraftAfter.directory.equipment[0].name='edited';
  if(fault==='pin'){exported.versionId='b'.repeat(64);}
  if(fault==='runtime')changed.directory.equipment[0].pointBindings=[{pointId:'unexpected'}];
  const context={request:{get:async url=>{reads++;assert.equal(new URL(url).pathname,'/api/v1/equipment/published');return {status:()=>200,json:async()=>changed,text:async()=>JSON.stringify(changed)};}}};
  await assert.rejects(testHelpers.verifyPublishedSource(context,'https://127.0.0.1',published,exported));assert.ok(reads<=1);
 }
});
