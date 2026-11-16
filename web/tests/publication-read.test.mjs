import test from 'node:test';
import assert from 'node:assert/strict';
import {recoverPublicationRead} from '../features/project/publication-read.mjs';
test('temporary read failures recover the same operation without a write',async()=>{
 const delays=[];let reads=0;const value=await recoverPublicationRead(async()=>{if(++reads<4)throw {status:503};return {operationId:'original'};},{wait:async ms=>delays.push(ms)});
 assert.equal(value.operationId,'original');assert.equal(reads,4);assert.deepEqual(delays,[1000,2000,5000]);
});
test('invalid evidence, revoked authorization and stale pages never retry',async()=>{
 for(const error of [{status:403},{status:401},{status:409},{status:502,invalidEvidence:true},{status:0,stale:true}]){let reads=0;await assert.rejects(recoverPublicationRead(async()=>{reads++;throw error;},{wait:async()=>assert.fail()}),e=>e===error);assert.equal(reads,1);}
 let current=true;let reads=0;await assert.rejects(recoverPublicationRead(async()=>{reads++;throw {status:503};},{current:()=>current,wait:async()=>{current=false;}}),e=>e.stale);assert.equal(reads,1);
});
test('unknown writes may wait for their original receipt but do not resubmit',async()=>{
 let reads=0;const receipt=await recoverPublicationRead(async()=>{if(++reads<3)throw {status:404};return 'same-receipt';},{missing:true,wait:async()=>{}});assert.equal(receipt,'same-receipt');assert.equal(reads,3);
 reads=0;await assert.rejects(recoverPublicationRead(async()=>{reads++;throw {status:503};},{attempts:3,wait:async()=>{}}),e=>e.status===503);assert.equal(reads,3);
});

import {publishedRuntimeChannel} from '../features/project/runtime-entry.mjs';
test('published channel navigation is bound to the fresh project, revision, node and channel',()=>{
 const channel={nodeId:'n',channelId:'new',channelKey:'fresh-key'};const directory={projectId:'p',activeRevisionId:'r',channels:[{nodeId:'n',channelId:'old'},channel]};const target={projectId:'p',revisionId:'r',nodeId:'n',channelId:'new'};
 assert.equal(publishedRuntimeChannel(directory,target,'p','r'),channel);
 for(const change of [{projectId:'other'},{revisionId:'old'},{nodeId:'other'},{channelId:'missing'}])assert.equal(publishedRuntimeChannel(directory,{...target,...change},'p','r'),null);
 assert.equal(publishedRuntimeChannel({...directory,activeRevisionId:'other'},target,'p','r'),null);
});
