"use strict";
const assert = require("node:assert/strict");
const {setTimeout: delay} = require("node:timers/promises");

const nanos = t => BigInt(t.seconds)*1000000000n + BigInt(t.nanos);

// Uses the same runtime states, scoped directory and immutable transition history
// as the auxiliary application, with separate failures of the sensor and its transport.
async function exerciseWellLevelAlarms({api, control, until, current, frames, commands, profile,
    projectId, revisionId, floorId, areaId}) {
  const {pointId, bindingId, channelId, equipmentId, rules, qualityAlarm} = profile;
  const [warning, high] = rules;
  const evidence = {pointId, bindingId, channelId, equipmentId, unit:profile.unit, ioa:profile.ioa, rules, stages:[]};
  const fromSeconds = String(Math.floor(Date.now()/1000)-10);
  const activationMs = Math.max(...rules.map(r=>r.activationDelayMillis));
  const recoveryMs = Math.max(...rules.map(r=>r.recoveryDelayMillis));
  const readRules = async selected => {
    const body = await api("GET","/api/v1/alarms/states?"+new URLSearchParams({projectId}));
    return selected.map(({ruleId}) => body.states.find(row => row.rule.ruleId===ruleId));
  };
  const readStates = () => readRules(rules);
  function statesWhere(test, label) {
    return until(readStates, rows => rows.every(row => row && test(row)), label);
  }
  async function history(selected = rules) {
    return Promise.all(selected.map(async ({ruleId}) => {
      const query = new URLSearchParams({projectId, pointId, ruleId, configRevision:revisionId,
        fromSeconds, fromNanos:"0", throughSeconds:String(Math.floor(Date.now()/1000)+2),
        throughNanos:"0", timeBasis:"processed", limit:"100"});
      const result = await api("GET","/api/v1/alarms/history?"+query);
      assert.equal(result.nextAfterOrdinal,null);
      return result.events.map(row=>row.transition);
    }));
  }
  async function assertHistory(expected) {
    const rows = await history();
    assert.deepEqual(rows.map(events=>events.map(t=>t.kind)),expected);
    return rows;
  }
  const channel = require("./well_channel_alarm.cjs").wellChannelAlarm({profile, projectId, revisionId, readRules, history, until});
  evidence.channelAlarm = channel.evidence;
  const qualityEvidence = {ruleId:qualityAlarm.ruleId, stages:[]};
  evidence.qualityAlarm = qualityEvidence;
  async function qualityStage(name, accepts) {
    const [row] = await until(() => readRules([qualityAlarm]),
      ([record]) => record && accepts(record.state), "quality alarm " + name);
    const {state,rule} = row;
    assert.equal(rule.kind,"qualityAbnormal");
    for (const field of ["ruleId","severity","activationDelayMillis","recoveryDelayMillis"])
      assert.equal(rule[field],qualityAlarm[field]);
    assert.equal(rule.pointId,pointId);assert.equal(rule.bindingId,bindingId);assert.equal(rule.channelId,channelId);
    qualityEvidence.stages.push({name,active:state.active,synchronized:state.synchronized,indeterminate:state.indeterminate,
      pendingActive:state.pendingActive,occurrenceId:state.occurrenceId,receivedTime:state.lastPoint?.receivedTime,
      millimetres:state.lastPoint?.value.value,quality:state.lastPoint?.quality});
    return state;
  }
  async function qualityHistory(expected) {
    const [entries] = await history([qualityAlarm]);
    assert.deepEqual(entries.map(entry=>entry.kind),expected);
    return entries;
  }
  const settledQuality = (active, validity) => state => state.synchronized && !state.indeterminate &&
    state.active===active && state.pendingActive===null && state.lastPoint?.quality.validity===validity;
  function mark(name, rows) {
    evidence.stages.push({name,states:rows.map(({rule,state,channelState})=>({
      ruleId:rule.ruleId, active:state.active, indeterminate:state.indeterminate,
      synchronized:state.synchronized, pendingActive:state.pendingActive, occurrenceId:state.occurrenceId,
      millimetres:state.lastPoint?.value?.value, quality:state.lastPoint?.quality?.validity,
      receivedTime:state.lastPoint?.receivedTime, channel:channelState?.evidence?.channel?.state
    }))});
  }
  async function sample(mm, quality="good") {
    const sent = await control("well-level-mm",{millimetres:mm,quality});
    assert.equal(sent.submitted,true);
    return statesWhere(({state}) => state.lastPoint?.value.value===mm &&
      state.lastPoint.bindingId===bindingId && (quality==="good"
        ? state.synchronized && !state.indeterminate && state.lastPoint.quality.validity==="good"
        : state.indeterminate && state.lastPoint.quality.validity!=="good"),"alarm consumers saw "+mm+" mm "+quality);
  }
  const records = await statesWhere(({state})=>state.synchronized && !state.indeterminate &&
    state.lastPoint?.bindingId===bindingId && state.lastPoint.value.value===300,"initial published mm value");
  for (let i=0;i<rules.length;i++) {
    const {rule,state} = records[i], spec=rules[i];
    assert.equal(rule.pointId,pointId);assert.equal(rule.bindingId,bindingId);assert.equal(rule.channelId,channelId);
    for (const name of ["ruleId","severity","threshold","hysteresis","activationDelayMillis","recoveryDelayMillis"])
      assert.equal(rule[name],spec[name]);
    assert.equal(state.active,false);
  }
  const detail = await api("GET","/api/v2/equipment/detail?"+new URLSearchParams({projectId,equipmentId}));
  assert.equal(detail.revisionId,revisionId);
  const device=detail.directory.equipment.find(e=>e.equipmentId===equipmentId);
  assert.ok(device?.pointBindings.some(b=>b.pointId===pointId));
  assert.equal(device.areaId,areaId);
  const room=detail.directory.areas.find(a=>a.areaId===areaId);
  const floor=detail.directory.areas.find(a=>a.areaId===room?.parentAreaId);
  assert.equal(floor?.areaId,floorId);assert.equal(floor.type,"floor");
  evidence.location={device:device.name,areaId,room:room.name,floorId,floor:floor.name};
  mark("baseline",records);
  await channel.online("initialRunning");

  await qualityStage("baseline",settledQuality(false,"good"));
  const shortBad=await sample(300,"invalid");
  const shortGood=await sample(300);
  const shortNanos=nanos(shortGood[0].state.lastPoint.receivedTime)-nanos(shortBad[0].state.lastPoint.receivedTime);
  assert.ok(shortNanos>0n && shortNanos<BigInt(qualityAlarm.activationDelayMillis)*1000000n);
  qualityEvidence.shortBadReading={received:shortBad[0].state.lastPoint.receivedTime,
    restored:shortGood[0].state.lastPoint.receivedTime,durationNanos:shortNanos.toString()};
  await qualityStage("briefFaultCleared",settledQuality(false,"good"));
  const transient=await sample(high.threshold+20);
  assert.ok(transient.every(({state})=>state.pendingActive===true && !state.active));
  mark("shortExcursionPending",transient);
  const clear=await sample(warning.threshold-warning.hysteresis-10);
  const width=nanos(clear[0].state.lastPoint.receivedTime)-nanos(transient[0].state.lastPoint.receivedTime);
  assert.ok(width>=0n && width<BigInt(Math.min(...rules.map(r=>r.activationDelayMillis)))*1000000n);
  evidence.transientDurationNanos=width.toString();
  await delay(activationMs+300);
  await assertHistory([[],[]]);
  await qualityHistory([]);
  mark("shortExcursionCleared",clear);

  const warningPending=await sample(warning.threshold);
  assert.equal(warningPending[0].state.pendingActive,true);
  const warningOnly = await statesWhere(({rule,state})=>state.active===(rule.ruleId===warning.ruleId)
    && state.pendingActive===null,"only warning activated after dwell");
  const warningOccurrence=warningOnly[0].state.occurrenceId;
  assert.ok(warningOccurrence);
  for(const mm of [warning.threshold-1,warning.threshold+1,warning.threshold-warning.hysteresis+1]) {
    const rows=await sample(mm);
    assert.equal(rows[0].state.occurrenceId,warningOccurrence);
    assert.ok(rows[0].state.active && !rows[1].state.active);
  }
  await delay(recoveryMs+300);
  mark("warningHoldsInsideBand",await readStates());
  await assertHistory([["activated"],[]]);

  const highPending=await sample(high.threshold);
  assert.equal(highPending[1].state.pendingActive,true);
  const both=await statesWhere(({state})=>state.active && state.pendingActive===null,"both severity levels active");
  mark("sustainedHighLimit",both);
  const occurrences=both.map(({state})=>state.occurrenceId);
  assert.equal(occurrences[0],warningOccurrence);assert.ok(occurrences[1]);assert.notEqual(occurrences[0],occurrences[1]);
  function stillActive(rows) {
    assert.deepEqual(rows.map(({state})=>state.active),[true,true]);
    assert.deepEqual(rows.map(({state})=>state.occurrenceId),occurrences);
  }
  for (const mm of [high.threshold-1,high.threshold+1,high.threshold-high.hysteresis+1]) stillActive(await sample(mm));
  await delay(recoveryMs+300);
  stillActive(await readStates());
  const low=warning.threshold-warning.hysteresis;
  const validLow=await sample(low);
  stillActive(validLow);assert.ok(validLow.every(({state})=>state.pendingActive===false));
  mark("beforeQualityChange",validLow);
  const invalidLow=await sample(low,"invalid");
  stillActive(invalidLow);
  const validLowNanos=nanos(invalidLow[0].state.lastPoint.receivedTime)-nanos(validLow[0].state.lastPoint.receivedTime);
  assert.ok(validLowNanos>=0n && validLowNanos<BigInt(Math.min(...rules.map(r=>r.recoveryDelayMillis)))*1000000n);
  await delay(recoveryMs+300);
  const poor=await readStates();
  stillActive(poor);assert.ok(poor.every(({state})=>state.indeterminate && state.pendingActive===null));
  mark("invalidLowReading",poor);
  await assertHistory([["activated"],["activated"]]);

  const firstFault=await qualityStage("activeWithHighLevelAlarms",settledQuality(true,"bad"));
  await channel.online("invalidSensorReading");
  const invalidRepeat=await sample(low+1,"invalid");
  stillActive(invalidRepeat);
  await qualityStage("continuedFault",s=>settledQuality(true,"bad")(s) && s.lastPoint.value.value===low+1 &&
    s.occurrenceId===firstFault.occurrenceId);
  await qualityHistory(["activated"]);
  stillActive(await sample(high.threshold+10));
  await qualityStage("firstRecovery",settledQuality(false,"good"));
  await qualityHistory(["activated","recovered"]);
  await channel.online("beforePhysicalDisconnection");
  await control("well-level-disconnect");
  const offline=await statesWhere(({state,channelState})=>state.indeterminate || !state.synchronized
    || ["disconnected","connecting","stopped","error"].includes(channelState?.evidence?.channel?.state),
    "real IEC104 channel became unavailable");
  const deviceStatus=await control("status");
  assert.equal(deviceStatus.wellLevelRunning,false);assert.equal(deviceStatus.secondaryClients,0);
  assert.equal(deviceStatus.deviceRunning,true);assert.ok(deviceStatus.clients>0);
  const unavailableSwitch=row=>["stale","unavailable"].includes(row.availability);
  const contact=await until(()=>current("well-high"),unavailableSwitch,"original switch unavailable with incomplete node snapshot");
  evidence.duringSensorOutage={pumpClients:deviceStatus.clients,sensorClients:deviceStatus.secondaryClients,
    switchAvailability:contact.availability,lastSwitchValue:contact.point?.value?.value??null,
    switchQuality:contact.point?.quality??null,switchGeneration:contact.point?.sourceGeneration??null,switchChanges:[]};
  stillActive(offline);
  const band=high.threshold-high.hysteresis+2;
  evidence.outageWindow={fromMillis:Date.now()};
  evidence.offlineOnlyMm=band+17;
  assert.equal((await control("well-level-mm",{millimetres:evidence.offlineOnlyMm,quality:"good"})).submitted,true);
  for(const value of [true,false]) {
    const submitted=await control("update",{ioa:1008,value});
    assert.ok(submitted.clients>0 && !submitted.wellLevelRunning && submitted.secondaryClients===0);
    await delay(recoveryMs+300);
    const observed=await current("well-high");
    assert.ok(unavailableSwitch(observed));
    const issued=await commands(), wire=await frames();
    assert.deepEqual(issued,[]);assert.deepEqual(wire,[]);
    evidence.duringSensorOutage.switchChanges.push({submittedValue:value,availability:observed.availability,
      commands:issued.length,deviceFrames:wire.length});
  }
  assert.equal((await control("well-level-mm",{millimetres:band,quality:"good"})).submitted,true);
  await delay(recoveryMs+300);
  await assertHistory([["activated"],["activated"]]);
  const held=await readStates();
  stillActive(held);mark("disconnected",held);
  await qualityStage("transportUnavailable",s=>s.indeterminate && !s.active && !s.synchronized);
  await qualityHistory(["activated","recovered"]);
  const firstCutActivated=await channel.outage();
  evidence.outageWindow.throughMillis=Date.now();
  if (!firstCutActivated) {
    // Establish a real running transport before its first measurement. Losing this connection
    // then needs no point-stream invalidation and leaves the TLS channel proofs comparable.
    assert.equal((await control("well-level-withhold-first-value")).requested,true);
    await control("well-level-reconnect");
    await channel.online("runningWithoutFirstReading");
    const onlineStatus=await control("status");
    assert.ok(onlineStatus.wellLevelRunning && onlineStatus.secondaryClients>0 && onlineStatus.clients>0);
    const unread=await current(pointId);
    assert.ok(["stale","unavailable"].includes(unread.availability));
    evidence.channelAlarm.beforeFirstReading={sensorClients:onlineStatus.secondaryClients,
      pumpClients:onlineStatus.clients,pointAvailability:unread.availability};
    await control("well-level-disconnect");
    const cut=await control("status");
    assert.ok(!cut.wellLevelRunning && cut.secondaryClients===0 && cut.clients>0);
  }
  await channel.expectActivation(firstCutActivated?"firstDisconnectionActivated":"disconnectionBeforeFirstReadingActivated");
  await assertHistory([["activated"],["activated"]]);
  await qualityHistory(["activated","recovered"]);
  assert.deepEqual(await commands(),[]);assert.deepEqual(await frames(),[]);
  if (!firstCutActivated) {
    assert.equal((await control("well-level-mm",{millimetres:band,quality:"good"})).submitted,true);
  }
  await control("well-level-reconnect");
  const back = await statesWhere(({state})=>state.synchronized && !state.indeterminate && state.lastPoint?.value.value===band,
    "general interrogation read actual sensor on reconnect");
  stillActive(back);mark("reconnectedInsideBand",back);
  await qualityStage("transportRestored",settledQuality(false,"good"));
  await channel.running("sensorReconnected");
  await qualityHistory(["activated","recovered"]);
  const highRecovery=await sample(high.threshold-high.hysteresis);
  stillActive(highRecovery);assert.equal(highRecovery[1].state.pendingActive,false);
  const firstRecovery=await statesWhere(({rule,state})=>state.active===(rule.ruleId===warning.ruleId)
    && state.pendingActive===null,"high-limit occurrence recovered after its own delay");
  mark("highLimitRecovered",firstRecovery);
  const warningRecovery=await sample(low);
  assert.equal(warningRecovery[0].state.active,true);assert.equal(warningRecovery[0].state.pendingActive,false);
  const normal=await statesWhere(({state})=>!state.active && state.pendingActive===null,"warning occurrence recovered after dwell");
  mark("warningRecovered",normal);
  await sample(low-1);
  const transitions=await assertHistory([["activated","recovered"],["activated","recovered"]]);
  evidence.events=transitions.map((events,i)=>{
    const [activation,recovery]=events;
    const first=(i===0?warningPending:highPending)[i].state.lastPoint.receivedTime;
    const last=(i===0?warningRecovery:highRecovery)[i].state.lastPoint.receivedTime;
    assert.ok(nanos(activation.processedTime)-nanos(first)>=BigInt(rules[i].activationDelayMillis)*1000000n);
    assert.ok(nanos(recovery.processedTime)-nanos(last)>=BigInt(rules[i].recoveryDelayMillis)*1000000n);
    for (const t of events) {
      assert.equal(t.occurrenceId,occurrences[i]);assert.equal(t.pointId,pointId);
      assert.equal(t.configRevision,revisionId);assert.equal(t.point.bindingId,bindingId);
    }
    return {ruleId:rules[i].ruleId,occurrenceId:occurrences[i],transitions:events.map(t=>({
      kind:t.kind,transitionId:t.transitionId,sequence:t.sequence,receivedTime:t.point.receivedTime,
      processedTime:t.processedTime,millimetres:t.point.value.value}))};
  });
  assert.deepEqual(await commands(),[]);assert.deepEqual(await frames(),[]);
  const highSwitch=await until(()=>current("well-high"),row=>row.availability==="current" &&
    row.point?.value.value===false,"fresh low switch after sensor reconnection");
  evidence.switchAfterReconnect={availability:highSwitch.availability,value:highSwitch.point.value.value,
    sourceGeneration:highSwitch.point.sourceGeneration};
  evidence.commandsDuringLevelExcursions=0;evidence.deviceFramesDuringLevelExcursions=0;
  console.log("PASS: level alarm cycle and unavailable switch edges, zero pump frames including after reconnection");

  const cycleMm=low-1;
  const invalidBefore=await sample(cycleMm,"invalid");
  const connected=async()=>{
    const status=await control("status");
    assert.ok(status.wellLevelRunning && status.secondaryClients>0 && status.deviceRunning && status.clients>0);
    return {sensorClients:status.secondaryClients,pumpClients:status.clients};
  };
  mark("invalidBeforeSwitchCycle",invalidBefore);
  const secondFault=await qualityStage("activeBeforePumpCycle",settledQuality(true,"bad"));
  assert.ok(secondFault.occurrenceId && firstFault.occurrenceId && secondFault.occurrenceId!==firstFault.occurrenceId);
  evidence.switchCycleWithInvalidLevel={before:await connected()};
  async function finishPumpCycle(results) {
    const invalidAfter=await readStates();
    for (const {state} of invalidAfter) {
      assert.ok(state.indeterminate && !state.active);
      assert.equal(state.lastPoint.value.value,cycleMm);
      assert.notEqual(state.lastPoint.quality.validity,"good");
    }
    mark("invalidAfterSwitchCycle",invalidAfter);
    await qualityStage("activeAfterPumpCycle",s=>settledQuality(true,"bad")(s) && s.occurrenceId===secondFault.occurrenceId);
    const cycle=evidence.switchCycleWithInvalidLevel;
    cycle.after=await connected();
    cycle.commands=results.map(({action,commandId,independentFeedback})=>({action,commandId,independentFeedback}));
    const issued=await commands(),wire=await frames();
    assert.deepEqual(issued.map(c=>c.commandId).sort(),results.map(c=>c.commandId).sort());
    assert.equal(wire.length,4);
    mark("qualityRestoredAfterPumpCycle",await sample(cycleMm));
    await delay(recoveryMs+300);
    await qualityStage("finalRecovery",settledQuality(false,"good"));
    const faults=await qualityHistory(["activated","recovered","activated","recovered"]);
    qualityEvidence.events=faults.map(t=>{
      const active=t.kind==="activated";
      assert.equal(t.projectId,projectId);assert.equal(t.configRevision,revisionId);
      assert.equal(t.ruleId,qualityAlarm.ruleId);assert.equal(t.pointId,pointId);
      assert.equal(t.point.bindingId,bindingId);assert.equal(t.point.channelId,channelId);
      assert.equal(t.point.quality.validity,active?"bad":"good");
      assert.ok(nanos(t.processedTime)-nanos(t.point.receivedTime)>=
        BigInt(active?qualityAlarm.activationDelayMillis:qualityAlarm.recoveryDelayMillis)*1000000n);
      return {kind:t.kind,occurrenceId:t.occurrenceId,transitionId:t.transitionId,sequence:t.sequence,
        bindingId:t.point.bindingId,channelId:t.point.channelId,millimetres:t.point.value.value,quality:t.point.quality,
        receivedTime:t.point.receivedTime,processedTime:t.processedTime};
    });
    assert.deepEqual(faults.map(t=>t.occurrenceId),[firstFault.occurrenceId,firstFault.occurrenceId,secondFault.occurrenceId,secondFault.occurrenceId]);
    await assertHistory([["activated","recovered"],["activated","recovered"]]);
    assert.deepEqual((await commands()).map(c=>c.commandId).sort(),results.map(c=>c.commandId).sort());
    assert.deepEqual(await frames(),wire);
    await channel.finish();
    evidence.sampleHistory=await require("./well_level_history.cjs").readWellLevelHistory({api,until,projectId,revisionId,profile,evidence});
  }
  return {evidence,finishPumpCycle};
}
module.exports={exerciseWellLevelAlarms};
