'use strict';
const assert = require('node:assert/strict');
const {harness,savedDraft,flush} = require('./test_engineering_flow.js');
(async()=>{
 const {createEngineeringWorkflow} = await import('../../web/features/project/workflow.mjs');
 // Mapping review has separate coverage; keep this fixture focused on dispatch and navigation.
 const workflow=context=>{const client=createEngineeringWorkflow(context);return {...client,prepare:fields=>client.prepare({...fields,reviewForwarding:false})};};
 for(const business of ['forward','central','auxiliary']) {
  const app=await harness(workflow,{drafts:[savedDraft('publish-draft')],taskStatuses:['completed']});
  app.evaluate(`callbacks.context.workspaces.push({entryPath:'/ops'});
   update({...callbacks,context:{...callbacks.context,business:'${business}'}});
   callbacks.onNavigate=path=>update({...callbacks,workspace:path.slice(1)});
   ui.updateDataBrowser=context=>{window.runtimeContext=context;};
   state.engineering.flow.publishClick=true;`);
  await flush();await app.click('#engineering-start-edit');
  await app.evaluate('prepareSimplePublication()');
  // A final editor acknowledgement can arrive after the authorized project read.
  app.evaluate(`engineeringPendingChanged(true,'setup');`);
  app.project.activeRevisionId='publish-draft';
  app.evaluate(`state.engineering.flow.enterRuntimeOnComplete=true;
   applySimpleTask({...state.engineering.flow.task,status:'completed',projectId:'project-1',revisionId:'publish-draft'});`);
  await flush();
  assert.equal(app.evaluate('currentPath'),'/engineering','pending editor acknowledgement must keep navigation blocked');
  app.evaluate(`engineeringPendingChanged(false,'setup');`);await flush();
  assert.equal(app.evaluate('currentPath'),'/ops',`${business}: completion resumes navigation when editor acknowledgement clears`);
  assert.equal(app.evaluate('state.opsView'),'realtime','publication opens the live point table');
  assert.equal(app.evaluate('window.runtimeContext.projectId'),'project-1');
  assert.ok(app.evaluate('window.runtimeContext.refreshVersion')>0,'new publication invalidates the previous runtime view');
 }

 const configure=async app=>{app.evaluate(`callbacks.context.workspaces.push({entryPath:'/ops'});
  update({...callbacks,context:{...callbacks.context,business:'forward'}});
  callbacks.onNavigate=path=>update({...callbacks,workspace:path.slice(1)});
  ui.updateDataBrowser=context=>{window.runtimeContext=context;};`);await flush();await app.click('#engineering-start-edit');};
 const normal=await harness(workflow,{drafts:[savedDraft('explicit-publish')],taskStatuses:['activating','completed']});
 await configure(normal);await normal.evaluate('publishSimpleConfiguration()');await flush();
 assert.equal(normal.evaluate('currentPath'),'/engineering');
 await normal.poll();assert.equal(normal.evaluate('currentPath'),'/ops');
 assert.equal(normal.writes('/api/v1/publication-tasks/dispatch').length,1,'completion never repeats dispatch');
 assert.equal(normal.evaluate('window.runtimeContext.overviewRequest'),0,'publishing enters points directly');
 await normal.click('#ops-tab-realtime');
 assert.equal(normal.evaluate('window.runtimeContext.overviewRequest'),1,'clicking realtime navigation requests communication overview');
 await normal.click('#ops-tab-realtime');
 assert.equal(normal.evaluate('window.runtimeContext.overviewRequest'),2,'repeated clicks return from channel points to overview');
 for(const status of ['actual_unknown','failed','rejected']){
  const blocked=await harness(workflow,{drafts:[savedDraft('blocked-publish')],taskStatuses:[status]});
  await configure(blocked);await blocked.evaluate('publishSimpleConfiguration()');await flush();
  blocked.evaluate(`engineeringPendingChanged(false,'setup');`);await flush();
  assert.equal(blocked.evaluate('currentPath'),'/engineering',status+' cannot auto enter runtime');
 }
 const leaving=await harness(workflow,{drafts:[savedDraft('leaving-publish')],taskStatuses:['completed']});
 await configure(leaving);await leaving.evaluate('prepareSimplePublication()');
 leaving.project.activeRevisionId='leaving-publish';
 leaving.evaluate(`engineeringPendingChanged(true,'setup');state.engineering.flow.enterRuntimeOnComplete=true;
  applySimpleTask({...state.engineering.flow.task,status:'completed',projectId:'project-1',revisionId:'leaving-publish'});`);
 await flush();
 leaving.evaluate(`callbacks.onNavigate=path=>{currentPath=path;};currentPath='/diagnostics';engineeringPendingChanged(false,'setup');`);await flush();
 assert.equal(leaving.evaluate('currentPath'),'/diagnostics','late completion does not pull the user back from another workspace');
 console.log('PASS: publication waits for editor acknowledgement, then opens fresh realtime data for all businesses');
})().catch(error=>{console.error(error);process.exitCode=1;});
