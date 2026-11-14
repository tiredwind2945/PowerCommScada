"use strict";

const assert = require("node:assert/strict");
const path = require("node:path");
const {pathToFileURL} = require("node:url");
const {harness, flush} = require("./test_engineering_flow.js");

(async () => {
  const {createEngineeringWorkflow} = await import(pathToFileURL(path.join(__dirname, "../../web/features/project/workflow.mjs")));
  const app = await harness(createEngineeringWorkflow, {autoStartEditing:false});
  const change = business => app.evaluate(`update({...callbacks, workspace:'ops', context:{...callbacks.context, business:'${business}'}})`);
  change('central'); await flush();
  assert.equal(app.evaluate('state.opsView'), 'realtime');
  assert.equal(app.element('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-screen').hidden, false);
  await app.click('#ops-tab-screen');
  assert.equal(app.evaluate('state.opsView'), 'screen');
  change('central'); await flush();
  assert.equal(app.evaluate('state.opsView'), 'screen', 'ordinary updates preserve a selected screen');
  change('auxiliary'); await flush();
  assert.equal(app.evaluate('state.opsView'), 'screen');
  change('forward'); await flush();
  assert.equal(app.evaluate('state.opsView'), 'realtime');
  change('central'); await flush();
  assert.equal(app.evaluate('state.opsView'), 'realtime');
  // Real runtime callbacks mutate the controller state; the selected sidebar
  // control must follow the destination even without a navigation click.
  app.evaluate(`ui.updateScreenRuntime = context => { globalThis.screenRuntimeContext = context; };
    ui.updateEquipmentRuntime = context => { globalThis.equipmentRuntimeContext = context; }; renderRoute();`);
  app.evaluate('screenRuntimeContext.onOpenAlarms()');
  assert.equal(app.evaluate('state.opsView'), 'alarms');
  assert.equal(app.element('#ops-tab-alarms').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-screen').getAttribute('aria-selected'), 'false');
  app.evaluate(`equipmentRuntimeContext.onOpenPoint({projectId:'project-1',pointId:'point-1',history:true})`);
  assert.equal(app.evaluate('state.opsView'), 'history');
  assert.equal(app.element('#ops-tab-history').getAttribute('aria-selected'), 'true');
  app.evaluate(`screenRuntimeContext.onOpenPoint({projectId:'project-1',pointId:'point-1',history:false})`);
  assert.equal(app.evaluate('state.opsView'), 'realtime');
  assert.equal(app.element('#ops-tab-realtime').getAttribute('aria-selected'), 'true');
  // A grant change hides the old view and returns to an available one.
  app.evaluate(`update({...callbacks,context:{...callbacks.context,modules:['screens']}})`);
  assert.equal(app.evaluate('state.opsView'), 'screen');
  assert.equal(app.element('#ops-tab-screen').getAttribute('aria-selected'), 'true');
  assert.equal(app.element('#ops-tab-realtime').hidden, true);
  app.evaluate(`update({...callbacks,workspace:'engineering',context:{...callbacks.context,modules:['configuration','screens','monitoring']}}); state.engineering.pendingEdits = true;`);
  await app.click('#ops-tab-realtime');
  assert.equal(app.evaluate('currentPath'), '/engineering', 'pending engineering edits block leaving via a runtime child');
  assert.equal(app.evaluate('state.opsView'), 'screen');
  console.log('central runtime entry: realtime default, navigation and business changes OK');
})().catch(error => {console.error(error); process.exitCode = 1;});
