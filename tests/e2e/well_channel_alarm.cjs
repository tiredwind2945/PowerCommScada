"use strict";
const assert = require("node:assert/strict");

function wellChannelAlarm({profile, projectId, revisionId, readRules, history, until}) {
  const setting = profile.channelAlarm;
  const evidence = {ruleId:setting.ruleId, stages:[], events:[]};
  const read = async () => (await readRules([setting]))[0];
  const transitions = async () => (await history([setting]))[0];
  let baseline;

  function remember(name, row) {
    const {rule,state,channelState,nodeConnection} = row;
    assert.equal(rule.schemaVersion,9);
    assert.equal(rule.kind,"channelConnectionLost");
    assert.equal(rule.pointId,profile.pointId);
    assert.equal(rule.bindingId,profile.bindingId);
    assert.equal(rule.channelId,profile.channelId);
    for (const field of ["ruleId","severity","activationDelayMillis","recoveryDelayMillis"])
      assert.equal(rule[field],setting[field]);
    assert.equal(state.lastPoint,null);
    const stage = {name, active:state.active, synchronized:state.synchronized, indeterminate:state.indeterminate,
      pendingActive:state.pendingActive, occurrenceId:state.occurrenceId, connection:state.connection,
      channelState,nodeConnection};
    evidence.stages.push(stage);
    return stage;
  }

  async function running(name) {
    const row = await until(read, row => row?.channelState?.status==="current" &&
      row.channelState.evidence?.channel.state==="running" && row.state.connection?.connected===true &&
      row.state.synchronized && !row.state.indeterminate && !row.state.active, "running channel alarm " + name);
    const stage = remember(name,row);
    return stage;
  }

  async function online(name) {
    baseline = (await running(name)).connection.channel;
    assert.deepEqual(await transitions(), [], "connected sensor quality and level changes created a channel alarm");
  }

  async function outage() {
    const row = await until(read, row => row && (row.state.active ||
      (row.state.indeterminate && (row.channelState.status!=="current" ||
        row.channelState.evidence.channel.state!=="running"))), "channel loss or explicit loss of trusted continuity");
    const stage = remember("sensorDisconnected",row);
    if (!stage.active) {
      assert.deepEqual(await transitions(),[]);
      assert.equal(stage.pendingActive,null);
      evidence.firstDisconnectDisposition = "indeterminate";
      return false;
    }
    evidence.firstDisconnectDisposition = "activated";
    return true;
  }

  async function expectActivation(name) {
    const row = await until(read, row => row?.state.active && row.state.connection?.channel?.channel.state==="disconnected",
      "trusted disconnected channel persisted through its activation delay",20000);
    const stage = remember(name,row);
    const historyRows = await transitions();
    assert.equal(historyRows.length,1);
    const [activation] = historyRows;
    assert.equal(activation.kind,"activated");
    assert.equal(activation.occurrenceId,stage.occurrenceId);
    const proof = activation.connection.channel;
    assert.equal(proof.channel.state,"disconnected");
    assert.equal(proof.instanceId,baseline.instanceId);
    assert.equal(proof.sessionEpoch,baseline.sessionEpoch);
    assert.equal(proof.channel.generation,baseline.channel.generation);
    assert.ok(BigInt(proof.sequence)>BigInt(baseline.sequence));
    const nanos = t => BigInt(t.seconds)*1000000000n+BigInt(t.nanos);
    assert.ok(nanos(activation.processedTime)-nanos(activation.connection.observedTime)>=BigInt(setting.activationDelayMillis)*1000000n);
  }

  async function finish() {
    await running("restoredAfterPumpCycle");
    const events = await transitions();
    assert.deepEqual(events.map(t=>t.kind), ["activated","recovered"]);
    for (const event of events) {
      const proof = event.connection.channel;
      assert.equal(event.point,null);
      assert.equal(event.identity.streamId,"channel-connection");
      assert.equal(event.pointId,profile.pointId);
      assert.equal(event.ruleId,setting.ruleId);
      assert.equal(proof.projectId,projectId);
      assert.equal(proof.configRevision,revisionId);
      assert.equal(proof.nodeId,baseline.nodeId);
      assert.equal(proof.channel.channelId,profile.channelId);
      assert.equal(proof.channel.state,event.kind==="activated"?"disconnected":"running");
      assert.equal(proof.sessionEpoch,event.connection.sessionEpoch);
      assert.ok(proof.requestId && proof.sampledTime && BigInt(proof.sequence)>0n);
      assert.equal(event.occurrenceId,events[0].occurrenceId);
    }
    evidence.events = events;
  }
  return {evidence, online, outage, expectActivation, running, finish};
}

module.exports = {wellChannelAlarm};
