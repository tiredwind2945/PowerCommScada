import test from 'node:test';
import assert from 'node:assert/strict';
import {POINT_TYPES, cloneProject, createPoint, createReviewProject, createTarget,
  deviceTargets, mappingPreview, pointTargets, reviewHostValid, validateReviewProject} from '../src/engineering-review/review-model.mjs';

const fresh = () => createReviewProject();
const issuesFor = (project, view, id) => validateReviewProject(project).filter(issue => issue.view === view && (!id || issue.id === id));

test('review examples retain distinct IEC104 point semantics and start as a valid draft', () => {
  const project = fresh();
  assert.deepEqual(validateReviewProject(project), []);
  assert.deepEqual(POINT_TYPES.map(type => [type.id, type.kind, type.typeId]), [
    ['measurement', 'float64', 13], ['single', 'singlePoint', 1],
    ['double', 'doublePoint', 3], ['counter', 'uint64', 15]
  ]);
  for (const point of project.points) {
    const semantic = POINT_TYPES.find(type => type.id === point.type);
    assert.equal(point.valueKind, semantic.kind);
    assert.equal(point.typeId, semantic.typeId);
  }
  const point = createPoint('device-1');
  assert.equal(point.deviceId, 'device-1');
  assert.match(point.id, /^point-/);
  const target = createTarget();
  assert.equal(target.protocol, 'IEC104 Server');
  assert.equal(target.listenHost, '0.0.0.0');
  assert.equal(target.enabled, false);
  assert.deepEqual(target.mappings, []);
});

test('one logical source can be reused by multiple targets and all references block deletion', () => {
  const project = fresh();
  const point = project.points[0];
  const originalPointCount = project.points.length;
  project.targets[1].mappings.push({id: 'mapping-reused', pointId: point.id, targetAddress: 555, scale: 1, offset: 0});
  project.targets[1].enabled = false;
  assert.deepEqual(pointTargets(project, point.id).map(target => target.id), ['target-1', 'target-2']);
  assert.deepEqual(deviceTargets(project, point.deviceId).map(target => target.id), ['target-1', 'target-2']);
  assert.equal(project.points.length, originalPointCount);
  assert.deepEqual(validateReviewProject(project), []);
  project.targets = project.targets.map(target => ({...target, mappings: target.mappings.filter(mapping => mapping.pointId !== point.id)}));
  assert.deepEqual(pointTargets(project, point.id), []);
  assert.equal(project.points.length, originalPointCount);
});

test('point addresses are bounded and unique within each source device, including disabled points', () => {
  for (const address of [-1, 16777216, 0.5, '', null, undefined, false]) {
    const project = fresh();project.points[0].address = address;
    assert.ok(issuesFor(project, 'points', 'point-1').some(issue => issue.message.includes('采集地址应为')),
      `invalid address ${String(address)} was accepted`);
  }
  for (const address of [0, 16777215]) {
    const project = fresh();project.points[0].address = address;
    assert.deepEqual(issuesFor(project, 'points', 'point-1'), []);
  }
  const duplicate = fresh();
  duplicate.points[1].address = '01001';duplicate.points[1].enabled = false;
  assert.ok(issuesFor(duplicate, 'points', 'point-2').some(issue => issue.message.includes('同一采集地址')));
  const independent = fresh();
  assert.equal(independent.points[0].address, independent.points[3].address);
  assert.notEqual(independent.points[0].deviceId, independent.points[3].deviceId);
  assert.deepEqual(validateReviewProject(independent), []);
});

test('mapping preview scales float64 values but preserves double-point and exact counter values', () => {
  const project = fresh();
  const analog = project.targets[0].mappings[0];
  const preview = mappingPreview(project, {...analog, scale: 0.01, offset: -1});
  assert.deepEqual(preview, {text: '1.204', valid: true});
  const state = project.targets[0].mappings[2];
  assert.deepEqual(mappingPreview(project, state), {text: '合位', valid: true});
  assert.equal(mappingPreview(project, {...state, scale: 2}).valid, false);
  assert.equal(mappingPreview(project, {...state, offset: 1}).valid, false);
  const counter = {...createPoint('device-1'), id: 'counter', name: '累计量', address: 9999,
    type: 'counter', valueKind: 'uint64', typeId: 15, exampleValue: '18446744073709551615'};
  project.points.push(counter);
  assert.deepEqual(mappingPreview(project, {pointId: counter.id, scale: 1, offset: 0}),
    {text: '18446744073709551615', valid: true});
  assert.equal(mappingPreview(project, {pointId: counter.id, scale: 0.01, offset: 0}).valid, false);
  for (const value of ['', null, undefined, false, Infinity]) {
    assert.equal(mappingPreview(project, {...analog, scale: value}).valid, false);
    assert.equal(mappingPreview(project, {...analog, offset: value}).valid, false);
  }
  assert.deepEqual(mappingPreview(project, {...analog, pointId: 'missing'}), {text: '来源点已不存在', valid: false});
});

test('invalid scaling locates the target advanced editor, and missing references remain explicit', () => {
  const project = fresh();
  project.targets[0].mappings[2].scale = 2;
  let issues = issuesFor(project, 'forwarding', 'target-1');
  assert.ok(issues.some(issue => issue.advanced && issue.message.includes('状态或累计量')));
  project.targets[0].mappings[2].scale = 1;
  project.targets[0].mappings[0].offset = '';
  issues = issuesFor(project, 'forwarding', 'target-1');
  assert.ok(issues.some(issue => issue.advanced && issue.message.includes('比例或偏移无效')));
  project.targets[0].mappings[0].offset = 0;
  project.targets[0].mappings[0].pointId = 'deleted-point';
  assert.ok(issuesFor(project, 'forwarding', 'target-1').some(issue => issue.message.includes('已不存在')));
  project.points[0].deviceId = 'deleted-device';
  assert.ok(issuesFor(project, 'points', 'point-1').some(issue => issue.message.includes('采集设备')));
});

test('destination IOAs are unique per target, and only enabled identical listeners conflict', () => {
  const project = fresh();
  project.targets[0].mappings[1].targetAddress = 101;
  assert.ok(issuesFor(project, 'forwarding', 'target-1').some(issue => issue.message.includes('重复的转发点地址')));
  project.targets[0].mappings[1].targetAddress = 102;
  project.targets[1].port = project.targets[0].port;
  assert.deepEqual(issuesFor(project, 'forwarding'), []);
  project.targets[1].enabled = true;
  assert.ok(issuesFor(project, 'forwarding', 'target-2').some(issue => issue.message.includes('本机监听地址重复')));
  project.targets[1].port = 24041;
  assert.deepEqual(issuesFor(project, 'forwarding'), []);
  project.targets[1].mappings[0].targetAddress = 16777216;
  assert.ok(issuesFor(project, 'forwarding', 'target-2').some(issue => issue.message.includes('转发点地址应为')));
});

test('draft cloning preserves unknown fields and stable reference IDs without mutating its source', () => {
  const project = fresh();
  project.vendor = {opaque: ['preserve']};
  project.points[0].vendorPoint = {quality: 'custom'};
  project.targets[0].mappings[0].vendorMapping = {extension: true};
  const draft = cloneProject(project);
  draft.points[0] = {...draft.points[0], name: '重新命名', address: 16777215};
  draft.targets[0] = {...draft.targets[0], name: '新的转发名'};
  assert.deepEqual(draft.vendor, project.vendor);
  assert.deepEqual(draft.points[0].vendorPoint, project.points[0].vendorPoint);
  assert.deepEqual(draft.targets[0].mappings[0].vendorMapping, project.targets[0].mappings[0].vendorMapping);
  assert.equal(draft.points[0].id, project.points[0].id);
  assert.equal(draft.targets[0].mappings[0].pointId, project.points[0].id);
  assert.notEqual(project.points[0].name, draft.points[0].name);
  draft.vendor.opaque.push('draft-only');
  assert.deepEqual(project.vendor.opaque, ['preserve']);
});

test('invalid periodic policy locates folded advanced settings instead of passing the draft check', () => {
  for (const value of ['', null, undefined, false, 0, 86401, 1.5]) {
    const project = fresh();
    project.targets[0].policy = 'periodic';
    project.targets[0].periodSeconds = value;
    assert.ok(issuesFor(project, 'forwarding', 'target-1').some(issue => issue.advanced));
  }
  const project = fresh();
  project.targets[0].policy = 'unknown-policy';
  assert.ok(issuesFor(project, 'forwarding', 'target-1').some(issue => issue.advanced));
  project.targets[0].policy = 'changeOrPeriodic';
  project.targets[0].periodSeconds = 10;
  assert.deepEqual(validateReviewProject(project), []);
});

test('changing a point type cannot validate or preview a leftover sample from another semantic type', () => {
  for (const type of ['single', 'double', 'counter']) {
    const project = fresh();
    const semantic = POINT_TYPES.find(item => item.id === type);
    project.points[0] = {...project.points[0], type, valueKind: semantic.kind, typeId: semantic.typeId};
    assert.equal(project.points[0].exampleValue, 220.4);
    assert.ok(issuesFor(project, 'points', 'point-1').some(issue => issue.message.includes('示例值与点类型不匹配')));
    assert.deepEqual(mappingPreview(project, project.targets[0].mappings[0]),
      {text: '示例值与点类型不匹配', valid: false});
  }
});

test('sample values retain their numeric, single-point and double-point types without coercion', () => {
  const cases = [
    {type: 'measurement', good: [0, -1.25, 220.4], bad: ['', '220.4', null, undefined, true, NaN, Infinity]},
    {type: 'single', good: [0, 1, '正常', '告警'], bad: [-1, 2, 0.5, true, '220.4', '', null]},
    {type: 'double', good: [0, 1, 2, 3, '中间态', '分位', '合位', '不确定'], bad: [-1, 4, 0.5, true, '220.4', '', null]},
  ];
  for (const {type, good, bad} of cases) {
    const semantic = POINT_TYPES.find(item => item.id === type);
    for (const exampleValue of [...good, ...bad]) {
      const project = fresh();
      project.points[0] = {...project.points[0], type, valueKind: semantic.kind, typeId: semantic.typeId, exampleValue};
      const valid = good.includes(exampleValue);
      assert.equal(issuesFor(project, 'points', 'point-1').length === 0, valid, `${type}: ${String(exampleValue)}`);
      assert.equal(mappingPreview(project, project.targets[0].mappings[0]).valid, valid);
      assert.equal(project.points[0].exampleValue, exampleValue);
    }
  }
  const mismatched = fresh();
  mismatched.points[0].valueKind = 'uint64';
  assert.ok(issuesFor(mismatched, 'points', 'point-1').length);
  assert.equal(mappingPreview(mismatched, mismatched.targets[0].mappings[0]).valid, false);
  mismatched.points[0].valueKind = 'float64';
  mismatched.points[0].typeId = 1;
  assert.ok(issuesFor(mismatched, 'points', 'point-1').length);
});

test('counter samples require exact decimal uint64 strings including values above Number precision', () => {
  const validValues = ['0', '1', '9007199254740993', '18446744073709551615'];
  const invalidValues = [0, 1, 220.4, Number.MAX_SAFE_INTEGER, '', '01', '-1', '+1', '1.5', '1e3',
    '18446744073709551616', '999999999999999999999', null, undefined, false];
  for (const exampleValue of [...validValues, ...invalidValues]) {
    const project = fresh();
    project.points[0] = {...project.points[0], type: 'counter', valueKind: 'uint64', typeId: 15, exampleValue};
    const valid = validValues.includes(exampleValue);
    assert.equal(issuesFor(project, 'points', 'point-1').length === 0, valid, `counter: ${String(exampleValue)}`);
    const preview = mappingPreview(project, project.targets[0].mappings[0]);
    assert.equal(preview.valid, valid);
    if (valid) assert.equal(preview.text, exampleValue);
    assert.equal(project.points[0].exampleValue, exampleValue);
  }
});

test('host validation accepts explicit IPv4, hostnames and unbracketed IPv6 without network lookup', () => {
  for (const host of ['0.0.0.0', '127.0.0.1', '192.168.10.21', '255.255.255.255', 'localhost',
    'station-1', 'device.example.com', 'Device.Example.COM.', 'xn--fsqu00a.example',
    '::', '::1', '2001:db8::1', '2001:db8::1:2404', '1:2:3:4:5:6:7:8',
    '::ffff:192.0.2.1', '1:2:3:4:5:6:192.0.2.1', 'fe80::1%eth0', 'fe80::1%2']) {
    assert.equal(reviewHostValid(host), true, host);
    const project = fresh();
    project.devices[0].host = host;
    project.targets[0].listenHost = host;
    assert.deepEqual(issuesFor(project, 'devices', 'device-1'), []);
    assert.deepEqual(issuesFor(project, 'forwarding', 'target-1'), []);
  }
});

test('host and listener fields reject attached ports, URLs, malformed addresses and ambiguous IPv4', () => {
  for (const host of ['', null, undefined, 123, '192.168.10.21:2404', 'localhost:2404',
    '[::1]', '[::1]:2404', 'http://localhost', 'device.example/path', 'device\\path', 'user@device',
    ' localhost', 'localhost ', 'local host', '256.1.2.3', '192.168.1', '192.168.001.1',
    'device..example', '-device.example', 'device-.example', '_device.example',
    `${'a'.repeat(64)}.example`, `${'a'.repeat(63)}.${'b'.repeat(63)}.${'c'.repeat(63)}.${'d'.repeat(63)}`,
    '2001:db8::1::2', '2001:db8:1', '1:2:3:4:5:6:7:8:9', '1:2:3:4:5:6::192.0.2.1',
    '2001:db8:zzzz::1', 'fe80::1%', 'fe80::1%eth0%extra', '::ffff:256.1.2.3']) {
    assert.equal(reviewHostValid(host), false, String(host));
    const project = fresh();
    project.devices[0].host = host;
    project.targets[0].listenHost = host;
    assert.ok(issuesFor(project, 'devices', 'device-1').some(issue => issue.message.includes('端口请单独填写')));
    assert.ok(issuesFor(project, 'forwarding', 'target-1').some(issue => issue.message.includes('端口请单独填写')));
  }
});
