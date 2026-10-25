'use strict';
const test=require('node:test'),assert=require('node:assert/strict');
const {testHelpers}=require('../e2e/calculation_scenario.cjs');
const valid={projectId:'default-project',batchId:'loop-calculation-batch',revisionId:'loop-revision',queriedOperationId:'original-operation'};
const until=async(read,predicate)=>{for(let i=0;i<3;i++){const value=await read();if(predicate(value))return value;}throw Error('bounded read expired');};
test('scope changes retry only the retained original operation through GET and visible revalidation',async()=>{
 let reads=0,restores=0;const seen=[];
 const page={locator:()=>({textContent:async()=>'original-operation'})};
 const result=await testHelpers.readOriginalOperation({page,until,showPublication:async()=>{restores++;},clickApi:async(...args)=>{
  seen.push(args);reads++;return reads<3?{code:'SCOPE_CHANGED'}:valid;
 }});
 assert.deepEqual(result,valid);assert.equal(restores,3);assert.equal(reads,3);
 assert.ok(seen.every(args=>args[1]==='/api/v1/publication-batches/operations'&&args[2]==='GET'));
});
test('a changed visible operation is never queried or replaced',async()=>{
 let queries=0,observations=0;
 await assert.rejects(testHelpers.readOriginalOperation({page:{locator:()=>({textContent:async()=>++observations===1?'original-operation':'replacement-operation'})},until,showPublication:async()=>{},clickApi:async()=>{queries++;return valid;}}),/preserve the original operation/);
 assert.equal(queries,0);
});
test('a receipt for a different original operation or batch fails instead of retrying',async()=>{
 for(const patch of [{queriedOperationId:'different'},{batchId:'different'},{revisionId:'different'},{projectId:'different'}]){
  let reads=0;await assert.rejects(testHelpers.readSameBatch({until,restore:async()=>{},operationId:'original-operation',query:async()=>{reads++;return {...valid,...patch};}}));assert.equal(reads,1);
 }
});
test('other authorization failures and unknown results cannot trigger repeat writes or unbounded reads',async()=>{
 for(const code of ['ACCESS_DENIED','SCOPE_RESULT_UNKNOWN']){
  let reads=0;await assert.rejects(testHelpers.readSameBatch({until,restore:async()=>{},query:async()=>{reads++;return {code};}}));assert.equal(reads,1);
 }
 let reads=0;await assert.rejects(testHelpers.readSameBatch({until,restore:async()=>{},query:async()=>{reads++;return {code:'SCOPE_CHANGED'};}}),/bounded read expired/);assert.equal(reads,3);
});
test('batch recovery fills only the original read reference and issues GET',async()=>{
 const fills=[],queries=[];const page={locator:selector=>({inputValue:async()=>'',isEnabled:async()=>true,fill:async value=>fills.push([selector,value])})};
 const result=await testHelpers.readOriginalBatch({page,until,showPublication:async()=>{},clickApi:async(...args)=>{queries.push(args);return valid;}});
 assert.deepEqual(result,valid);assert.deepEqual(fills,[['#publication-batch-id','loop-calculation-batch'],['#publication-batch-revision','loop-revision']]);
 assert.equal(queries.length,1);assert.equal(queries[0][2],'GET');
});
test('fixed original batch fields are verified and queried without filling or enabling them',async()=>{
 let reads=0,fills=0;const values={'#publication-batch-id':'loop-calculation-batch','#publication-batch-revision':'loop-revision'};
 const page={locator:selector=>({inputValue:async()=>values[selector],isEnabled:async()=>false,fill:async()=>{fills++;throw Error('fixed IDs must not be filled');}})};
 await testHelpers.readOriginalBatch({page,until,showPublication:async()=>{},clickApi:async()=>{reads++;return valid;}});
 assert.equal(reads,1);assert.equal(fills,0);
 for(const value of ['different-original','']){
  values['#publication-batch-id']=value;await assert.rejects(testHelpers.readOriginalBatch({page,until,showPublication:async()=>{},clickApi:async()=>{reads++;return valid;}}));
 }
 assert.equal(reads,1);assert.equal(fills,0);
});
test('restored dispatch queries its fixed original batch when its unused revision field is empty',async()=>{
 let fills=0;const queries=[];
 const page={locator:selector=>({inputValue:async()=>selector==='#publication-batch-id'?'loop-calculation-batch':'',isEnabled:async()=>false,fill:async()=>{fills++;}})};
 await testHelpers.readOriginalBatch({page,until,showPublication:async()=>{},clickApi:async(...args)=>{queries.push(args);return valid;}});
 assert.equal(fills,0);assert.equal(queries.length,1);assert.equal(queries[0][2],'GET');
 await assert.rejects(testHelpers.readOriginalBatch({page,until,showPublication:async()=>{},clickApi:async()=>({...valid,revisionId:'different'})}));
});
test('an empty locked batch waits boundedly for original context without issuing a query',async()=>{
 let restores=0,queries=0,fills=0;
 const page={locator:()=>({inputValue:async()=>'',isEnabled:async()=>false,fill:async()=>{fills++;}})};
 await assert.rejects(testHelpers.readOriginalBatch({page,until,showPublication:async()=>{restores++;},clickApi:async()=>{queries++;return valid;}}),/bounded read expired/);
 assert.equal(restores,3);assert.equal(queries,0);assert.equal(fills,0);
});
