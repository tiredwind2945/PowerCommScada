"use strict";

const assert = require("node:assert/strict");
const path = require("node:path");
const {pathToFileURL} = require("node:url");
const {harness, flush} = require("./test_engineering_flow.js");

(async () => {
  const {createEngineeringWorkflow} = await import(pathToFileURL(path.join(__dirname, "../../web/features/project/workflow.mjs")));
  const app = await harness(createEngineeringWorkflow, {autoStartEditing:false});
  app.evaluate('globalThis.queueMicrotask = callback => Promise.resolve().then(callback)');
  const change = business => app.evaluate(`update({...callbacks, session:{...callbacks.session,user:{...callbacks.session.user,userId:'runtime-actor'}}, workspace:'ops', context:{...callbacks.context, business:'${business}'}})`);
  change('central'); await flush();
  assert.equal(app.evaluate('opsState.view'), 'realtime');
  assert.equal(app.element('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-screen').hidden, false);
  await app.click('#ops-tab-screen');
  assert.equal(app.evaluate('opsState.view'), 'screen');
  change('central'); await flush();
  assert.equal(app.evaluate('opsState.view'), 'screen', 'ordinary updates preserve a selected screen');
  change('auxiliary'); await flush();
  assert.equal(app.evaluate('opsState.view'), 'screen');
  change('forward'); await flush();
  assert.equal(app.evaluate('opsState.view'), 'realtime');
  change('central'); await flush();
  assert.equal(app.evaluate('opsState.view'), 'realtime');
  // Real runtime callbacks mutate the controller state; the selected sidebar
  // control must follow the destination even without a navigation click.
  app.evaluate(`ui.updateScreenRuntime = context => { globalThis.screenRuntimeContext = context; };
    ui.updateEquipmentRuntime = context => { globalThis.equipmentRuntimeContext = context; }; renderRoute();`);
  app.evaluate('screenRuntimeContext.onOpenAlarms()');
  assert.equal(app.evaluate('opsState.view'), 'alarms');
  assert.equal(app.element('#ops-tab-alarms').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-screen').getAttribute('aria-selected'), 'false');
  app.evaluate(`equipmentRuntimeContext.onOpenPoint({projectId:'project-1',pointId:'point-1',history:true})`);
  assert.equal(app.evaluate('opsState.view'), 'history');
  assert.equal(app.element('#ops-tab-history').getAttribute('aria-selected'), 'true');
  app.evaluate(`screenRuntimeContext.onOpenPoint({projectId:'project-1',pointId:'point-1',history:false})`);
  assert.equal(app.evaluate('opsState.view'), 'realtime');
  assert.equal(app.element('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
  change('auxiliary'); await flush();
  assert.equal(app.element('#ops-tab-history').hidden, true, 'auxiliary removes the standalone history entry');
  app.evaluate(`ui.updateDataBrowser = context => { globalThis.historyMigrationContext = context; };
    screenRuntimeContext.onOpenPoint({projectId:'project-1',pointId:'point-exact',equipmentId:'equipment-exact',history:true});`);
  assert.equal(app.evaluate('opsState.view'), 'realtime');
  assert.equal(app.evaluate('historyMigrationContext.mode'), 'realtime');
  assert.equal(app.evaluate('historyMigrationContext.openPoint.pointId'), 'point-exact');
  assert.equal(app.evaluate('historyMigrationContext.openPoint.history'), true);
  assert.equal(app.element('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-history').getAttribute('aria-selected'), 'false');
  app.evaluate(`openHistory({projectId:'project-1',pointId:'second-exact',history:true})`);
  assert.equal(app.evaluate('historyMigrationContext.openPoint.pointId'), 'second-exact');
  assert.equal(app.evaluate('historyMigrationContext.mode'), 'realtime');
  change('central'); await flush();
  assert.equal(app.element('#ops-tab-history').hidden, false, 'central keeps its independent history workflow');
  // A grant change hides the old view and returns to an available one.
  app.evaluate(`update({...callbacks,context:{...callbacks.context,modules:['screens']}})`);
  assert.equal(app.evaluate('opsState.view'), 'screen');
  assert.equal(app.element('#ops-tab-screen').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-realtime').hidden, true);
  app.evaluate(`update({...callbacks,workspace:'engineering',context:{...callbacks.context,modules:['configuration','screens','monitoring']}}); state.engineering.pendingEdits = true;`);
  await app.click('#ops-tab-realtime');
  assert.equal(app.evaluate('currentPath'), '/engineering', 'pending engineering edits block leaving via a runtime child');
  assert.equal(app.evaluate('opsState.view'), 'screen');
  app.evaluate('deactivate(); dispose()');
  console.log('central runtime entry: realtime default, navigation and business changes OK');
})().catch(error => {console.error(error); process.exitCode = 1;});
