import test from 'node:test';
import assert from 'node:assert/strict';
import {createControlClient} from '../features/control/client.mjs';
import {supportsControlMode} from '../features/control/model.mjs';
const targetSet={schemaVersion:1,projectId:'project',revisionId:'revision',rowVersion:'1',revisionRowVersion:'1',targets:[]};
const capabilities={protocolScenes:true,automaticProtocolScenes:false,investigation:true,release:false};
const body={schemaVersion:4,enabled:true,simulationOnly:false,capabilities,targetSet,runtime:[]};
const client=value=>createControlClient({projectId:'project',revisionId:'revision'},async()=>new Response(JSON.stringify(value)));
test('v4 requires all explicit capability booleans and legacy versions cannot carry new capability claims',async()=>{
 assert.deepEqual((await client(body).published()).capabilities,capabilities);assert.deepEqual(await client(body).draft(),targetSet);
 assert.equal((await client({...body,simulationOnly:true}).published()).simulationOnly,true);
 for(const patch of [{capabilities:undefined},{capabilities:{...capabilities,release:'true'}},{capabilities:{protocolScenes:true}},{capabilities:{...capabilities,approved:true}},{schemaVersion:3},{schemaVersion:5}])await assert.rejects(client({...body,...patch}).published(),error=>error.status===502);
 for(const version of [1,2,3]){const previous={...body,schemaVersion:version,simulationOnly:version===1};delete previous.capabilities;assert.equal((await client(previous).published()).schemaVersion,version);}
 assert.equal(supportsControlMode(body,{executionMode:'protocol',feedback:{}}),true);
 assert.equal(supportsControlMode({...body,schemaVersion:2,capabilities:undefined},{executionMode:'protocol',feedback:{}}),false);
});
