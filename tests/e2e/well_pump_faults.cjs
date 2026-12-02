"use strict";

const assert = require("node:assert/strict");

async function exerciseWellPumpFaults({api, control, until, current, frames, commands, projectId, revisionId, profile}) {
  const {motorPowerFault, controlCircuitFault, high, summary} = profile.signals;
  const faults = [motorPowerFault, controlCircuitFault];
  const contacts = ["motorPowerFault", "controlCircuitFault"];
  const input = (contact, value) => control("terminal-input", {contact, value});
  const scope = new URLSearchParams({projectId});
  const fromSeconds = String(Math.floor(Date.now() / 1000) - 1);
  const evidence = {samples:[], motor:[], permissions:[], history:{}};
  async function observed(pointId, value, after) {
    const row = await until(() => current(pointId), row => {
      const p = row.point;
      if (row.configRevision !== revisionId || row.availability !== "current" ||
          p?.quality.validity !== "good" || p.value.value !== value) return false;
      return !after || Number(p.receivedTime.seconds) > Number(after.seconds) ||
        (p.receivedTime.seconds === after.seconds && p.receivedTime.nanos > after.nanos);
    }, pointId + " = " + value);
    return row.point;
  }
  const detail = await api("GET", "/api/v2/equipment/detail?" + new URLSearchParams({projectId,equipmentId:profile.pumpEquipmentId}));
  const pump = detail.directory.equipment.find(device => device.equipmentId === profile.pumpEquipmentId);
  const room = detail.directory.areas.find(area => area.areaId === pump.areaId);
  const floor = detail.directory.areas.find(area => area.areaId === room.parentAreaId);
  assert.equal(detail.revisionId, revisionId);
  assert.equal(floor.type, "floor");
  for (const f of faults) assert.ok(pump.pointBindings.some(b => b.slotId === f.slotId && b.pointId === f.pointId));
  evidence.pump = {equipmentId:pump.equipmentId, areaId:room.areaId, floorId:floor.areaId,
    contacts:faults.map(({pointId,slotId,bindingId,ioa}) => ({pointId,slotId,bindingId,ioa}))};
  async function snapshot(stage, active, highWater) {
    const signals = [...faults, summary];
    const expected = [...active, highWater];
    const aggregate = await observed("pump-fault", active.some(Boolean));
    assert.equal(aggregate.bindingId, "pump-fault-in");
    const rows = await until(async () => {
      const {states} = await api("GET", "/api/v1/alarms/states?" + scope);
      return signals.map(s => states.find(row => row.rule.ruleId === s.ruleId));
    }, rows => rows.every((r,i) => r?.state.synchronized && !r.state.indeterminate && r.state.active === expected[i] &&
        r.state.lastPoint?.quality.validity === "good" && r.state.lastPoint.value.value === expected[i]), stage);
    const alarms = rows.map(({rule,state},i) => {
      assert.equal(rule.pointId, signals[i].pointId);
      assert.equal(rule.bindingId, signals[i].bindingId);
      assert.equal(state.lastPoint.bindingId, rule.bindingId);
      assert.equal(state.lastPoint.channelId, aggregate.channelId);
      return {ruleId:rule.ruleId, active:state.active, occurrenceId:state.occurrenceId, receivedTime:state.lastPoint.receivedTime};
    });
    evidence.samples.push({stage, aggregate:aggregate.value.value, alarms});
    return alarms;
  }
  async function action(contact, value, running, source) {
    const {terminal} = await input(contact, value);
    const sequence = evidence.motor.length + 1;
    assert.equal(terminal.actions.length, sequence);
    assert.equal(terminal.drive, running);
    assert.equal(terminal.running, !running);
    const drive = terminal.actions.at(-1);
    assert.equal(drive.source, source);
    const state = await until(() => control("status"), s => s.terminal.running === running && s.terminal.feedbacks.length === sequence,
      "independent motor contact " + sequence);
    const feedback = state.terminal.feedbacks.at(-1);
    assert.equal(feedback.sequence, drive.sequence);
    assert.equal(feedback.running, running);
    assert.equal(feedback.source, "motorContact");
    assert.ok(Date.parse(feedback.atUtc) > Date.parse(drive.atUtc));
    const point = await observed("pump-feedback", running);
    evidence.motor.push({drive,feedback,bindingId:point.bindingId,receivedTime:point.receivedTime});
  }
  async function permissions(blocked) {
    const report = await until(() => api("GET", "/api/v1/control/published-targets?" + scope),
      result => result.runtime?.length === 2 && result.runtime.every(t => blocked ?
        !t.current && t.reasonCode === "CONTROL_FAULT_BLOCKED" : t.current), "remote targets reflect pump fault");
    assert.deepEqual(report.runtime.map(t => t.targetId).sort(), ["pump-start","pump-stop"]);
    evidence.permissions.push(report.runtime.map(({targetId,current,reasonCode}) => ({targetId,current,reasonCode})));
  }
  await snapshot("initial", [false,false], false);
  for (const first of [0,1]) {
    const second = 1-first, name = contacts[first], active = [false,false];
    await action("high", true, true, "highSwitch");
    const wet = (await snapshot(name + ":running", active, true))[2].occurrenceId;
    await action(name, true, false, "interlock");
    active[first] = true;
    assert.equal((await snapshot(name + ":tripped", active, true))[2].occurrenceId, wet);
    await input(contacts[second], true);
    active[second] = true;
    const both = await snapshot(name + ":both", active, true);
    assert.equal(both[2].occurrenceId, wet);
    await input("remote", true);
    await control("report-pump-contacts");
    await permissions(true);
    await input(name, false);
    active[first] = false;
    const remaining = await snapshot(name + ":oneRemains", active, true);
    assert.equal(remaining[second].occurrenceId, both[second].occurrenceId);
    assert.equal(remaining[2].occurrenceId, wet);
    await permissions(true);
    await input("remote", false);
    await observed("pump-remote", false);
    await input("high", false);
    await snapshot(name + ":blockedDry", active, false);
    const held = await input("high", true);
    assert.equal(held.terminal.drive, false);
    const highBeforeRelease = await observed(high.pointId, true);
    await snapshot(name + ":blockedHigh", active, true);
    await input("remote", true);
    await permissions(true);
    await input(contacts[second], false);
    active[second] = false;
    await snapshot(name + ":clearedHigh", active, true);
    await permissions(false);
    await input("high", true);
    await observed(high.pointId, true, highBeforeRelease.receivedTime);
    await input("remote", false);
    await observed("pump-remote", false);
    const repeated = await input("high", true);
    assert.equal(repeated.terminal.actions.length, evidence.motor.length);
    assert.equal(repeated.terminal.running, false);
    await input("high", false);
    await snapshot(name + ":reset", active, false);
  }
  await action("high", true, true, "highSwitch");
  await action("high", false, false, "highSwitch");
  for (const f of faults) {
    const query = new URLSearchParams({projectId,configRevision:revisionId,pointId:f.pointId,ruleId:f.ruleId,
      timeBasis:"processed",fromSeconds,fromNanos:"0",throughSeconds:String(Math.floor(Date.now()/1000)+1),throughNanos:"0",limit:"100"});
    const page = await api("GET", "/api/v1/alarms/history?" + query);
    assert.equal(page.nextAfterOrdinal, null);
    const events = page.events.map(({transition:t}) => {
      assert.equal(t.pointId, f.pointId);
      assert.equal(t.point.bindingId, f.bindingId);
      return {kind:t.kind,occurrenceId:t.occurrenceId,transitionId:t.transitionId,receivedTime:t.point.receivedTime};
    });
    assert.deepEqual(events.map(e => e.kind), ["activated","recovered","activated","recovered"]);
    assert.equal(events[0].occurrenceId, events[1].occurrenceId);
    assert.equal(events[2].occurrenceId, events[3].occurrenceId);
    assert.notEqual(events[0].occurrenceId, events[2].occurrenceId);
    evidence.history[f.ruleId] = events;
  }
  const final = (await control("status")).terminal;
  assert.ok(!final.failed && !final.drive && !final.running && !final.pumpFault);
  assert.equal(final.actions.length, evidence.motor.length);
  assert.equal(final.feedbacks.length, evidence.motor.length);
  assert.deepEqual(await commands(), []);
  assert.deepEqual(await frames(), []);
  return {...evidence,localActions:final.actions.length,independentFeedbacks:final.feedbacks.length,centerCommands:0,controlFrames:0};
}

module.exports = {exerciseWellPumpFaults};
