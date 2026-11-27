'use strict';
const assert=require('node:assert/strict');
const {harness,savedDraft,flush}=require('./test_engineering_flow.js');
(async()=>{
 const {createEngineeringWorkflow}=await import('../../web/features/project/workflow.mjs');
 async function fixture(options={}){
  const app=await harness(createEngineeringWorkflow,{drafts:[savedDraft('equipment-draft')],...options});
  app.evaluate("globalThis.navigator={locks:{request:async(name,options,callback)=>callback({name})}};callbacks.context.business='auxiliary';sessionBusiness='auxiliary';ui.updateEquipment=context=>window.equipmentContext=context;state.engineering.view='equipment';renderEngineering()");return app;
 }
 async function clickReady(app){for(const [id,timer] of [...app.timers])if(timer.milliseconds===0){app.timers.delete(id);timer.callback();}await flush();}
 const app=await fixture();assert.equal(app.window.equipmentContext.canPublish,true);
 app.window.equipmentContext.onPublish('other-draft');await flush();assert.equal(app.writes('/api/v1/publication-tasks/dispatch').length,0);
 app.window.equipmentContext.onPendingChange(true);app.window.equipmentContext.onPublish('equipment-draft');await flush();assert.equal(app.writes('/api/v1/publication-tasks/dispatch').length,0);
 app.window.equipmentContext.onPendingChange(false);
 app.evaluate("callbacks.context.workspaces.push({id:'ops',entryPath:'/ops'});activeModules.add('equipment');activeModules.add('monitoring')");
 const click=app.window.equipmentContext.onPublish;
 click('equipment-draft');click('equipment-draft');await clickReady(app);
 assert.equal(app.writes('/api/v1/publication-tasks/dispatch').length,1);assert.equal(app.evaluate('state.engineering.flow.openMonitor'),true);
 await app.poll();assert.equal(app.project.activeRevisionId,'equipment-draft');assert.equal(app.evaluate('state.opsView'),'screen');
 for(const mutation of ["activeModules.delete('equipment')","activeModules.delete('configuration')","state.engineering.flow.publishDenied=true","state.engineering.flow.phase='unknown'","state.engineering.browsingPublished=true","state.engineering.pendingEdits=true","state.engineering.pendingSources.control=true","state.engineering.view='setup'","state.epoch++","state.session.user.userId='different-actor'","state.engineering.projects[0].status='archived'"]){
  const guarded=await fixture(),stale=guarded.window.equipmentContext.onPublish;guarded.evaluate(mutation);stale('equipment-draft');await clickReady(guarded);assert.equal(guarded.writes('/api/v1/publication-tasks/dispatch').length,0,mutation);
 }
 const queued=await fixture();queued.window.equipmentContext.onPublish('equipment-draft');queued.evaluate("state.session.user.userId='new-actor'");await clickReady(queued);assert.equal(queued.writes('/api/v1/publication-tasks/dispatch').length,0,'queued click rechecks actor');
 const unknown=await fixture({dispatchStatus:503,taskStatuses:['pending_authorization']});
 const original=unknown.window.equipmentContext.onPublish;original('equipment-draft');await clickReady(unknown);original('equipment-draft');await clickReady(unknown);
 assert.equal(unknown.writes('/api/v1/publication-tasks/dispatch').length,1,'unknown dispatch is never repeated');
 const build=await fixture();
 build.evaluate("state.engineering.projects[0].activeRevisionId=null;state.engineering.view='setup';state.engineering.browsingPublished=false;ui.updateProjectSetup=context=>window.buildContext=context;renderEngineering()");
 assert.equal(build.window.buildContext.buildPath,true);
 assert.equal(build.window.equipmentContext.buildPath,false);
 build.window.buildContext.openBuildEquipment('equipment-draft');
 assert.equal(build.evaluate('state.engineering.view'),'setup','a saved revision is not yet a checked point table');
 build.window.buildContext.onSetupRead({revisionId:'equipment-draft',generated:true});
 build.window.buildContext.openBuildEquipment('other-draft');
 assert.equal(build.evaluate('state.engineering.view'),'setup');
 build.window.buildContext.onPendingChange(true);
 build.window.buildContext.openBuildEquipment('equipment-draft');
 assert.equal(build.evaluate('state.engineering.view'),'setup');
 build.window.buildContext.onPendingChange(false);
 build.window.buildContext.openBuildEquipment('equipment-draft');
 assert.equal(build.evaluate('state.engineering.view'),'equipment');
 assert.equal(build.window.equipmentContext.buildPath,true);
 build.window.equipmentContext.onPendingChange(true);
 build.window.equipmentContext.openBuildSetup('equipment-draft',1);
 assert.equal(build.evaluate('state.engineering.view'),'equipment','going back preserves unsaved equipment edits');
 build.window.equipmentContext.onPendingChange(false);
 build.window.equipmentContext.openBuildSetup('equipment-draft',1);
 assert.equal(build.evaluate('state.engineering.view'),'setup');
 assert.equal(build.window.buildContext.takeBuildStationRequest('other-draft'),false);
 assert.equal(build.window.buildContext.takeBuildStationRequest('equipment-draft'),true);
 assert.equal(build.window.buildContext.takeBuildStationRequest('equipment-draft'),false);
 assert.equal(build.writes('/api/v1/publication-tasks/dispatch').length,0,'navigation never publishes');
 for(const business of ['forward','central']){
  const common=await fixture();common.evaluate(`callbacks.context.business='${business}';sessionBusiness='${business}';renderEngineering()`);
  assert.equal(common.window.equipmentContext.onPublish,undefined);assert.equal(common.window.equipmentContext.canPublish,false);
  await common.evaluate("publishSimpleConfiguration('equipment-draft')");await flush();
  assert.equal(common.writes('/api/v1/publication-tasks/dispatch').length,1);assert.equal(common.evaluate('state.engineering.flow.openMonitor'),false);
 }
 console.log('PASS: auxiliary build navigation stays on the verified draft; equipment enable uses one shared publication and rejects stale/pending/unknown/denied clicks');
})().catch(error=>{console.error(error);process.exitCode=1;});
