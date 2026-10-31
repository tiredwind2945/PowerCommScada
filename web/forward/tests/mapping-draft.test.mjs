import assert from 'node:assert/strict';
import test from 'node:test';
import {
  beginMappingDraft, beginMappingDeletion, writeMappingDraft, mappingDraftConflict,
  pageMappingRecords, mappingReferenceSuggestions, parseMappingProject,
  patchRouteStrategy, routeStrategyValues, routeStrategySummary,
} from '../src/features/management/mappingDraft.mjs';

const fixture = () => ({
  schemaVersion: 6, id: 'multi-channel-project', extension: {vendor: 'preserve me'},
  points: [
    {id: 'input', name: '原始状态', kind: 0, valueType: 0},
    {id: 'derived', name: '派生状态', kind: 0, valueType: 0},
    {id: 'measurement', name: '原始测量', kind: 1, valueType: 2},
    {id: 'scaled', name: '派生测量', kind: 1, valueType: 2},
  ],
  channels: [
    {id: 'client', name: '采集', protocol: 0, role: 0, enabled: true, config: {type: 'iec104-client', stationTimeZone: 'Asia/Shanghai'}},
    {id: 'server', name: '转发一', protocol: 0, role: 1, enabled: true, config: {type: 'iec104-server'}},
    {id: 'second-server', name: '转发二', protocol: 0, role: 1, enabled: true, config: {type: 'iec104-server'}},
    {id: 'udp', name: '其他协议', protocol: 3, role: 3, enabled: true, config: {type: 'udp', unknown: {keep: true}}},
  ],
  bindings: [
    {id: 'in', pointId: 'input', channelId: 'client', mode: 0, enabled: true, address: {type: 'iec104', ioa: 1, typeId: 1, vendorAddress: 'keep'}, vendorBinding: {keep: true}},
    {id: 'out', pointId: 'input', channelId: 'server', mode: 1, enabled: true, address: {type: 'iec104', ioa: 101, typeId: 1}},
    {id: 'non-iec', pointId: 'measurement', channelId: 'udp', mode: 0, enabled: false, address: {type: 'udp', selector: 'custom', opaque: [1, 2]}},
  ],
  mappings: [], mappingGroups: [{id: 'original', name: '原值直转', enabled: true}],
  forwardRules: [{id: 'original-route', sourceChannelId: 'client', targetChannelId: 'server', mappingGroupId: 'original', enabled: true, extension: {keep: true}}],
  forwardConflictPolicy: 0, channelFailurePolicy: 0,
});
const json = project => JSON.stringify(project, null, 2);
const write = (text, draft, revision = '3') => writeMappingDraft({text, revision, draft});

test('creates a group, derived binding, conversion and one-to-many routes without losing existing protocol data', () => {
  const original = fixture();
  let text = json(original);
  const append = (kind, values) => {
    const draft = beginMappingDraft({text, revision: '3', kind});
    draft.record = {...draft.record, ...values};
    text = write(text, draft);
  };
  append('mappingGroups', {id: 'derived-group', name: '取反转发'});
  append('bindings', {id: 'derived-out', pointId: 'derived', channelId: 'server', mode: 1, address: {type: 'iec104', ioa: 0, typeId: 1}});
  append('bindings', {id: 'second-out', pointId: 'derived', channelId: 'second-server', mode: 1, address: {type: 'iec104', ioa: 123, typeId: 1}});
  append('mappings', {id: 'invert', sourcePointId: 'input', targetPointId: 'derived', operation: 4, groupId: 'derived-group'});
  append('forwardRules', {id: 'derived-route', sourceChannelId: 'client', targetChannelId: 'server', mappingGroupId: 'derived-group'});
  append('forwardRules', {id: 'second-route', sourceChannelId: 'client', targetChannelId: 'second-server', mappingGroupId: 'derived-group'});
  const project = JSON.parse(text);
  assert.equal(project.mappings[0].operation, 4);
  assert.equal(project.bindings.find(item => item.id === 'derived-out').address.ioa, 0);
  assert.equal(project.forwardRules.length, 3);
  assert.deepEqual(project.bindings.find(item => item.id === 'non-iec'), original.bindings[2]);
  assert.deepEqual(project.channels, original.channels);
  assert.deepEqual(project.points, original.points);
  assert.deepEqual(project.extension, original.extension);
  assert.deepEqual(project.forwardRules[0], original.forwardRules[0]);
  assert.equal(original.mappings.length, 0);
});

test('editing a binding merges nested extensions and refuses ID mutation or protocol conversion', () => {
  const original = fixture();
  const text = json(original);
  const draft = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'in'});
  draft.record.address = {type: 'iec104', ioa: 7, typeId: 1};
  const next = JSON.parse(write(text, draft));
  assert.equal(next.bindings[0].address.ioa, 7);
  assert.equal(next.bindings[0].address.vendorAddress, 'keep');
  assert.deepEqual(next.bindings[0].vendorBinding, {keep: true});
  assert.deepEqual(next.bindings[2], original.bindings[2]);
  draft.record.id = 'renamed';
  assert.throws(() => write(text, draft), /稳定 ID 不可修改/);
  assert.throws(() => beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'non-iec'}), /非 IEC104/);
});

test('an externally changed text or revision cannot replace an unfinished form', () => {
  const text = json(fixture());
  const draft = beginMappingDraft({text, revision: '3', kind: 'mappingGroups', id: 'original'});
  draft.record.name = '尚未写入的名称';
  assert.match(mappingDraftConflict(draft, text, '4'), /修订已变化/);
  assert.throws(() => write(text, draft, '4'), /修订已变化/);
  assert.throws(() => write(text + '\n', draft), /文本或草稿修订已变化/);
  assert.equal(draft.record.name, '尚未写入的名称');
  assert.equal(JSON.parse(text).mappingGroups[0].name, '原值直转');
});

test('group deletion requires explicit confirmation and cascades only through its actual references', () => {
  const project = fixture();
  project.mappingGroups.push({id: 'keep', name: '保留组', enabled: true});
  // An unvalidated JSON draft may have duplicate child IDs in different groups.
  project.mappings = [{id: 'duplicate', groupId: 'original', enabled: false}, {id: 'duplicate', groupId: 'keep', enabled: false, extra: 'keep'}];
  project.forwardRules.push({...project.forwardRules[0], mappingGroupId: 'keep', extra: 'keep'});
  const text = json(project);
  const draft = beginMappingDeletion({text, revision: '3', kind: 'mappingGroups', id: 'original'});
  assert.deepEqual(draft.impact.cascades, {mappings: ['duplicate'], forwardRules: ['original-route']});
  assert.throws(() => write(text, draft), /确认删除影响/);
  draft.confirmed = true;
  const next = JSON.parse(write(text, draft));
  assert.deepEqual(next.mappingGroups, [project.mappingGroups[1]]);
  assert.deepEqual(next.mappings, [project.mappings[1]]);
  assert.deepEqual(next.forwardRules, [project.forwardRules[1]]);
  assert.deepEqual(next.points, project.points);
  assert.deepEqual(next.bindings, project.bindings);
});

test('deleting a binding previews affected routes but preserves them for authoritative validation', () => {
  const project = fixture(), text = json(project);
  const draft = beginMappingDeletion({text, revision: '3', kind: 'bindings', id: 'in'});
  assert.deepEqual(draft.impact.affectedRoutes, ['original-route']);
  draft.confirmed = true;
  const next = JSON.parse(write(text, draft));
  assert.equal(next.bindings.some(item => item.id === 'in'), false);
  assert.deepEqual(next.forwardRules, project.forwardRules);
});

test('binding fields reject missing references, disabled channels, wrong directions and incompatible IEC104 addresses', () => {
  for (const [change, message] of [
    [{pointId: 'missing'}, /点位不存在/],
    [{channelId: 'server'}, /输入绑定须选择采集/],
    [{address: {type: 'iec104', ioa: 16777216, typeId: 1}}, /IOA/],
    [{address: {type: 'iec104', ioa: 2, typeId: 13}}, /类型标识与点位/],
    [{address: {type: 'iec104', ioa: 2, typeId: 255}}, /类型标识/],
  ]) {
    const text = json(fixture());
    const draft = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'in'});
    Object.assign(draft.record, change);
    assert.throws(() => write(text, draft), message);
  }
  const project = fixture();
  project.channels[0].enabled = false;
  const text = json(project), draft = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'in'});
  draft.record.enabled = false;
  assert.throws(() => write(text, draft), /包括禁用的绑定/);
});

test('conversion forms reject self-writes, input writers, non-finite arithmetic and noncanonical direct parameters', () => {
  const text = json(fixture());
  const initial = beginMappingDraft({text, revision: '3', kind: 'mappings'});
  initial.record = {...initial.record, id: 'map', sourcePointId: 'input', targetPointId: 'derived', groupId: 'original'};
  for (const [change, message] of [
    [{targetPointId: 'input'}, /同一个点/],
    [{scale: Infinity}, /有限数/],
    [{scale: 2}, /比例 1/],
    [{operation: 1, sourcePointId: 'input'}, /数值测量点/],
    [{operation: 4, targetPointId: 'scaled'}, /Boolean 状态点/],
  ]) assert.throws(() => write(text, {...initial, record: {...initial.record, ...change}}), message);
  const project = fixture();
  project.bindings.push({...project.bindings[0], id: 'derived-in', pointId: 'derived', address: {type: 'iec104', ioa: 22, typeId: 1}});
  const changed = json(project);
  assert.throws(() => write(changed, {...initial, baselineText: changed}), /目标点已有输入绑定/);
});

test('scale and offset operations keep exact enum values and finite numeric parameters', () => {
  for (const operation of [1, 2, 3]) {
    const text = json(fixture());
    const draft = beginMappingDraft({text, revision: '3', kind: 'mappings'});
    draft.record = {...draft.record, id: `numeric-${operation}`, sourcePointId: 'measurement', targetPointId: 'scaled',
      operation, scale: -0.125, offset: 1.75, groupId: 'original', extension: {keep: true}};
    const mapping = JSON.parse(write(text, draft)).mappings[0];
    assert.equal(mapping.operation, operation);
    assert.equal(mapping.scale, -0.125);
    assert.equal(mapping.offset, 1.75);
    assert.deepEqual(mapping.extension, {keep: true});
  }
});

test('CP56 binding permits configured timezone and requires it before writing an enabled input', () => {
  const project = fixture();
  let text = json(project);
  let draft = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'in'});
  draft.record.address = {...draft.record.address, typeId: 30};
  assert.equal(JSON.parse(write(text, draft)).bindings[0].address.typeId, 30);
  delete project.channels[0].config.stationTimeZone;
  text = json(project);
  draft = {...draft, baselineText: text};
  assert.throws(() => write(text, draft), /stationTimeZone/);
});

test('route edits preserve protocol-specific and extension data while checking active references', () => {
  const project = fixture();
  project.forwardRules[0].sourceChannelId = 'udp';
  const text = json(project);
  const draft = beginMappingDraft({text, revision: '3', kind: 'forwardRules', id: 'original-route'});
  draft.record.targetChannelId = 'second-server';
  const next = JSON.parse(write(text, draft));
  assert.equal(next.forwardRules[0].sourceChannelId, 'udp');
  assert.equal(next.forwardRules[0].targetChannelId, 'second-server');
  assert.deepEqual(next.forwardRules[0].extension, {keep: true});
  assert.deepEqual(next.channels, project.channels);
  draft.record.mappingGroupId = 'missing';
  assert.throws(() => write(text, draft), /映射组不存在/);
  draft.record.mappingGroupId = 'original';
  draft.record.targetChannelId = 'udp';
  assert.throws(() => write(text, draft), /不能相同/);
});

test('ID uniqueness and malformed collections fail without replacing imported JSON', () => {
  const text = json(fixture()), draft = beginMappingDraft({text, revision: '3', kind: 'mappingGroups'});
  draft.record = {...draft.record, id: 'original', name: 'new'};
  assert.throws(() => write(text, draft), /相同 ID/);
  assert.throws(() => parseMappingProject(json({...fixture(), mappings: {opaque: true}})), /mappings 必须是数组/);
  assert.throws(() => parseMappingProject(json({...fixture(), schemaVersion: 5})), /仅支持 schemaVersion 6/);
});

test('thousands of mappings and point references remain bounded and searchable', () => {
  const project = fixture();
  project.mappings = Array.from({length: 2500}, (_, index) => ({id: `mapping-${index}`, sourcePointId: 'input', targetPointId: index < 40 ? 'focus' : 'other', groupId: 'original'}));
  project.points = Array.from({length: 2500}, (_, index) => ({id: `point-${index}`, name: `点位-${index}`}));
  assert.equal(pageMappingRecords(project, 'mappings', '').rows.length, 25);
  const filtered = pageMappingRecords(project, 'mappings', 'FOCUS', 25);
  assert.equal(filtered.total, 40);
  assert.equal(filtered.rows.length, 15);
  assert.equal(filtered.rows[0].id, 'mapping-25');
  assert.equal(pageMappingRecords(project, 'mappings', '', 0, 2500).rows.length, 50);
  assert.equal(pageMappingRecords(project, 'mappings', 'mapping-2499', 2400).offset, 0);
  const suggestions = mappingReferenceSuggestions(project, 'points', '点位');
  assert.equal(suggestions.total, 2500);
  assert.equal(suggestions.rows.length, 20);
  assert.equal(mappingReferenceSuggestions(project, 'points', 'point-2499').rows[0].id, 'point-2499');
});

test('an invalid JSON editor can leave the old reference form visible without crashing its suggestions', () => {
  const text = json(fixture());
  const draft = beginMappingDraft({text, revision: '3', kind: 'mappings'});
  draft.record.id = 'preserved-form';
  assert.match(mappingDraftConflict(draft, '{', '3'), /文本或草稿修订已变化/);
  assert.deepEqual(mappingReferenceSuggestions(null, 'points', ''), {rows: [], total: 0});
  assert.deepEqual(pageMappingRecords(null, 'mappings', '').rows, []);
  assert.throws(() => write('{', draft), /文本或草稿修订已变化/);
  assert.equal(draft.record.id, 'preserved-form');
});

test('legacy route edits keep optional strategies absent and expose change defaults without altering the project', () => {
  const text = json(fixture());
  const draft = beginMappingDraft({text, revision: '3', kind: 'forwardRules', id: 'original-route'});
  assert.deepEqual(routeStrategyValues(draft.record), {
    filter: {pointIds: [], qualities: ['good', 'suspect', 'bad']},
    sendPolicy: {mode: 'onChange', deadband: 0, intervalMs: 1000, durable: false},
  });
  draft.record.targetChannelId = 'second-server';
  const route = JSON.parse(write(text, draft)).forwardRules[0];
  assert.equal(Object.hasOwn(route, 'filter'), false);
  assert.equal(Object.hasOwn(route, 'sendPolicy'), false);
  assert.match(routeStrategySummary(route), /全部输出点.*变化发送/);
});

test('route strategy edits preserve extension fields, exact point IDs and unrelated records', () => {
  const project = fixture();
  project.forwardRules[0].filter = {pointIds: ['input'], qualities: ['good'], minimum: -2, maximum: 4, vendorFilter: {keep: true}};
  project.forwardRules[0].sendPolicy = {mode: 'changeOrPeriodic', deadband: 0.1, intervalMs: 250, durable: true, vendorPolicy: [3, 4]};
  const text = json(project);
  let draft = beginMappingDraft({text, revision: '3', kind: 'forwardRules', id: 'original-route'});
  draft = patchRouteStrategy(draft, 'filter', 'minimum', undefined);
  draft = patchRouteStrategy(draft, 'sendPolicy', 'deadband', 0);
  draft.routePointIdsText = 'input\r\nderived\n';
  const next = JSON.parse(write(text, draft));
  const route = next.forwardRules[0];
  assert.deepEqual(route.filter.pointIds, ['input', 'derived']);
  assert.equal(Object.hasOwn(route.filter, 'minimum'), false);
  assert.deepEqual(route.filter.vendorFilter, {keep: true});
  assert.deepEqual(route.sendPolicy.vendorPolicy, [3, 4]);
  assert.equal(route.sendPolicy.deadband, 0);
  assert.deepEqual(route.extension, project.forwardRules[0].extension);
  assert.deepEqual(next.bindings, project.bindings);
  assert.match(routeStrategySummary(route), /2 个输出点.*变化或周期发送.*250 ms.*持久补发/);
  assert.deepEqual(JSON.parse(text), project);
});

test('route filter rejects missing or duplicate point references and empty, unknown or duplicate qualities', () => {
  const text = json(fixture());
  const initial = beginMappingDraft({text, revision: '3', kind: 'forwardRules', id: 'original-route'});
  for (const [filter, message] of [
    [{pointIds: ['missing']}, /过滤点位不存在/],
    [{pointIds: ['input', 'input']}, /稳定 ID 不能重复/],
    [{pointIds: 'input'}, /稳定 ID 数组/],
    [{qualities: []}, /至少一种品质/],
    [{qualities: ['unobserved']}, /至少一种品质/],
    [{qualities: ['good', 'good']}, /品质不能重复/],
    [{minimum: Infinity}, /下限须为有限数/],
    [{maximum: '2'}, /上限须为有限数/],
    [{minimum: 3, maximum: 2}, /下限不能大于上限/],
  ]) assert.throws(() => write(text, {...initial, record: {...initial.record, enabled: false, filter}}), message);
  assert.throws(() => write(text, {...initial, routePointIdsText: 'input\ninput'}), /稳定 ID 不能重复/);
  assert.throws(() => write(text, {...initial, routePointIdsText: ' input'}), /不存在/);
  assert.equal(initial.record.filter, undefined);
});

test('route send policies validate every supplied interval and never coerce numbers or durable flags', () => {
  const text = json(fixture());
  const initial = beginMappingDraft({text, revision: '3', kind: 'forwardRules', id: 'original-route'});
  for (const sendPolicy of [
    {mode: 'unknown'}, {deadband: -1}, {deadband: NaN}, {deadband: '1'},
    {intervalMs: 99}, {intervalMs: 86400001}, {intervalMs: 100.5}, {intervalMs: '1000'}, {durable: 'true'},
  ]) assert.throws(() => write(text, {...initial, record: {...initial.record, sendPolicy}}));
  for (const mode of ['onChange', 'everyUpdate', 'periodic', 'changeOrPeriodic']) {
    const route = JSON.parse(write(text, {...initial, record: {...initial.record, sendPolicy: {mode, deadband: 0, intervalMs: 100, durable: false}}})).forwardRules[0];
    assert.equal(route.sendPolicy.mode, mode);
    assert.equal(route.sendPolicy.intervalMs, 100);
  }
  const route = JSON.parse(write(text, {...initial, record: {...initial.record, sendPolicy: {mode: 'periodic'}}})).forwardRules[0];
  assert.equal(routeStrategyValues(route).sendPolicy.intervalMs, 1000);
  assert.throws(() => write(text, {...initial, record: {...initial.record, sendPolicy: {mode: 'onChange', intervalMs: 50}}}), /发送周期/);
});


test('timed IEC104 output requires station timezone and preserves scalar kind checks', () => {
  const project = fixture();
  let text = json(project);
  const status = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'out'});
  status.record.address.typeId = 30;
  assert.throws(() => write(text, status), /stationTimeZone/);
  project.channels[1].config.stationTimeZone = 'UTC'; text = json(project);
  const valid = beginMappingDraft({text, revision: '3', kind: 'bindings', id: 'out'});
  valid.record.address.typeId = 30;
  assert.equal(JSON.parse(write(text, valid)).bindings[1].address.typeId, 30);
  valid.record.address.typeId = 36;
  assert.throws(() => write(text, valid), /点位|类型/);
  valid.record.pointId = 'measurement';
  assert.equal(JSON.parse(write(text, valid)).bindings[1].address.typeId, 36);
});


test('output binding view preserves input, unsupported addresses and full-project extensions on save', () => {
  const original = fixture(), text = json(original);
  assert.deepEqual(pageMappingRecords(original, 'bindings', '', 0, 25, 1).rows.map(row => row.id), ['out']);
  assert.deepEqual(pageMappingRecords(original, 'bindings', '', 0, 25, 0).rows.map(row => row.id), ['in', 'non-iec']);
  const draft = beginMappingDraft({text, revision: '3', kind: 'bindings', bindingMode: 1});
  assert.equal(draft.record.mode, 1);
  draft.record = {...draft.record, id: 'new-out', pointId: 'input', channelId: 'second-server'};
  const next = JSON.parse(write(text, draft));
  assert.deepEqual(next.bindings.slice(0, original.bindings.length), original.bindings);
  assert.deepEqual(next.channels, original.channels);
  assert.deepEqual(next.extension, original.extension);
});
