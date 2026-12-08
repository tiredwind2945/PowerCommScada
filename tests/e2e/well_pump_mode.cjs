"use strict";

const assert = require("node:assert/strict");
const {randomUUID} = require("node:crypto");
const {setTimeout: delay} = require("node:timers/promises");

async function exerciseWellPumpMode({api, control, until, current, frames, commands, projectId, revisionId, profile, pumpFramePair}) {
  const {auto, high} = profile.signals;
  const points = {automatic:auto.pointId, high:high.pointId, remote:"pump-remote"};
  const evidence = {checkpoints:[], motor:[], operatorCommands:[], automaticCommands:[], deniedEdges:[]};
  const nanos = ({seconds, nanos}) => BigInt(seconds) * 1000000000n + BigInt(nanos);
  async function observed(pointId, value, after) {
    const row = await until(() => current(pointId), r => r.configRevision === revisionId && r.availability === "current" &&
      r.point?.quality.validity === "good" && r.point.value.value === value &&
      (!after || nanos(r.point.receivedTime) > nanos(after)), pointId + " = " + value);
    return row.point;
  }
  async function input(contact, value) {
    const before = await current(points[contact]);
    assert.equal(before.availability, "current");
    await control("terminal-input", {contact,value});
    return observed(points[contact], value, before.point.receivedTime);
  }
  async function checkpoint(stage, motorCount) {
    const terminal = (await control("status")).terminal;
    assert.ok(!terminal.failed && !terminal.drive && !terminal.running);
    assert.equal(terminal.actions.length, motorCount);
    assert.equal(terminal.feedbacks.length, motorCount);
    const expected = evidence.operatorCommands.map(c => c.commandId);
    const recorded = (await commands()).map(c => c.commandId);
    assert.deepEqual(recorded.sort(), expected.sort());
    const wire = await frames();
    assert.equal(wire.length, 2 * expected.length);
    evidence.checkpoints.push({stage, automatic:terminal.automatic, remote:terminal.remote, high:terminal.high,
      running:terminal.running, motorActions:motorCount, centerCommands:recorded.length, controlFrames:wire.length});
  }
  async function motor(running, source) {
    const sequence = evidence.motor.length + 1;
    const {terminal} = await until(() => control("status"), s =>
      s.terminal.running === running && s.terminal.feedbacks.length === sequence, "motor contact " + sequence);
    const action = terminal.actions.at(-1), feedback = terminal.feedbacks.at(-1);
    assert.equal(terminal.actions.length, sequence);
    assert.equal(action.sequence, sequence);
    assert.equal(action.source, source);
    assert.equal(action.running, running);
    assert.equal(feedback.sequence, sequence);
    assert.equal(feedback.source, "motorContact");
    assert.equal(feedback.running, running);
    assert.ok(Date.parse(feedback.atUtc) > Date.parse(action.atUtc));
    const point = await observed("pump-feedback", running);
    assert.equal(point.bindingId, "pump-feedback-in");
    evidence.motor.push({action,feedback,receivedTime:point.receivedTime});
  }
  const publishedPath = "/api/v1/control/published-targets?" + new URLSearchParams({projectId});
  const {targetSet} = await api("GET", publishedPath);
  const scenes = targetSet.scenes.filter(s => s.enabled && s.trigger?.pointId === high.pointId);
  assert.equal(scenes.length, 2);
  function sceneFor(running) {
    const scene = scenes.find(s => s.trigger.value === String(running));
    assert.equal(scene.trigger.bindingId, high.bindingId);
    assert.equal(scene.steps.length, 1);
    return scene;
  }
  async function deniedEdge(value) {
    const scene = sceneFor(value);
    const query = new URLSearchParams({schemaVersion:"1",projectId,section:"audit",actorId:scene.trigger.systemId,
      action:"control.request",outcome:"denied",sourceId:"rules.automatic",requestId:scene.sceneId,
      reasonCode:"CONTROL_PERMIT_BLOCKED",limit:"10",fromUtc:new Date(Date.now()-60000).toISOString(),
      untilUtc:new Date(Date.now()+60000).toISOString()});
    const read = async () => (await api("GET","/api/v1/iam/administration?"+query)).audit;
    const before = new Set((await read()).map(r => r.auditId));
    await input("high", value);
    const row = await until(async () => (await read()).find(r => !before.has(r.auditId)),
      r => r?.context.reasonCode === "CONTROL_PERMIT_BLOCKED", "mode denial for " + scene.sceneId);
    evidence.deniedEdges.push({sceneId:scene.sceneId,auditId:row.auditId,reason:row.context.reasonCode});
  }
  async function completeRemote(running, matches) {
    const c = await until(async () => (await commands()).find(matches), c => c?.reasonCode === "CONTROL_PROTOCOL_FEEDBACK_MATCHED",
      "remote " + (running ? "start" : "stop") + " independent readback");
    assert.equal(c.status, "protocol_completed");
    assert.equal(c.target.feedback.pointId, "pump-feedback");
    const {sample, baselineSeconds, baselineNanos} = c.feedbackEvidence;
    assert.equal(sample.value, running);
    assert.ok(nanos({seconds:sample.receivedSeconds,nanos:sample.receivedNanos}) >
      nanos({seconds:baselineSeconds,nanos:baselineNanos}));
    await motor(running, "remoteExecute");
    const offset = 2 * (evidence.operatorCommands.length + evidence.automaticCommands.length);
    const wire = pumpFramePair((await frames()).slice(offset), running);
    return {commandId:c.commandId,targetId:c.target.targetId,actor:c.actor.actorId,
      system:c.actor.subjectType === "system",feedback:sample,wire};
  }

  await observed(auto.pointId, true);
  await input("automatic", false);
  for (const value of [true,false,true]) await input("high", value);
  await checkpoint("localManual", 0);
  await input("automatic", true);
  await input("high", true);
  await checkpoint("localAutoHeldHigh", 0);
  await input("high", false);
  await input("high", true);
  await motor(true, "highSwitch");
  await input("high", false);
  await motor(false, "highSwitch");
  await checkpoint("localAutoNewEdges", 2);

  await input("automatic", false);
  await input("remote", true);
  await control("report-pump-contacts");
  for (const value of [true,false,true]) await deniedEdge(value);
  await checkpoint("remoteManual", 2);
  const available = await until(() => api("GET", publishedPath), r => r.runtime?.length === 2 &&
    r.runtime.every(t => t.current), "both operator targets available in remote manual mode");
  evidence.manualTargets = available.runtime.map(({targetId,current}) => ({targetId,current}));
  for (const running of [true,false]) {
    const commandId = randomUUID(), targetId = sceneFor(running).steps[0].targetId;
    const request = {schemaVersion:1,projectId,commandId,idempotencyKey:commandId,targetId,parameter:{type:"none",value:""},
      configRevision:revisionId,sourceGeneration:"1",deadline:new Date(Date.now()+120000).toISOString()};
    const response = await api("POST", "/api/v1/control/commands", request);
    assert.equal(response.command.commandId, commandId);
    const completed = await completeRemote(running, c => c.commandId === commandId);
    assert.ok(!completed.system && completed.actor);
    evidence.operatorCommands.push(completed);
  }
  await input("automatic", true);
  await input("high", true);
  await delay(1200);
  await checkpoint("remoteAutoHeldHigh", 4);
  // Establish a low baseline in manual before evaluating the first remote automatic start.
  await input("automatic", false);
  await deniedEdge(false);
  await checkpoint("remoteManualReset", 4);
  await input("automatic", true);
  await control("report-pump-contacts");
  for (const running of [true,false]) {
    const scene = sceneFor(running);
    const trigger = await input("high", running);
    const c = await completeRemote(running, c => c.commandId.startsWith("s." + scene.sceneId + "."));
    assert.ok(c.system);
    assert.equal(c.actor, scene.trigger.systemId);
    assert.equal(c.targetId, scene.steps[0].targetId);
    evidence.automaticCommands.push({...c,sceneId:scene.sceneId,triggerReceived:trigger.receivedTime});
  }
  assert.equal((await commands()).length, 4);
  assert.equal((await frames()).length, 8);
  return {...evidence, independentFeedbacks:evidence.motor.length, centerCommands:4, controlFrames:8};
}

module.exports = {exerciseWellPumpMode};
