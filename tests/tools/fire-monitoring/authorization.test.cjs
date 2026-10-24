'use strict';
// No server, browser or database: exercise the adapters used by both monitors.
const test=require('node:test'),assert=require('node:assert/strict');
const {mutateIdentityOnce,waitScopeReady,openOperations,changePasswordOnce}=require('./authorization.cjs');
const response=(status,body)=>({status:()=>status,json:async()=>body});
const wait=async(read,predicate)=>{for(let index=0;index<5;index++){const value=await read();if(predicate(value))return value;}throw Error('original evidence was not readable');};
const origin='https://127.0.0.1',projectId='monitor-test';
test('unknown create writes once and reads only the original stable user through the same context',async()=>{
  const user={userId:'original-reader',username:'originalreader',displayName:'readonly',enabled:true},stored={...user,rowVersion:'1'},records=[];let posts=0,reads=0;
  const context={request:{post:async(url,options)=>{posts++;assert.equal(url,origin+'/api/v1/iam/administration');assert.equal(options.data.user.userId,user.userId);return response(503,{code:'SCOPE_RESULT_UNKNOWN'});},get:async url=>{
    if(url.endsWith('/auth/me'))return response(200,{csrfToken:'test-only'});
    reads++;const query=new URL(url).searchParams;assert.equal(query.get('section'),'users');assert.equal(query.get('search'),user.username);assert.equal(query.get('projectId'),projectId);
    return reads===1?response(403,{code:'SCOPE_CHANGED'}):response(200,{schemaVersion:1,projectId,users:[stored]});
  }}};
  assert.deepEqual(await mutateIdentityOnce({context,origin,projectId,wait,record:value=>records.push(value)},{operation:'createUser',user,password:'never-retain-this'}),stored);
  assert.equal(posts,1);assert.equal(reads,2);assert.equal(records[0].resultUnknownVerified,true);assert.doesNotMatch(JSON.stringify(records),/never-retain-this|csrfToken/);
});
test('unknown revocation reads the same original binding and waits for its advanced row version',async()=>{
  const binding={bindingId:'original-binding',subjectType:'human_user',subjectId:'original-reader',roleId:'readonly',scopeType:'project',scopeId:projectId,validFrom:'',validUntil:'',enabled:false};let posts=0,reads=0;
  const context={request:{post:async()=>{posts++;return response(503,{code:'SCOPE_RESULT_UNKNOWN'});},get:async url=>{
    if(url.endsWith('/auth/me'))return response(200,{csrfToken:'test-only'});
    reads++;assert.equal(new URL(url).searchParams.get('userId'),binding.subjectId);
    return response(200,{schemaVersion:1,projectId,bindings:[{...binding,enabled:reads===1,rowVersion:String(reads),projectId,scopeMatchPolicy:'exact_v1'}]});
  }}};
  const stored=await mutateIdentityOnce({context,origin,projectId,wait},{operation:'updateBinding',expectedRowVersion:'1',binding});
  assert.equal(stored.rowVersion,'2');assert.equal(stored.enabled,false);assert.equal(posts,1);assert.equal(reads,2);
});
test('unrelated failures, business payloads on closed scope and missing originals never cause another write',async()=>{
  for(const [status,body]of [[403,{code:'ACCESS_DENIED'}],[503,{code:'SCOPE_RESULT_UNKNOWN',roles:[]}],[503,{code:'SCOPE_RESULT_UNKNOWN'}]]){
    let posts=0;const context={request:{post:async()=>{posts++;return response(status,body);},get:async url=>url.endsWith('/auth/me')?response(200,{csrfToken:'test-only'}):response(200,{schemaVersion:1,projectId,roles:[]})}};
    await assert.rejects(mutateIdentityOnce({context,origin,projectId,wait},{operation:'createRole',role:{roleId:'original-role',name:'readonly',permissions:[],delegablePermissions:[],enabled:true}}));assert.equal(posts,1);
  }
});
test('scope wait accepts only the current installed revision and never mutates installation',async()=>{
  let reads=0;const records=[],context={request:{post:async()=>assert.fail('scope wait is read-only'),get:async url=>{assert.equal(new URL(url).pathname,'/api/v2/equipment/scope-installation');reads++;
    if(reads===1)return response(403,{code:'SCOPE_CHANGED'});
    return response(200,{schemaVersion:2,projectId,revisionId:reads===2?'old':'current',runtimeReady:reads!==3,scopeGraphVersion:'9'});
  }}};
  const installed=await waitScopeReady({context,origin,projectId,revisionId:'current',wait,record:value=>records.push(value)});assert.equal(reads,4);assert.equal(installed.runtimeReady,true);assert.equal(records.length,1);
});
test('workspace reopening chooses actual operations and its visible revalidation action',async()=>{
  let pathname='/workspaces',revalidate=true,choices=0,revalidations=0;
  const page={url:()=>origin+pathname,bringToFront:async()=>{},goto:async()=>assert.fail('a valid existing workspace uses its chooser'),locator:selector=>selector.startsWith('#workspace-list')?{count:async()=>1,click:async()=>{choices++;pathname='/ops';}}:{isVisible:async()=>!revalidate},getByRole:(role,options)=>{assert.equal(options.name,'重新核验并读取');return {isVisible:async()=>revalidate,click:async()=>{revalidations++;revalidate=false;}};}};
  await openOperations({page,origin,wait});assert.equal(choices,1);assert.equal(revalidations,1);
});
test('password change submits once and waits for success and login before a caller can log in again',async()=>{
  const events=[],page={locator:selector=>({fill:async()=>events.push(selector),click:async()=>events.push('submit')}),waitForResponse:predicate=>{events.push('watch');assert.equal(predicate({url:()=>origin+'/api/v1/auth/password',request:()=>({method:()=> 'POST'})}),true);return Promise.resolve(response(200,{}));},waitForURL:async predicate=>{assert.equal(predicate(new URL(origin+'/login')),true);events.push('login-ready');}};
  await changePasswordOnce(page,'old-private','new-private');assert.deepEqual(events,['#current-password','#new-password','#confirm-password','watch','submit','login-ready']);
});
