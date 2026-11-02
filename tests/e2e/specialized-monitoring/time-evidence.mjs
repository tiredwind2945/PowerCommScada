// Acceptance-only assertion for this isolated TI30/TI36 fixture. The simulator
// deliberately timestamps samples two seconds before acquisition, so copying a
// received timestamp into sourceTime can never satisfy the evidence check.
import assert from 'node:assert/strict';

export const SOURCE_TIME_EVIDENCE = Object.freeze({
  sourceTimeOffsetMillis: 2000,
  minimumDifferenceMillis: 1500,
  maximumDifferenceMillis: 15000,
});

function instant(time, label) {
  assert.ok(time && typeof time === 'object' && !Array.isArray(time), `${label} is required`);
  assert.equal(typeof time.seconds, 'string', `${label}.seconds must preserve an exact integer`);
  assert.match(time.seconds, /^(0|-?[1-9][0-9]{0,18})$/, `${label}.seconds is not canonical`);
  const seconds = BigInt(time.seconds);
  assert.ok(seconds >= -9223372036854775808n && seconds <= 9223372036854775807n, `${label}.seconds exceeds int64`);
  assert.ok(Number.isInteger(time.nanos) && time.nanos >= 0 && time.nanos < 1000000000, `${label}.nanos is invalid`);
  return seconds * 1000000000n + BigInt(time.nanos);
}

export function assertIndependentTimes(point, typeId, simulation) {
  assert.equal(simulation?.sourceTimeOffsetMillis, SOURCE_TIME_EVIDENCE.sourceTimeOffsetMillis,
    'Specialized evidence requires the frozen 2000 ms simulated source timestamp offset');
  assert.ok(typeId === 30 || typeId === 36, 'Time evidence is limited to the frozen TI30/TI36 fixture');
  assert.ok(point && typeof point === 'object', 'A complete original point or event is required');
  assert.equal(point.value?.kind, typeId === 30 ? 'singlePoint' : 'float64', 'Original IEC104 value kind differs from its fixture type');
  const source = instant(point.sourceTime, 'sourceTime');
  const received = instant(point.receivedTime, 'receivedTime');
  assert.equal(point.sourceTime.precision, 'millisecond', 'TI30/TI36 must retain CP56 millisecond precision');
  assert.equal(point.sourceTime.trust, 'trusted', 'The isolated CP56 source timestamp must remain trusted');
  assert.equal(point.sourceTime.nanos % 1000000, 0, 'CP56 source timestamp contains fabricated sub-millisecond digits');
  const difference = received - source;
  assert.ok(difference >= BigInt(SOURCE_TIME_EVIDENCE.minimumDifferenceMillis) * 1000000n,
    'Received time must follow the deliberately older source time by at least 1500 ms');
  // The extra upper margin permits the isolated loopback acquisition queue to
  // drain; it is an acceptance budget, not a field latency or capacity claim.
  assert.ok(difference <= BigInt(SOURCE_TIME_EVIDENCE.maximumDifferenceMillis) * 1000000n,
    'Source/received difference exceeds the 15000 ms isolated queue allowance');
  return Number(difference) / 1000000;
}
