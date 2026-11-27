"use strict";
const assert = require('node:assert/strict');
const {harness, savedDraft} = require('./test_engineering_flow.js');

(async () => {
  const {createEngineeringWorkflow} = await import('../../web/features/project/workflow.mjs');
  for (const business of ['auxiliary', 'central']) {
    for (const view of ['alarms', 'control']) {
      const app = await harness(createEngineeringWorkflow, {drafts:[savedDraft('policy-draft')], autoStartEditing:false});
      app.evaluate(`callbacks.context.business='${business}';state.engineering.view='setup';renderEngineering()`);
      for (const section of ['alarms','control']) {
        assert.equal(app.element(`#engineering-nav-${section}`).hidden, false, `${business}: ${section} is visible before forwarding is opened`);
        assert.equal(app.element(`#engineering-nav-${section}`).disabled, false);
      }
      assert.equal(app.writes('/api/v1/draft-revisions').length, 0, 'rendering navigation does not create drafts');
      assert.equal(app.evaluate('state.engineering.browsingPublished'), true);
      await app.click(`#engineering-nav-${view}`);
      assert.equal(app.evaluate('state.engineering.view'), view, 'policy entry opens its own editor directly');
      assert.equal(app.evaluate('state.engineering.browsingPublished'), false);
      assert.equal(app.evaluate('state.engineering.channelRevisionId'), 'policy-draft', 'existing draft is verified and reused');
      assert.equal(app.writes('/api/v1/draft-revisions').length, 0);
      for (const section of ['setup','forwarding',view,'setup']) {
        await app.click(`#engineering-nav-${section}`);
        assert.equal(app.element('#engineering-nav-alarms').hidden, false);
        assert.equal(app.element('#engineering-nav-control').hidden, false);
      }
      app.evaluate(`engineeringPendingChanged(true,'setup')`);
      const before = app.evaluate('state.engineering.view');
      app.element(`#engineering-nav-${view}`).fire('click');
      assert.equal(app.evaluate('state.engineering.view'), before, 'unsaved configuration blocks queued policy navigation');
      app.evaluate(`engineeringPendingChanged(false,'setup');activeModules.delete('${view}');renderEngineering()`);
      assert.equal(app.element(`#engineering-nav-${view}`).hidden, true, 'revocation hides the entry');
      app.element(`#engineering-nav-${view}`).fire('click');
      assert.equal(app.evaluate('state.engineering.view'), before, 'revocation rejects queued events');
      app.evaluate(`activeModules.add('${view}');renderEngineering()`);
      assert.equal(app.element(`#engineering-nav-${view}`).hidden, false, 'restored capabilities restore the entry');
      app.evaluate(`state.engineering.flow.phase='unknown';renderEngineering()`);
      assert.equal(app.element(`#engineering-nav-${view}`).disabled, true, 'unknown publication retains navigation lock');
    }
  }
  const multiple = await harness(createEngineeringWorkflow, {drafts:[savedDraft('draft-one'),savedDraft('draft-two','3')], autoStartEditing:false});
  multiple.evaluate("callbacks.context.business='auxiliary';state.engineering.view='setup';renderEngineering()");
  await multiple.click('#engineering-nav-alarms');
  assert.equal(multiple.evaluate('state.engineering.targetView'), 'alarms');
  await multiple.setup.onSelectDraft(savedDraft('draft-two','3'));
  assert.equal(multiple.evaluate('state.engineering.view'), 'alarms', 'choosing among drafts preserves the requested policy destination');
  assert.equal(multiple.evaluate('state.engineering.channelRevisionId'), 'draft-two');
  assert.equal(multiple.writes('/api/v1/draft-revisions').length, 0);
  const fresh = await harness(createEngineeringWorkflow, {autoStartEditing:false});
  fresh.evaluate("callbacks.context.business='auxiliary';state.engineering.view='setup';renderEngineering()");
  assert.equal(fresh.writes('/api/v1/draft-revisions').length, 0);
  await fresh.click('#engineering-nav-control');
  assert.equal(fresh.evaluate('state.engineering.view'), 'control');
  assert.equal(fresh.writes('/api/v1/draft-revisions').length, 1, 'only an explicit entry click prepares a missing draft');
  assert.equal(fresh.requests.some(request=>request.route.includes('dispatch') || request.route==='/api/v1/control/commands'), false, 'navigation never publishes or operates devices');
  const forward = await harness(createEngineeringWorkflow, {autoStartEditing:false});
  forward.evaluate("callbacks.context.business='forward';state.engineering.view='setup';renderEngineering()");
  for (const view of ['alarms','control']) assert.equal(forward.element(`#engineering-nav-${view}`).hidden, true, 'forward never exposes policy modules');
  const legacy = await harness(createEngineeringWorkflow, {autoStartEditing:false});
  for (const view of ['alarms','control']) {
    assert.equal(legacy.element(`#engineering-nav-${view}`).hidden, true, 'legacy published navigation retains its original visibility');
    assert.equal(legacy.evaluate(`canSelectEngineeringView('${view}')`), false);
  }
  console.log('PASS: policy entries are independent of forwarding, reuse verified drafts and retain capability, pending and publication guards');
})().catch(error=>{console.error(error);process.exitCode=1;});
