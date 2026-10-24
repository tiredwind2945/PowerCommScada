'use strict';
// No service, browser or database: exercise the exact B2 request adapters.
const test=require('node:test'),assert=require('node:assert/strict');
const {testHelpers}=require('../e2e/batch2_scenario.cjs');
const response=(status,body)=>({status:()=>status,json:async()=>body,text:async()=>JSON.stringify(body)});
const until=async(read,predicate)=>{for(let index=0;index<4;index++){const value=await read();if(predicate(value))return value;}throw Error('original entity did not become readable');};
test('unpublished targets and commands remain closed without returning a fabricated empty inventory',async()=>{
 const urls=[],context={request:{get:async url=>{urls.push(url);return response(403,{code:'SCOPE_CHANGED'});}}};
 const result=await testHelpers.assertUnpublishedClosed({context,origin:'https://127.0.0.1'});
 assert.equal(result.commands.status,403);assert.equal(result.businessPayloadAbsent,true);assert.equal(urls.length,2);
 await assert.rejects(testHelpers.assertUnpublishedClosed({origin:'https://127.0.0.1',context:{request:{get:async()=>response(200,{commands:[]})}}}));
 await assert.rejects(testHelpers.assertUnpublishedClosed({origin:'https://127.0.0.1',context:{request:{get:async()=>response(403,{code:'SCOPE_CHANGED',commands:[]})}}}));
});
test('unknown identity response performs one write then queries the exact entity through the same current context',async()=>{
 let writes=0,reads=0;const role={roleId:'b2-release-reviewer',name:'B2明确解除审批',permissions:['control.read'],delegablePermissions:[],enabled:true};
 const stored={...role,rowVersion:'1'},context={request:{post:async(url,options)=>{writes++;assert.equal(options.data.role.roleId,role.roleId);return response(503,{code:'SCOPE_RESULT_UNKNOWN'});},get:async url=>{
  if(url.endsWith('/auth/me'))return response(200,{csrfToken:'test-only'});
  reads++;assert.equal(new URL(url).searchParams.get('section'),'roles');
  return reads===1?response(403,{code:'SCOPE_CHANGED'}):response(200,{schemaVersion:1,projectId:'default-project',roles:[stored]});
 }}};
 assert.deepEqual(await testHelpers.mutateIdentityOnce({context,origin:'https://127.0.0.1',until},{operation:'createRole',role}),stored);
 assert.equal(writes,1);assert.equal(reads,2);
});
test('an unrelated IAM failure or missing original entity cannot cause a second mutation',async()=>{
 for(const status of [403,503]){let writes=0;const context={request:{post:async()=>{writes++;return response(status,{code:status===403?'ACCESS_DENIED':'SCOPE_RESULT_UNKNOWN'});},get:async url=>url.endsWith('/auth/me')?response(200,{csrfToken:'test-only'}):response(200,{schemaVersion:1,projectId:'default-project',roles:[]})}};
  await assert.rejects(testHelpers.mutateIdentityOnce({context,origin:'https://127.0.0.1',until},{operation:'createRole',role:{roleId:'known',name:'known',permissions:[],delegablePermissions:[],enabled:true}}));assert.equal(writes,1);
 }
});
test('a fixed original release ID is verified then queried without filling or enabling it',async()=>{
 let fills=0,queries=0;const id='original-release',input={inputValue:async()=>id,isEnabled:async()=>false,fill:async()=>{fills++;throw Error('fixed IDs must not be filled');}},query={isEnabled:async()=>true,click:async()=>{queries++;}};
 const panel={getByLabel:()=>input,getByRole:()=>query};
 const result=await testHelpers.queryOriginalRelease(panel,id,until);
 assert.equal(fills,0);assert.equal(queries,1);assert.deepEqual(result,{operationId:id,originalIdAlreadyPresent:true,inputWasDisabled:true,readOnlyQuery:true});
});
test('an empty editable release reference uses the same original ID and rejects a different fixed reference',async()=>{
 let value='',fills=0,queries=0;const input={inputValue:async()=>value,isEnabled:async()=>true,fill:async id=>{fills++;value=id;}},panel={getByLabel:()=>input,getByRole:()=>({isEnabled:async()=>true,click:async()=>{queries++;}})};
 await testHelpers.queryOriginalRelease(panel,'original-release',until);assert.equal(fills,1);assert.equal(queries,1);assert.equal(value,'original-release');
 value='different-original';input.isEnabled=async()=>false;await assert.rejects(testHelpers.queryOriginalRelease(panel,'original-release',until),/different retained release/);assert.equal(fills,1);assert.equal(queries,1);
});
