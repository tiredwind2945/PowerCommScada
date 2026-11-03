import test from 'node:test';
import assert from 'node:assert/strict';
import {createInspectionClient,validateInspectionTask} from '../features/project/inspection-client.mjs';
const scope={projectId:'p',revisionId:'r',actorUserId:'u',taskId:'t'};
const task=()=>({...scope,schemaVersion:1,recordType:'engineeringInspection',inputSha256:'a'.repeat(64),setupRowVersion:'1',revisionRowVersion:'1',rowVersion:'1',totalFiles:80,reports:[],rowCount:0,errorCount:0,state:'pending',generationEligible:false});
test('task responses cannot grant generation or mix actor, version and progress',()=>{
 assert.equal(validateInspectionTask(task(),scope).totalFiles,80);
 for(const patch of [{generationEligible:true},{actorUserId:'other'},{state:'completed'},{rowCount:100000},{rowVersion:'2'},{inputSha256:''}])assert.throws(()=>validateInspectionTask({...task(),...patch},scope));
});
test('uncertain task step is not retried; original task can be read separately',async()=>{
 const calls=[];const client=createInspectionClient({...scope,csrfToken:'x',fetchImpl:async(url,options)=>{calls.push({url,options});if(options.method==='POST')throw Error('network');return {ok:true,status:200,json:async()=>({schemaVersion:'1',projectId:'p',task:task()})};}});
 await assert.rejects(client.step('t','1'));assert.equal(calls.length,1);assert.equal(calls[0].options.method,'POST');
 assert.equal((await client.read('t')).rowVersion,'1');assert.equal(calls.length,2);
});

test('semantic phase is distinct from structural completion and legacy tasks',()=>{
 const report={fileId:'f',channelId:'c',name:'f.csv',rows:1,errorCount:0,complete:true,issues:[]};
 const pending={...task(),totalFiles:1,reports:[report],rowCount:1,rowVersion:'2',validation:{profile:'iec104-input-v1',completed:false}};
 assert.equal(validateInspectionTask(pending,scope).state,'pending');
 const complete={...pending,state:'completed',rowVersion:'3',validation:{profile:'iec104-input-v1',completed:true}};
 assert.equal(validateInspectionTask(complete,scope).validation.completed,true);
 for(const patch of [{rowVersion:'2'},{state:'pending'},{validation:{profile:'other',completed:true}},{validation:{profile:'iec104-input-v1',completed:false}},{validation:null}])assert.throws(()=>validateInspectionTask({...complete,...patch},scope));
 assert.equal(validateInspectionTask({...pending,state:'cancelled',rowVersion:'3'},scope).state,'cancelled');
 assert.throws(()=>validateInspectionTask({...pending,validation:undefined},scope));
 assert.equal(validateInspectionTask({...complete,validation:undefined,rowVersion:'2'},scope).state,'completed');
});
