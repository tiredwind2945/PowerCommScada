import test from 'node:test';
import assert from 'node:assert/strict';
import {measurementValue, measurementRatio, measurementText, advanceMeasurementReadings}
  from '../features/screens/measurements.mjs';

const key = JSON.stringify(['node-1', 'point-1']);
const secondKey = JSON.stringify(['node-1', 'point-2']);
const value = n => ({kind: 'float64', value: n});
const reading = (source = value(25), overrides = {}) => ({confirmed: true, state: {
  availability: 'current', point: {pointId: 'point-1', value: source,
    quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null},
    sourceTime: {seconds: '1791777600', nanos: 123456789, precision: 'nanosecond', trust: 'trusted'},
    receivedTime: {seconds: '1791777601', nanos: 987654321}, ...overrides},
}});
const widget = (fields = {}) => ({kind: 'bar', range: {minimum: 0, maximum: 100},
  text: '', stroke: '#1768e8', binding: {pointId: 'point-1', nodeId: 'node-1',
    property: 'value', unit: '', decimals: 2, states: []}, ...fields});
const near = (actual, expected) => assert.ok(Math.abs(actual - expected) < 1e-10,
  `${actual} should be near ${expected}`);

test('measurement coordinates accept confirmed current good finite numeric values including zero', () => {
  for (const numeric of [0, -25.125, .00000001, 100, Number.MAX_VALUE, -Number.MAX_VALUE])
    assert.equal(measurementValue(reading(value(numeric))), numeric);
  for (const numeric of [NaN, Infinity, -Infinity, '25', null, undefined])
    assert.equal(measurementValue(reading(value(numeric))), null);
});

test('unconfirmed, stale, bad, suspect, test and substituted data never become measurement coordinates', () => {
  const good = reading();
  for (const confirmed of [false, undefined, null, 0])
    assert.equal(measurementValue({...good, confirmed}), null);
  for (const availability of ['stale', 'awaitingSnapshot', 'unknown', undefined])
    assert.equal(measurementValue({...good, state: {...good.state, availability}}), null);
  for (const quality of [null, undefined, {}, {...good.state.point.quality, validity: 'bad'},
    {...good.state.point.quality, validity: 'suspect'}, {...good.state.point.quality, freshness: 'stale'},
    {...good.state.point.quality, freshness: 'unknown'}, {...good.state.point.quality, test: true},
    {...good.state.point.quality, substituted: true}])
    assert.equal(measurementValue(reading(value(25), {quality})), null);
  assert.equal(measurementValue({confirmed: true, state: null}), null);
  assert.equal(measurementValue(null), null);
});

test('64 bit integer coordinates preserve the safe boundary and reject unsigned negatives or coercion', () => {
  for (const [kind, source, expected] of [
    ['int64', '-9007199254740991', Number.MIN_SAFE_INTEGER],
    ['int64', '9007199254740991', Number.MAX_SAFE_INTEGER],
    ['uint64', '9007199254740991', Number.MAX_SAFE_INTEGER], ['uint64', '0', 0], ['int64', '-42', -42],
  ]) assert.equal(measurementValue(reading({kind, value: source})), expected);
  for (const [kind, source] of [
    ['int64', '9007199254740992'], ['int64', '-9007199254740992'],
    ['uint64', '18446744073709551615'], ['uint64', '-1'],
    ['int64', '01'], ['int64', '1e3'], ['int64', '+2'], ['int64', ' 1'], ['int64', 12],
  ]) assert.equal(measurementValue(reading({kind, value: source})), null, `${kind}: ${source}`);
});

test('unsafe source integers remain exact display text and never create rounded trend samples', () => {
  for (const [kind, source] of [['int64', '9007199254740993'], ['uint64', '18446744073709551615']]) {
    const point = reading({kind, value: source});
    assert.equal(measurementText(widget(), point), source);
    assert.equal(measurementRatio(widget(), point), null);
    assert.deepEqual(advanceMeasurementReadings({}, {[key]: point})[key].trail, []);
  }
});

test('decimal geometry may be approximate while exact coefficient, scale and display text stay intact', () => {
  for (const [coefficient, scale, expected, text] of [
    ['12345', 2, 123.45, '123.45'], ['-12345', 3, -12.345, '-12.345'],
    ['0', 6, 0, '0.000000'], ['9223372036854775807', 18, 9.223372036854776, '9.223372036854775807'],
  ]) {
    const source = {kind: 'decimal', coefficient, scale}, point = reading(source);
    near(measurementValue(point), expected);
    assert.equal(measurementText(widget(), point), text);
    const sample = advanceMeasurementReadings({}, {[key]: point})[key].trail[0];
    assert.deepEqual(sample.raw, source);
    assert.notEqual(sample.raw, source);
  }
  for (const source of [{kind: 'decimal', coefficient: '123', scale: -1},
    {kind: 'decimal', coefficient: '123', scale: 19}, {kind: 'decimal', coefficient: '123', scale: .5},
    {kind: 'decimal', coefficient: '123', scale: '2'}, {kind: 'decimal', coefficient: 123, scale: 2},
    {kind: 'decimal', coefficient: '01', scale: 2}, {kind: 'decimal', coefficient: '1e3', scale: 2},
    {kind: 'decimal', coefficient: '9007199254740993', scale: 0}])
    assert.equal(measurementValue(reading(source)), null);
});

test('nonnumeric point semantics and unbound widgets cannot invent numeric readings', () => {
  for (const source of [{kind: 'singlePoint', value: true}, {kind: 'doublePoint', value: 'on'},
    {kind: 'enumeration', code: '1'}, {kind: 'text', value: '25'}, null])
    assert.equal(measurementValue(reading(source)), null);
  assert.equal(measurementText(widget({binding: undefined}), reading()), '—');
});

test('measurement ratios use the configured ordered range, clamp limits and keep unknown data unknown', () => {
  const element = widget({range: {minimum: -100, maximum: 100}});
  assert.equal(measurementRatio(element, reading(value(-100))), 0);
  assert.equal(measurementRatio(element, reading(value(0))), .5);
  assert.equal(measurementRatio(element, reading(value(100))), 1);
  assert.equal(measurementRatio(element, reading(value(-1000))), 0);
  assert.equal(measurementRatio(element, reading(value(1000))), 1);
  assert.equal(measurementRatio(element, {...reading(), confirmed: false}), null);
  for (const range of [undefined, null, {}, {minimum: 1, maximum: 1}, {minimum: 2, maximum: 1},
    {minimum: NaN, maximum: 100}, {minimum: 0, maximum: Infinity}, {minimum: '0', maximum: 100}])
    assert.equal(measurementRatio(widget({range}), reading()), null);
});

test('a fresh sample retains both times and raw source semantics without mutating prior readings', () => {
  const point = reading({kind: 'decimal', coefficient: '9223372036854775807', scale: 18});
  const next = {[key]: point}, snapshot = structuredClone(next);
  const previous = {};
  const result = advanceMeasurementReadings(previous, next);
  assert.deepEqual(previous, {});
  assert.deepEqual(next, snapshot);
  assert.equal(result[key].trail.length, 1);
  const sample = result[key].trail[0];
  assert.deepEqual(sample.sourceTime, point.state.point.sourceTime);
  assert.deepEqual(sample.receivedTime, point.state.point.receivedTime);
  assert.notDeepEqual(sample.sourceTime, sample.receivedTime);
  assert.deepEqual(sample.quality, point.state.point.quality);
  assert.notEqual(sample.quality, point.state.point.quality);
  point.state.point.value.coefficient = '0';
  point.state.point.quality.validity = 'bad';
  assert.equal(sample.raw.coefficient, '9223372036854775807');
  assert.equal(sample.quality.validity, 'good');
});

test('unchanged point state references do not duplicate samples when another point emits an update', () => {
  const first = reading(value(10)), second = reading(value(20));
  let result = advanceMeasurementReadings({}, {[key]: first, [secondKey]: second});
  const before = structuredClone(result);
  result = advanceMeasurementReadings(result, {[key]: {...first}, [secondKey]: {...second}});
  assert.deepEqual(result[key].trail, before[key].trail);
  assert.deepEqual(result[secondKey].trail, before[secondKey].trail);
  result = advanceMeasurementReadings(result, {[key]: first, [secondKey]: reading(value(21))});
  assert.equal(result[key].trail.length, 1);
  assert.equal(result[secondKey].trail.length, 2);
});

test('new accepted point updates remain samples even when the value is unchanged', () => {
  const first = reading(value(10));
  let result = advanceMeasurementReadings({}, {[key]: first});
  const update = reading(value(10), {sourceTime: {...first.state.point.sourceTime, nanos: 123456790},
    receivedTime: {...first.state.point.receivedTime, nanos: 987654322}});
  result = advanceMeasurementReadings(result, {[key]: update});
  assert.equal(result[key].trail.length, 2);
  assert.equal(result[key].trail[0].value, result[key].trail[1].value);
  assert.notDeepEqual(result[key].trail[0].sourceTime, result[key].trail[1].sourceTime);
});

test('bad quality, stale state, resync and reconnect clear the old trail before a new live sample', () => {
  const point = reading(value(25));
  const initial = advanceMeasurementReadings({}, {[key]: point});
  const badQuality = {...point.state.point.quality, validity: 'bad'};
  const interruptions = [{...point, confirmed: false}, {confirmed: false, state: null},
    {...point, state: {...point.state, availability: 'stale'}},
    reading(value(25), {quality: badQuality}), reading(value(25), {quality: {...badQuality, validity: 'suspect'}}),
    reading(value(25), {quality: {...point.state.point.quality, freshness: 'stale'}})];
  for (const interruption of interruptions) {
    const cleared = advanceMeasurementReadings(initial, {[key]: interruption});
    assert.deepEqual(cleared[key].trail, []);
    const resumed = advanceMeasurementReadings(cleared, {[key]: reading(value(26))});
    assert.deepEqual(resumed[key].trail.map(sample => sample.value), [26]);
    assert.equal(initial[key].trail.length, 1);
  }
  assert.deepEqual(advanceMeasurementReadings(initial, {}), {});
});

test('live trails keep the latest 64 updates per point with bounded independent histories', () => {
  const stationary = reading(value(-1));
  let result = {};
  for (let index = 0; index < 90; index++) {
    result = advanceMeasurementReadings(result, {[key]: reading(value(index), {
      sourceTime: {seconds: '1791777600', nanos: index, precision: 'nanosecond', trust: 'trusted'},
    }), [secondKey]: stationary});
    assert.ok(result[key].trail.length <= 64);
  }
  assert.deepEqual(result[key].trail.map(sample => sample.value), Array.from({length: 64}, (_, index) => index + 26));
  assert.equal(result[key].trail[0].sourceTime.nanos, 26);
  assert.equal(result[key].trail.at(-1).sourceTime.nanos, 89);
  assert.equal(result[secondKey].trail.length, 1);
});
