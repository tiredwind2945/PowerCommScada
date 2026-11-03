import test from 'node:test';
import assert from 'node:assert/strict';
import {createStagingClient,validateStagingTask} from '../features/project/staging-client.mjs';
const scope={projectId:'p',revisionId:'r',actorUserId:'u',taskId:'t'};
const task=()=>({...scope,schemaVersion:1,recordType:'engineeringStaging',inspectionId:'i',inputSha256:'a'.repeat(64),setupRowVersion:'1',revisionRowVersion:'1',rowVersion:'5',state:'completed',fileIndex:1,afterSourceRow:0,afterPointId:'',rowCount:2,counts:{added:2,modified:0,unchanged:0,conflict:0,source_removed:0},generationEligible:false});
const row=n=>({schemaVersion:1,recordType:'engineeringStagedRow',projectId:'p',revisionId:'r',taskId:'t',sequence:n,pointId:'point-'+n,name:'Signal',status:'added',reason:'NEW',candidate:{name:'Signal'},current:null,generationEligible:false});
const response=()=>({schemaVersion:'1',projectId:'p',task:task(),rows:[row(1)],total:2,nextAfterRow:1});
const client=body=>createStagingClient({...scope,fetchImpl:async()=>({ok:true,status:200,json:async()=>body})});
test('task counters, ownership and versions cannot be mixed',()=>{
 assert.equal(validateStagingTask(task(),scope).rowCount,2);
 for(const patch of [{actorUserId:'x'},{generationEligible:true},{rowCount:1},{counts:{}},{rowVersion:'01'},{state:'purged'}])assert.throws(()=>validateStagingTask({...task(),...patch},scope));
});
test('page validates seek order, filter, terminal task and snapshot version',async()=>{
 assert.equal((await client(response()).page('t','5',{limit:1})).rows.length,1);
 for(const patch of [{nextAfterRow:2},{rows:[row(1),row(1)]},{total:3},{task:{...task(),rowVersion:'6'}},{task:{...task(),state:'parsing'}},{rows:[{...row(1),projectId:'other'}]}])await assert.rejects(client({...response(),...patch}).page('t','5',{limit:1}));
 await assert.rejects(client(response()).page('t','5',{limit:1,status:'conflict'}));
 await assert.rejects(client(response()).page('t','5',{limit:1,afterRow:1}));
});
test('unknown writes never automatically retry and paging is bounded at request',async()=>{
 const calls=[];const c=createStagingClient({...scope,csrfToken:'x',fetchImpl:async(url,options)=>{calls.push({url,options});throw Error('offline');}});
 await assert.rejects(c.step('t','4'));assert.equal(calls.length,1);assert.equal(JSON.parse(calls[0].options.body).expectedTaskRowVersion,'4');
 await assert.rejects(c.page('t','5',{text:'a%_',status:'added'}));assert.equal(new URL(calls[1].url,'http://local').searchParams.get('limit'),'50');
});

const plan=()=>({schemaVersion:1,taskRowVersion:'5',readyForGeneration:true,generationEligible:false,counts:{added:2,modified:0,kept:0,deleted:0,unresolved:0},pointCount:2,blockerCount:0,blockers:[],contentSha256:'b'.repeat(64),createdAt:'2026-11-03T00:00:00.000Z'});
test('review evidence cannot grant generation or survive task version mismatch',()=>{
 assert.equal(validateStagingTask({...task(),reviewPlan:plan()},scope).reviewPlan.readyForGeneration,true);
 for(const patch of [{generationEligible:true},{taskRowVersion:'4'},{blockerCount:1},{pointCount:3},{counts:{added:1,modified:0,kept:0,deleted:0,unresolved:0}},{approved:true}])assert.throws(()=>validateStagingTask({...task(),reviewPlan:{...plan(),...patch}},scope));
});
test('decision actor and version must match task; delete is restricted to removed source',async()=>{
 const d={schemaVersion:1,choice:'keep_current',ownerEquipmentId:'',actorUserId:'u',taskRowVersion:'5',decidedAt:'2026-11-03T00:00:00.000Z'};
 const body={...response(),rows:[{...row(1),decision:d}]};await client(body).page('t','5',{limit:1});
 for(const patch of [{actorUserId:'another'},{taskRowVersion:'6'},{choice:'delete'},{approved:true}])await assert.rejects(client({...body,rows:[{...row(1),decision:{...d,...patch}}]}).page('t','5',{limit:1}));
});
test('review and decision writes use original CAS once and owners remain bound to task',async()=>{
 const calls=[];const c=createStagingClient({...scope,csrfToken:'x',fetchImpl:async(url,options)=>{calls.push({url,options});throw Error('offline');}});
 await assert.rejects(c.decide('t','5','point-1','keep_current','device-1'));await assert.rejects(c.review('t','5'));assert.equal(calls.length,2);assert.equal(JSON.parse(calls[0].options.body).ownerEquipmentId,'device-1');assert.equal(JSON.parse(calls[1].options.body).expectedTaskRowVersion,'5');
 const body={schemaVersion:'1',projectId:'p',task:task(),owners:[{equipmentId:'e',name:'Device',stationName:'Station',areaName:''}]};assert.equal((await client(body).owners('t','5')).length,1);await assert.rejects(client(body).owners('t','4'));await assert.rejects(client({...body,owners:[...body.owners,...body.owners]}).owners('t','5'));
});

test('preparation freezes plan version, validates progress and never retries unknown writes',async()=>{
 const prep={schemaVersion:1,state:'preparing',planTaskRowVersion:'5',planContentSha256:'b'.repeat(64),sourceSha256:'c'.repeat(64),preparedSha256:'d'.repeat(64),afterRow:1,pointCount:1,startedAt:'2026-11-03T00:00:00.000Z'};
 const t={...task(),rowVersion:'6',reviewPlan:plan(),preparation:prep};assert.equal(validateStagingTask(t,scope).preparation.afterRow,1);
 for(const patch of [{afterRow:3},{pointCount:2},{state:'completed'},{planTaskRowVersion:'6'},{planContentSha256:'e'.repeat(64)},{sourceSha256:'invalid'}])assert.throws(()=>validateStagingTask({...t,preparation:{...prep,...patch}},scope));
 const complete={...t,preparation:{...prep,state:'completed',afterRow:2,pointCount:2,sourceSha256:'b'.repeat(64)}};assert.equal(validateStagingTask(complete,scope).preparation.state,'completed');
 let calls=0;const c=createStagingClient({...scope,csrfToken:'x',fetchImpl:async(url,options)=>{++calls;assert(url.includes('/staging/prepare?'));assert.equal(JSON.parse(options.body).expectedTaskRowVersion,'6');throw Error('offline');}});await assert.rejects(c.prepare('t','6'));assert.equal(calls,1);
 await assert.rejects(client({...response(),task:t}).page('t','6',{limit:1})); // progress cannot outrun row materialization
});

test('whole preparation verification binds receipt to original task and never retries unknown writes',async()=>{
 const now=new Date().toISOString(),p=plan(),base={...task(),rowVersion:'7',reviewPlan:p,updatedAt:now};
 base.preparation={schemaVersion:1,state:'completed',planTaskRowVersion:p.taskRowVersion,planContentSha256:p.contentSha256,sourceSha256:p.contentSha256,preparedSha256:'d'.repeat(64),afterRow:base.rowCount,pointCount:p.pointCount,startedAt:now};
 const receipt={schemaVersion:1,verifiedTaskRowVersion:'7',planTaskRowVersion:p.taskRowVersion,rowCount:base.rowCount,pointCount:p.pointCount,draftCommitted:false,verifiedAt:now,sourceSha256:p.contentSha256,preparedSha256:'d'.repeat(64),structureSha256:'e'.repeat(64),assignmentsSha256:'f'.repeat(64)};
 const t={...base,verification:receipt};assert.equal(validateStagingTask(t,scope).verification.draftCommitted,false);
 for(const patch of [{draftCommitted:true},{verifiedTaskRowVersion:'6'},{rowCount:99},{pointCount:99},{sourceSha256:'a'.repeat(64)},{preparedSha256:'b'.repeat(64)},{assignmentsSha256:'invalid'},{verifiedAt:'2000-01-01T00:00:00.000Z'}])assert.throws(()=>validateStagingTask({...t,verification:{...receipt,...patch}},scope));
 assert.throws(()=>validateStagingTask({...t,preparation:undefined},scope));
 let calls=0;const client=createStagingClient({...scope,csrfToken:'csrf',fetchImpl:async(url,options)=>{calls++;assert(url.includes('/staging/verify?'));assert.equal(JSON.parse(options.body).expectedTaskRowVersion,'6');return new Response(JSON.stringify({message:'unknown'}),{status:503,headers:{'content-type':'application/json'}});}});
 await assert.rejects(client.verify('t','6'));assert.equal(calls,1);
});

test('commit receipt survives candidate purge and unknown writes are never resent',async()=>{
 const now='2026-11-03T01:00:00.000Z',p=plan(),t={...task(),rowVersion:'8',createdAt:now,updatedAt:now,reviewPlan:p};
 t.preparation={schemaVersion:1,state:'completed',planTaskRowVersion:'5',planContentSha256:p.contentSha256,sourceSha256:p.contentSha256,preparedSha256:'d'.repeat(64),afterRow:2,pointCount:2,startedAt:now};
 t.verification={schemaVersion:1,verifiedTaskRowVersion:'7',planTaskRowVersion:'5',rowCount:2,pointCount:2,draftCommitted:false,verifiedAt:now,sourceSha256:p.contentSha256,preparedSha256:'d'.repeat(64),structureSha256:'e'.repeat(64),assignmentsSha256:'f'.repeat(64)};
 t.commit={schemaVersion:1,taskRowVersion:'8',setupRowVersion:'2',revisionRowVersion:'2',preparedSha256:'d'.repeat(64),committedAt:now};
 assert.equal(validateStagingTask(t,scope).commit.revisionRowVersion,'2');
 for(const patch of [{taskRowVersion:'9'},{revisionRowVersion:'1'},{preparedSha256:'e'.repeat(64)},{committedAt:'bad'},{published:true}])assert.throws(()=>validateStagingTask({...t,commit:{...t.commit,...patch}},scope));
 const purged={...t,rowVersion:'9',state:'purged',rowCount:0,counts:{added:0,modified:0,unchanged:0,conflict:0,source_removed:0}};delete purged.preparation;delete purged.verification;delete purged.reviewPlan;assert.equal(validateStagingTask(purged,scope).commit.taskRowVersion,'8');
 let calls=0;const c=createStagingClient({...scope,fetchImpl:async(url,options)=>{calls++;assert(url.includes('/staging/commit?'));assert.equal(JSON.parse(options.body).expectedTaskRowVersion,'7');throw Error('lost response');}});await assert.rejects(c.commit('t','7'));assert.equal(calls,1);
});
