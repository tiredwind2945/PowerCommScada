"use strict";

const assert = require("node:assert/strict");

const nanos = time => BigInt(time.seconds) * 1000000000n + BigInt(time.nanos);

async function readWellLevelHistory({api, until, projectId, revisionId, profile, evidence}) {
  const {pointId, bindingId, channelId} = profile;
  const states = new Map(evidence.stages.map(stage => [stage.name, stage.states[0]]));
  const first = states.get("shortExcursionPending").receivedTime;
  const last = states.get("qualityRestoredAfterPumpCycle").receivedTime;
  const query = new URLSearchParams({projectId, pointId, fromSeconds:first.seconds, fromNanos:String(first.nanos),
    throughSeconds:String(BigInt(last.seconds) + 1n), throughNanos:"0", limit:"100"});
  const page = await until(() => api("GET", "/api/v1/history/points?" + query),
    result => result.samples.some(({point}) => nanos(point.receivedTime) === nanos(last)),
    "last valid liquid level recorded in point history");
  assert.equal(page.truncated, false);
  assert.equal(page.nextAfter, null);
  const {fromMillis, throughMillis} = evidence.outageWindow;
  assert.ok(throughMillis > fromMillis);
  const offlineStart = BigInt(fromMillis) * 1000000n;
  const offlineEnd = BigInt(throughMillis) * 1000000n;
  for (const {configRevision, point} of page.samples) {
    assert.equal(configRevision, revisionId);
    assert.equal(point.pointId, pointId);
    assert.equal(point.bindingId, bindingId);
    assert.equal(point.channelId, channelId);
    assert.notEqual(point.value.value, evidence.offlineOnlyMm, "offline-only level entered point history");
    const received = nanos(point.receivedTime);
    assert.ok(received < offlineStart || received >= offlineEnd, "level sample in the confirmed offline window");
  }
  for (const stage of ["shortExcursionPending", "shortExcursionCleared", "warningHoldsInsideBand", "sustainedHighLimit",
    "beforeQualityChange", "invalidLowReading", "highLimitRecovered", "warningRecovered", "qualityRestoredAfterPumpCycle"]) {
    const expected = states.get(stage);
    const match = page.samples.find(({point}) => nanos(point.receivedTime) === nanos(expected.receivedTime));
    assert.ok(match, "missing recorded sample at " + stage);
    assert.equal(match.point.value.value, expected.millimetres);
    assert.equal(match.point.quality.validity, expected.quality);
  }
  const good = states.get("beforeQualityChange");
  const bad = states.get("invalidLowReading");
  assert.equal(good.millimetres, bad.millimetres);
  assert.equal(good.quality, "good");
  assert.equal(bad.quality, "bad");
  assert.ok(nanos(good.receivedTime) < nanos(bad.receivedTime));
  return {from:page.from, through:page.through, count:page.samples.length, samplesDuringOutage:0,
    samples:page.samples.map(({nodeId, instanceId, streamId, sessionEpoch, sequence, point}) => ({
      nodeId, instanceId, streamId, sessionEpoch, sequence, sourceGeneration:point.sourceGeneration,
      millimetres:point.value.value, quality:point.quality, sourceTime:point.sourceTime, receivedTime:point.receivedTime
    }))};
}

module.exports = {readWellLevelHistory};
