"use strict";

const assert = require("node:assert/strict");
const {setTimeout: delay} = require("node:timers/promises");

async function exerciseWellTerminal({api, control, until, current, frames, commands, projectId, revisionId, profile, reauthenticate}) {
  const {high, wet, fault, summary, auto} = profile.signals;
  const alarms = [wet, fault, summary];
  const fromSeconds = String(Math.floor(Date.now()/1000)-2);
  const evidence = {waterStates:[], localSteps:[]};
  const status = () => control("status");
  const input = (contact, value) => control("terminal-input", {contact,value});
  const snapshots = () => api("GET", "/api/v1/alarms/states?" + new URLSearchParams({projectId}));
  async function observed(pointId, value) {
    const row = await until(() => current(pointId), r => r.configRevision===revisionId && r.availability==="current"
      && r.point?.quality.validity==="good" && r.point.value.value===value, pointId+" = "+value,30000);
    return row.point;
  }
  async function waterState(name, highWater, flooded, broken) {
    const total = highWater || flooded;
    const [highPoint, wetPoint, faultPoint, totalPoint] = await Promise.all([
      observed(high.pointId,highWater), observed(wet.pointId,flooded), observed(fault.pointId,broken), observed(summary.pointId,total)
    ]);
    const values = [flooded,broken,total];
    const read = async () => {
      const {states} = await snapshots();
      return alarms.map(signal => states.find(row => row.rule.ruleId===signal.ruleId));
    };
    const rows = await until(read, rows => rows.every((r,i) => r?.state.synchronized && !r.state.indeterminate
      && r.state.active===values[i] && r.state.lastPoint?.value.value===values[i]), name+" water alarm states");
    const points = [highPoint,wetPoint,faultPoint,totalPoint].map((p,i) => {
      assert.equal(p.bindingId,[high,wet,fault,summary][i].bindingId);
      assert.equal(p.channelId,highPoint.channelId);
      return {pointId:p.pointId,bindingId:p.bindingId,value:p.value.value,quality:p.quality,receivedTime:p.receivedTime};
    });
    const occurrences = rows.map(({rule,state},i) => {
      assert.equal(rule.kind,"booleanEquals");assert.equal(rule.booleanValue,true);
      assert.equal(rule.pointId,alarms[i].pointId);assert.equal(rule.bindingId,alarms[i].bindingId);
      return {ruleId:rule.ruleId,active:state.active,occurrenceId:state.occurrenceId};
    });
    evidence.waterStates.push({name,points,occurrences});
    return occurrences[2].occurrenceId;
  }
  async function history(signal) {
    const query = new URLSearchParams({projectId,configRevision:revisionId,ruleId:signal.ruleId,pointId:signal.pointId,
      fromSeconds,fromNanos:"0",throughSeconds:String(Math.floor(Date.now()/1000)+2),throughNanos:"0",timeBasis:"processed",limit:"100"});
    const page = await api("GET","/api/v1/alarms/history?"+query);
    assert.equal(page.nextAfterOrdinal,null);
    return page.events.map(({transition:t}) => {
      assert.equal(t.pointId,signal.pointId);assert.equal(t.point.bindingId,signal.bindingId);
      return {kind:t.kind,transitionId:t.transitionId,occurrenceId:t.occurrenceId,receivedTime:t.point.receivedTime};
    });
  }
  async function ownership(remote) {
    const report = await until(() => api("GET","/api/v1/control/published-targets?"+new URLSearchParams({projectId})),
      r => r.capabilities?.automaticProtocolScenes && r.runtime?.length===2 && r.runtime.every(t=>remote
        ? t.current : !t.current && t.reasonCode==="CONTROL_REMOTE_REQUIRED"), "pump ownership remote="+remote,30000);
    assert.equal(report.targetSet.scenes.filter(s=>s.enabled && s.trigger.pointId===high.pointId).length,2);
    return report.runtime.map(({targetId,current,reasonCode})=>({targetId,current,reasonCode}));
  }
  async function location(equipmentId, signals) {
    const detail = await api("GET","/api/v2/equipment/detail?"+new URLSearchParams({projectId,equipmentId}));
    assert.equal(detail.revisionId,revisionId);
    const device=detail.directory.equipment.find(e=>e.equipmentId===equipmentId);
    const slots = signals.map(({pointId,slotId,ioa}) => {
      assert.ok(device.pointBindings.some(b=>b.pointId===pointId && b.slotId===slotId));
      return {pointId,slotId,ioa};
    });
    const room=detail.directory.areas.find(a=>a.areaId===device.areaId);
    const floor=detail.directory.areas.find(a=>a.areaId===room.parentAreaId);
    assert.equal(floor.type,"floor");
    return {equipmentId,areaId:room.areaId,floorId:floor.areaId,slots};
  }
  evidence.probe=await location(profile.probeEquipmentId,[wet,fault]);
  evidence.terminal=await location(profile.terminalEquipmentId,[summary]);
  evidence.pump=await location(profile.pumpEquipmentId,[high,auto]);
  assert.equal(evidence.probe.areaId,profile.trenchAreaId);
  assert.equal(evidence.probe.floorId,evidence.pump.floorId);
  assert.equal(evidence.terminal.areaId,evidence.pump.areaId);
  evidence.localOwnership=await ownership(false);
  await observed(auto.pointId,true);
  await waterState("dry",false,false,false);
  await input("probeFault",true);
  await waterState("probeFaultOnly",false,false,true);
  await input("probeFault",false);
  await waterState("probeRepaired",false,false,false);
  let count=0;
  async function localSwitch(value, offline) {
    const sent=await input("high",value); const t=sent.terminal;
    assert.equal(sent.scadaRunning,!offline);assert.ok(sent.forwardRunning && sent.clients>0);
    assert.equal(t.actions.length,++count);assert.equal(t.drive,value);assert.equal(t.running,!value);
    assert.equal(t.actions.at(-1).source,"highSwitch");
    const done=await until(status,s=>s.terminal.running===value && s.terminal.feedbacks.length===count,"independent motor contact");
    const action=done.terminal.actions.at(-1), feedback=done.terminal.feedbacks.at(-1);
    assert.equal(done.scadaRunning,!offline);assert.equal(feedback.source,"motorContact");
    assert.equal(feedback.running,value);assert.equal(feedback.sequence,action.sequence);
    assert.ok(Date.parse(feedback.atUtc)>Date.parse(action.atUtc));
    evidence.localSteps.push({scadaRunning:done.scadaRunning,action,feedback});
    if (!offline) await observed("pump-feedback",value);
  }
  for (const first of ["wet","high"]) {
    const wetFirst=first==="wet";
    if (wetFirst) await input("wet",true); else await localSwitch(true,false);
    const occurrence=await waterState(first+"Alone",!wetFirst,wetFirst,false);
    assert.ok(occurrence);
    if (wetFirst) {
      assert.equal((await status()).terminal.actions.length,count);
      await localSwitch(true,false);
    } else await input("wet",true);
    assert.equal(await waterState(first+"ThenBoth",true,true,false),occurrence);
    if (wetFirst) await input("wet",false); else await localSwitch(false,false);
    assert.equal(await waterState(first+"Cleared",wetFirst,!wetFirst,false),occurrence);
    if (wetFirst) await localSwitch(false,false); else await input("wet",false);
    await waterState(first+"CycleDry",false,false,false);
  }
  const priorEvents=await Promise.all(alarms.map(history));
  for (const [i,events] of priorEvents.entries()) {
    const pairs=i===1?1:2;
    assert.deepEqual(events.map(e=>e.kind),Array.from({length:pairs},()=>["activated","recovered"]).flat());
    assert.equal(new Set(events.map(e=>e.occurrenceId)).size,pairs);
    for(let j=0;j<events.length;j+=2) assert.equal(events[j].occurrenceId,events[j+1].occurrenceId);
  }
  assert.deepEqual(await frames(),[]);assert.deepEqual(await commands(),[]);
  const stopped=await control("scada-stop");
  assert.ok(stopped.scadaStopped && stopped.forwardRunning && stopped.clients>0);
  evidence.centerStopped={scadaStopped:stopped.scadaStopped,forwardRunning:stopped.forwardRunning,deviceClients:stopped.clients};
  await input("maintenance",true);
  let held=await input("high",true);
  assert.ok(held.terminal.waterSummary && held.terminal.maintenance);
  assert.equal(held.terminal.drive,false);
  evidence.maintenance={high:held.terminal.high,waterSummary:held.terminal.waterSummary,driveWhileTagged:held.terminal.drive};
  held=await input("maintenance",false);
  assert.equal(held.terminal.actions.length,count);assert.equal(held.terminal.drive,false);
  evidence.maintenance.driveAfterRelease=held.terminal.drive;
  await input("high",false);
  await localSwitch(true,true);
  assert.equal((await input("high",true)).terminal.actions.length,count);
  await localSwitch(false,true);
  assert.equal((await input("high",false)).terminal.actions.length,count);
  await localSwitch(true,true);
  const handoff=await input("remote",true);
  assert.ok(handoff.scadaStopped && handoff.terminal.remote && handoff.terminal.high && handoff.terminal.running);
  assert.equal(handoff.terminal.actions.length,count);
  await control("scada-start");await reauthenticate();
  const freshHigh=await observed(high.pointId,true);
  await observed("pump-feedback",true);
  const resyncedOccurrence=await waterState("resyncedHigh",true,false,false);
  assert.ok(resyncedOccurrence);
  assert.deepEqual(await history(summary),priorEvents[2],"resync must not create offline alarm history");
  assert.equal((await control("report-pump-contacts")).requested,true);
  evidence.recoveredOwnership=await ownership(true);
  await input("high",true);
  const repeated=await until(()=>current(high.pointId),r=>r.availability==="current" && r.point?.value.value===true &&
    (Number(r.point.receivedTime.seconds)>Number(freshHigh.receivedTime.seconds) ||
     (r.point.receivedTime.seconds===freshHigh.receivedTime.seconds && r.point.receivedTime.nanos>freshHigh.receivedTime.nanos)),
    "fresh duplicate high-water sample after center restart");
  await delay(1500);
  assert.deepEqual(await commands(),[]);assert.deepEqual(await frames(),[]);
  assert.equal((await status()).terminal.actions.length,count);
  evidence.handoff={initialHighReceived:freshHigh.receivedTime,repeatedHighReceived:repeated.point.receivedTime,
    terminalActions:count,centerCommands:0,controlFrames:0};
  await input("remote",false);await observed("pump-remote",false);
  await localSwitch(false,false);
  await waterState("finalDry",false,false,false);
  const persisted=await Promise.all(alarms.map(history));
  for(const [i,earlier] of priorEvents.entries())
    for(const event of earlier) assert.ok(persisted[i].some(e=>e.transitionId===event.transitionId && e.occurrenceId===event.occurrenceId));
  assert.deepEqual(persisted[2].slice(priorEvents[2].length).map(e=>[e.kind,e.occurrenceId]),
    [["recovered",resyncedOccurrence]],"retain the observed clearance for the resynchronized occurrence");
  evidence.alarmHistory=Object.fromEntries(alarms.map((signal,i)=>[signal.ruleId,persisted[i]]));
  assert.deepEqual(await commands(),[]);assert.deepEqual(await frames(),[]);
  const final=(await status()).terminal;
  assert.ok(!final.failed && !final.running && !final.drive && !final.waterSummary);
  assert.equal(final.actions.length,count);assert.equal(final.feedbacks.length,count);
  return {...evidence,localActions:count,independentFeedbacks:final.feedbacks.length,centerCommands:0,controlFrames:0};
}

module.exports = {exerciseWellTerminal};
