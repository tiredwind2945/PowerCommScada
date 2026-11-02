'use strict';
// Test-only current-authorization adapters shared by the two read-only monitors.
const assert=require('node:assert/strict');
const {setTimeout:delay}=require('node:timers/promises');
async function poll(read,predicate,label,timeout=20000){const end=Date.now()+timeout;while(Date.now()<end){const value=await read();if(predicate(value))return value;await delay(150);}throw Error(label+' timed out');}
const businessFields=['users','roles','bindings','systems','commands','command','targetSet','runtime','capabilities','directory','point','samples'];
function assertClosed(body,code){assert.equal(body.code,code);for(const key of businessFields)assert.equal(Object.hasOwn(body,key),false,'a closed scope cannot return business evidence');}
async function mutateIdentityOnce({context,origin,projectId,record=()=>{},wait=poll},payload){
  const definition={createUser:['user','users','userId'],createRole:['role','roles','roleId'],createBinding:['binding','bindings','bindingId'],updateBinding:['binding','bindings','bindingId']}[payload.operation];
  assert.ok(definition,'only the explicit monitoring fixture identity changes are allowed');
  const [entity,section,idName]=definition,expected=payload[entity],id=expected[idName];assert.ok(id);
  const auth=await context.request.get(origin+'/api/v1/auth/me');assert.equal(auth.status(),200);const me=await auth.json();assert.ok(me.csrfToken);
  // No retry of this mutation, including when its outcome is unknown. Only
  // the same original entity is read below using the same admin context.
  const response=await context.request.post(origin+'/api/v1/iam/administration',{headers:{Origin:origin,'X-CSRF-Token':me.csrfToken},data:{schemaVersion:1,projectId,...payload}}),body=await response.json();
  if(response.status()!==200){assert.equal(response.status(),503);assertClosed(body,'SCOPE_RESULT_UNKNOWN');}
  const query=new URLSearchParams({schemaVersion:'1',projectId,section,limit:'50'});
  if(section==='users')query.set('search',expected.username);
  if(section==='bindings')query.set('userId',expected.subjectId);
  const stored=await wait(async()=>{
    const lookup=await context.request.get(origin+'/api/v1/iam/administration?'+query),value=await lookup.json();
    if(lookup.status()!==200){assert.equal(lookup.status(),403);assertClosed(value,'SCOPE_CHANGED');return null;}
    assert.equal(value.schemaVersion,1);assert.equal(value.projectId,projectId);assert.ok(Array.isArray(value[section]));
    const rows=value[section].filter(row=>row[idName]===id);assert.ok(rows.length<=1,'the original entity must be unique');
    const row=rows[0];if(!row)return null;assert.match(row.rowVersion,/^[1-9][0-9]*$/);
    return payload.expectedRowVersion&&BigInt(row.rowVersion)<=BigInt(payload.expectedRowVersion)?null:row;
  },Boolean,'read original '+section+'/'+id+' after exactly one IAM write');
  if(!payload.expectedRowVersion)assert.equal(stored.rowVersion,'1');
  for(const [key,value]of Object.entries(expected))if(['permissions','delegablePermissions'].includes(key))assert.deepEqual([...stored[key]].sort(),[...value].sort());else assert.equal(stored[key],value,'original '+section+'/'+id+' '+key);
  if(entity==='binding'){assert.equal(stored.projectId,projectId);assert.equal(stored.scopeMatchPolicy,expected.scopeMatchPolicy||'exact_v1');}
  record({operation:payload.operation,entityId:id,postCount:1,postStatus:response.status(),resultUnknownVerified:response.status()===503,stored});return stored;
}
async function waitScopeReady({context,origin,projectId,revisionId,record=()=>{},wait=poll}){
  assert.ok(revisionId);
  const body=await wait(async()=>{const response=await context.request.get(origin+'/api/v2/equipment/scope-installation?'+new URLSearchParams({projectId})),value=await response.json();
    if(response.status()!==200){assert.equal(response.status(),403);assertClosed(value,'SCOPE_CHANGED');return null;}
    assert.equal(value.schemaVersion,2);assert.equal(value.projectId,projectId);return value;
  },value=>value?.runtimeReady===true&&value.revisionId===revisionId,'current trusted graph after the original identity change');
  record(body);return body;
}
async function openOperations({page,origin,wait=poll}){
  await page.bringToFront();if(!['/ops','/workspaces'].includes(new URL(page.url()).pathname))await page.goto(origin+'/ops');
  await wait(async()=>{
    if(new URL(page.url()).pathname==='/workspaces'){const ops=page.locator('#workspace-list a[href="/ops"]');if(await ops.count()===1)await ops.click();return false;}
    const revalidate=page.getByRole('button',{name:'重新核验并读取',exact:true});if(await revalidate.isVisible()){await revalidate.click();return false;}
    return page.locator('#ops-tab-screen').isVisible();
  },Boolean,'explicit current authorization for the operations workspace');
}
async function changePasswordOnce(page,currentPassword,password){
  await page.locator('#current-password').fill(currentPassword);await page.locator('#new-password').fill(password);await page.locator('#confirm-password').fill(password);
  const reply=page.waitForResponse(response=>new URL(response.url()).pathname==='/api/v1/auth/password'&&response.request().method()==='POST');
  await page.locator('#save-password-button').click();assert.equal((await reply).status(),200,'the single password change must complete before reopening login');
  await page.waitForURL(url=>url.pathname==='/login');
}
module.exports={mutateIdentityOnce,waitScopeReady,openOperations,changePasswordOnce};
