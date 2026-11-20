import test from 'node:test';
import assert from 'node:assert/strict';
import {formatBeijingPointTime, valueLabel, plotSamples, validValue, historyRange, readingStatus, pageReferences, referenceKey} from '../features/data/model.mjs';
const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null};
const metadata = {pointId: 'point', sourceStatus: 'active', canReadRealtime: true, sources: [{nodeId: 'node', channelId: 'channel', bindingId: 'binding', enabled: true}]};
test('typed point labels preserve exact integer, decimal and enum semantics', () => {
  assert.equal(valueLabel({kind: 'uint64', value: '18446744073709551615'}), '18446744073709551615');
  assert.equal(valueLabel({kind: 'decimal', coefficient: '-9223372036854775808', scale: 18}), '-9.223372036854775808');
  assert.equal(valueLabel({kind: 'enumeration', code: 'alarm'}), 'alarm');
  assert.equal(valueLabel({kind: 'singlePoint', value: true}), 'true');
  assert.equal(valueLabel({kind: 'doublePoint', value: 'intermediate'}), '中间态');
  assert.equal(validValue({kind: 'int64', value: 9007199254740993}), false);
  assert.equal(validValue({kind: 'uint64', value: '18446744073709551616'}), false);
});
test('old values and unconfirmed HTTP reads never become current', () => {
  const state = {availability: 'current', point: {quality}};
  assert.equal(readingStatus(metadata, {state, confirmed: false}), '陈旧 / 待同步');
  assert.equal(readingStatus(metadata, {state, confirmed: true}), '当前有效');
  assert.equal(readingStatus(metadata, {state: {...state, availability: 'stale'}, confirmed: true}), '陈旧');
  assert.equal(readingStatus(metadata, {state: {...state, point: {quality: {...quality, freshness: 'unknown'}}}, confirmed: true}), '质量可疑');
  assert.equal(readingStatus({...metadata, sourceStatus: 'disabled'}, {state, confirmed: true}), '已停用');
  assert.equal(readingStatus(metadata, {state: null, confirmed: true}), '尚无采集值');
});
test('subscriptions exclude disabled, ambiguous, unbound and history-only points', () => {
  const list = [metadata, {...metadata, pointId: 'off', sourceStatus: 'disabled'}, {...metadata, pointId: 'ambiguous', sources: [...metadata.sources, {...metadata.sources[0], nodeId: 'other'}]}, {...metadata, pointId: 'history', canReadRealtime: false}];
  assert.deepEqual(pageReferences(list), [{nodeId: 'node', pointId: 'point'}]);
  assert.notEqual(referenceKey({nodeId: 'a:b', pointId: 'c'}), referenceKey({nodeId: 'a', pointId: 'b:c'}));
});
test('scatter uses relative nanoseconds and excludes invalid or discrete rows', () => {
  const sample = (nanos, value) => ({point: {receivedTime: {seconds: '9223372036854775807', nanos}, value: {kind: 'float64', value}, quality}});
  const plot = plotSamples([sample(1, -Number.MAX_VALUE), sample(2, Number.MAX_VALUE), {point: {value: {kind: 'uint64', value: '18446744073709551615'}}}]);
  assert.equal(plot.points.length, 2);assert.equal(plot.points[0].x, 48);assert.equal(plot.points[1].x, 592);
  assert.ok(plot.points.every(point => Number.isFinite(point.y)));
  assert.equal(plotSamples([{point: {value: {kind: 'singlePoint', value: true}}}]), null);
});
test('custom history range rejects invalid dates and keeps negative fractional seconds exact', () => {
  assert.throws(() => historyRange('bad', 'bad'), /起始/);
  assert.throws(() => historyRange('2026-10-12T12:00:00Z', '2026-10-12T11:00:00Z'), /起始/);
  assert.deepEqual(historyRange('1969-12-31T23:59:59.999Z', '1970-01-01T00:00:00.001Z'), {from: {seconds: '-1', nanos: 999000000}, through: {seconds: '0', nanos: 1000000}});
});

test('integer plots preserve adjacent large counts and signed limits before scaling', () => {
  const sample=(value,nanos)=>({point:{value:{kind:'int64',value},receivedTime:{seconds:'100',nanos},quality}});
  const plot=plotSamples([sample('9007199254740993',1),sample('9007199254740994',2)]);
  assert.equal(plot.minimum,'9007199254740993');assert.equal(plot.maximum,'9007199254740994');
  assert.deepEqual(plot.points.map(p=>p.y),[176,16]);assert.ok(plot.points[0].label.includes('9007199254740993'));
  const signed=plotSamples([sample('-2147483648',1),sample('2147483647',2)]);
  assert.deepEqual(signed.points.map(p=>p.y),[176,16]);
});

test('Beijing display crosses midnight without losing nanoseconds or source metadata', () => {
  const source = {seconds:String(Date.parse('2026-12-31T18:00:00Z') / 1000), nanos:123456789, precision:'nanosecond', trust:'untrusted'};
  const before = {...source};
  assert.equal(formatBeijingPointTime(source), '2027-01-01 02:00:00.123456789 UTC+8 · 纳秒精度 · 不可信');
  assert.deepEqual(source, before);
  assert.equal(formatBeijingPointTime(null), '缺失');
  assert.equal(formatBeijingPointTime({seconds:'invalid',nanos:0}), '时间格式无效');
});

const {compactValueLabel} = await import('../features/data/model.mjs');
assert.equal(compactValueLabel({kind:'float64',value:12.345678}), '12.35');
assert.equal(compactValueLabel({kind:'float64',value:0.000000123456}), '1.23e-7');
assert.equal(compactValueLabel({kind:'float64',value:-1.23456}), '-1.23');
assert.equal(compactValueLabel({kind:'uint64',value:'18446744073709551615'}), '18446744073709551615');
assert.equal(compactValueLabel({kind:'decimal',coefficient:'123456789123456789',scale:9}), '123456789.12');

assert.equal(compactValueLabel({kind:'float64',value:Number.MAX_VALUE}), '1.80e+308');
assert.equal(compactValueLabel({kind:'float64',value:Infinity}), '—');

test('compact numbers round only the presentation while exact readings and large integers remain available',()=>{
  for (const [input,expected] of [[-0,'0'],[12.1,'12.1'],[9.999,'10'],[-0.000001234,'-1.23e-6']])
    assert.equal(compactValueLabel({kind:'float64',value:input}),expected);
  for (const [coefficient,scale,expected] of [['9999',3,'10'],['-9999',3,'-10'],['9223372036854775807',3,'9223372036854775.81'],['1',18,'1.00e-18'],['0',9,'0']])
    assert.equal(compactValueLabel({kind:'decimal',coefficient,scale}),expected);
  const input={kind:'float64',value:24.808916091918945};
  assert.equal(compactValueLabel(input),'24.81');assert.equal(valueLabel(input),'24.808916091918945');
  assert.equal(compactValueLabel({kind:'int64',value:'-9223372036854775808'}),'-9223372036854775808');
});

test('history wall-clock inputs always mean Beijing time regardless of browser timezone', () => {
  const range = historyRange('2026-11-01T08:00:00', '2026-11-01T09:00:00');
  assert.equal(range.from.seconds, String(Date.parse('2026-11-01T00:00:00Z')/1000));
  assert.equal(range.through.seconds, String(Date.parse('2026-11-01T01:00:00Z')/1000));
});

test('coverage status explains missing input without inventing quality or a normal state',()=>{
  const coverage={pointAvailability:'missingFirstValue',streamTrusted:true};
  assert.equal(readingStatus(metadata,{confirmed:true,state:null,coverage}),'缺少首值');
  const old={availability:'stale',point:{quality}};
  assert.equal(readingStatus(metadata,{confirmed:true,state:old,coverage:{...coverage,pointAvailability:'channelDisconnected'}}),'通道已断线 / 旧值陈旧');
  assert.equal(readingStatus(metadata,{confirmed:true,state:old,coverage:{...coverage,streamTrusted:false}}),'流已失效 / 待同步');
  assert.equal(readingStatus(metadata,{confirmed:true,state:{availability:'current',point:{quality:{...quality,validity:'bad'}}},coverage:{...coverage,pointAvailability:'current'}}),'质量无效');
});
