import assert from 'node:assert/strict';
import test from 'node:test';
import {
  beginPointDraft, pointDraftConflict, writePointDraft, parsePointProject,
  pointDeletionImpact, pagePointRecords, pagePointRows,
} from '../src/features/management/pointDraft.mjs';

const fixture = () => ({schemaVersion: 6, extension: {keep: true},
  points: [
    {id: 'input', name: '原始测量', description: '源点', kind: 1, valueType: 2, unit: 'V', vendor: {keep: true}},
    {id: 'middle', name: '派生测量', description: '', kind: 1, valueType: 2, unit: 'V'},
    {id: 'output', name: '二级派生', description: '', kind: 1, valueType: 2, unit: 'V'},
    {id: 'other', name: '独立点', description: '', kind: 0, valueType: 1, unit: ''},
  ],
  channels: [{id: 'source', enabled: true}, {id: 'target', enabled: true}, {id: 'other-source', enabled: true}],
  bindings: [
    {id: 'input-binding', pointId: 'input', channelId: 'source', mode: 0, enabled: true, address: {type: 'iec104', ioa: 1, typeId: 13}},
    {id: 'middle-output', pointId: 'middle', channelId: 'target', mode: 1, enabled: true, address: {type: 'iec104', ioa: 2, typeId: 13}},
    {id: 'output-binding', pointId: 'output', channelId: 'target', mode: 1, enabled: true, address: {type: 'iec104', ioa: 3, typeId: 13}},
    {id: 'other-binding', pointId: 'other', channelId: 'other-source', mode: 0, enabled: false, address: {type: 'udp', opaque: ['retain']}},
  ],
  mappingGroups: [{id: 'chain', name: '转换链', enabled: true}],
  mappings: [
    {id: 'first', sourcePointId: 'input', targetPointId: 'middle', groupId: 'chain', operation: 1, scale: 2, offset: 0, enabled: true},
    {id: 'second', sourcePointId: 'middle', targetPointId: 'output', groupId: 'chain', operation: 2, scale: 1, offset: 10, enabled: true},
  ],
  forwardRules: [{id: 'route', sourceChannelId: 'source', targetChannelId: 'target', mappingGroupId: 'chain', enabled: true, extension: {keep: true}}],
});
const json = project => JSON.stringify(project, null, 2);
const write = (text, draft, revision = '7') => writePointDraft({text, revision, draft});

test('adds an unbound derived point with each real schema type combination and preserves the full project', () => {
  for (const [kind, valueType] of [[0, 0], [0, 1], [1, 1], [1, 2]]) {
    const original = fixture(), text = json(original);
    const draft = beginPointDraft({text, revision: '7'});
    draft.record = {...draft.record, id: `derived-${kind}-${valueType}`, name: '新派生点', kind, valueType, unit: '自定义单位'};
    const next = JSON.parse(write(text, draft));
    assert.equal(next.points.length, original.points.length + 1);
    assert.equal(next.points.at(-1).valueType, valueType);
    assert.equal(Object.hasOwn(next.points.at(-1), 'enabled'), false);
    for (const key of ['channels', 'bindings', 'mappings', 'mappingGroups', 'forwardRules', 'extension']) assert.deepEqual(next[key], original[key]);
    assert.equal(original.points.length, 4);
  }
});

test('edits point attributes without changing its ID, bindings, mappings or imported extension fields', () => {
  const original = fixture(), text = json(original);
  const draft = beginPointDraft({text, revision: '7', mode: 'edit', id: 'input'});
  assert.equal(draft.references.bindings.length, 1);
  assert.equal(draft.references.mappings.length, 1);
  draft.record = {...draft.record, name: '新名称', description: '维护说明', unit: 'kV', kind: 1, valueType: 1};
  const next = JSON.parse(write(text, draft));
  assert.equal(next.points[0].name, '新名称');
  assert.equal(next.points[0].valueType, 1);
  assert.deepEqual(next.points[0].vendor, {keep: true});
  assert.deepEqual(next.bindings, original.bindings);
  assert.deepEqual(next.mappings, original.mappings);
  draft.record.id = 'renamed';
  assert.throws(() => write(text, draft), /稳定 ID 不可修改/);
});

test('copy requires a new ID and copies only the definition, including opaque fields', () => {
  const original = fixture(), text = json(original);
  const draft = beginPointDraft({text, revision: '7', mode: 'copy', id: 'input'});
  assert.equal(draft.sourceId, 'input');
  assert.equal(draft.record.id, '');
  assert.throws(() => write(text, draft), /请输入点位稳定 ID/);
  draft.record.id = 'input';
  assert.throws(() => write(text, draft), /已有相同/);
  draft.record.id = 'copied';
  const next = JSON.parse(write(text, draft));
  assert.deepEqual(next.points.at(-1), {...original.points[0], id: 'copied'});
  for (const key of ['bindings', 'mappings', 'forwardRules', 'channels']) assert.deepEqual(next[key], original[key]);
});

test('legacy stable IDs and exact text survive editing without ASCII restrictions or silent trimming', () => {
  const project = fixture();
  const legacyId = '旧点位/' + 'long-id-'.repeat(12);
  project.points[0].id = legacyId;
  project.bindings[0].pointId = legacyId;
  project.mappings[0].sourcePointId = legacyId;
  const text = json(project), draft = beginPointDraft({text, revision: '7', mode: 'edit', id: legacyId});
  draft.record = {...draft.record, name: '  保留名称空格  ', description: '第一行\n第二行', unit: ' V '};
  const next = JSON.parse(write(text, draft));
  assert.equal(next.points[0].id, legacyId);
  assert.equal(next.points[0].name, '  保留名称空格  ');
  assert.equal(next.points[0].description, '第一行\n第二行');
  assert.equal(next.points[0].unit, ' V ');
  assert.deepEqual(next.bindings, project.bindings);
});

test('point deletion previews all direct references and downstream route loss, then requires confirmation', () => {
  const project = fixture(), text = json(project);
  const draft = beginPointDraft({text, revision: '7', mode: 'delete', id: 'input'});
  assert.deepEqual(draft.impact.bindings.map(item => item.id), ['input-binding']);
  assert.deepEqual(draft.impact.mappings.map(item => item.id), ['first']);
  const route = draft.impact.routes[0];
  assert.equal(route.beforeInputCount, 1);
  assert.equal(route.afterInputCount, 0);
  assert.equal(route.beforeOutputCount, 2);
  assert.equal(route.afterOutputCount, 0);
  assert.deepEqual(route.lostReachablePointIds, ['input', 'middle', 'output']);
  assert.deepEqual(route.newlyUnreachableMappings.map(item => item.id), ['second']);
  assert.throws(() => write(text, draft), /确认点位/);
  draft.confirmed = true;
  const next = JSON.parse(write(text, draft));
  assert.equal(next.points.some(point => point.id === 'input'), false);
  assert.equal(next.bindings.some(binding => binding.pointId === 'input'), false);
  assert.deepEqual(next.mappings, [project.mappings[1]]);
  for (const key of ['forwardRules', 'mappingGroups', 'channels']) assert.deepEqual(next[key], project[key]);
});

test('cascade removes input/output and source/target references by actual point, never by duplicated child IDs', () => {
  const project = fixture();
  project.bindings.push({...project.bindings[1], id: 'input-binding', pointId: 'other', enabled: false});
  project.bindings.push({...project.bindings[0], id: 'other-output', mode: 1});
  project.mappings.push({...project.mappings[0], id: 'first', sourcePointId: 'other', targetPointId: 'output', enabled: false});
  project.mappings.push({...project.mappings[0], id: 'target-reference', sourcePointId: 'other', targetPointId: 'input', enabled: false});
  const text = json(project), draft = beginPointDraft({text, revision: '7', mode: 'delete', id: 'input'});
  assert.equal(draft.impact.bindings.length, 2);
  assert.equal(draft.impact.mappings.length, 2);
  draft.confirmed = true;
  const next = JSON.parse(write(text, draft));
  assert.deepEqual(next.bindings.find(binding => binding.id === 'input-binding'), project.bindings[4]);
  assert.deepEqual(next.mappings.find(mapping => mapping.id === 'first'), project.mappings[2]);
  assert.deepEqual(next.bindings.find(binding => binding.id === 'other-binding'), project.bindings[3]);
  assert.deepEqual(next.forwardRules, project.forwardRules);
});

test('removing a middle point predicts output loss while retaining routes and unrelated source inputs', () => {
  const project = fixture(), impact = pointDeletionImpact(project, 'middle');
  assert.equal(impact.mappings.length, 2);
  assert.equal(impact.routes[0].beforeInputCount, 1);
  assert.equal(impact.routes[0].afterInputCount, 1);
  assert.equal(impact.routes[0].afterOutputCount, 0);
  assert.deepEqual(impact.routes[0].lostOutputBindings.map(binding => binding.id), ['middle-output', 'output-binding']);
  assert.deepEqual(impact.routes[0].lostReachablePointIds, ['middle', 'output']);
});

test('rejects stale baselines, malformed JSON and duplicate point IDs without losing form values', () => {
  const text = json(fixture()), draft = beginPointDraft({text, revision: '7', mode: 'edit', id: 'input'});
  draft.record.name = '未写入的表单';
  assert.match(pointDraftConflict(draft, text, '8'), /修订已变化/);
  assert.throws(() => write(text, draft, '8'), /修订已变化/);
  assert.throws(() => write('{', draft), /文本或草稿修订已变化/);
  assert.equal(draft.record.name, '未写入的表单');
  assert.equal(pagePointRecords(null, '').rows.length, 0);
  const duplicated = fixture();
  duplicated.points.push({...duplicated.points[0], name: '歧义点'});
  assert.throws(() => beginPointDraft({text: json(duplicated), revision: '7', mode: 'delete', id: 'input'}), /稳定 ID 重复/);
  assert.throws(() => parsePointProject(json({...fixture(), points: {opaque: true}})), /points 必须是数组/);
  assert.throws(() => parsePointProject(json({...fixture(), schemaVersion: 5})), /schemaVersion 6/);
});

test('enforces mandatory names, unique IDs and the actual PointKind/ValueType combinations', () => {
  const text = json(fixture());
  const initial = beginPointDraft({text, revision: '7'});
  initial.record = {...initial.record, id: 'new-point', name: '新点'};
  for (const [patch, message] of [
    [{name: ' '}, /点位名称/], [{id: 'input'}, /相同的点位稳定 ID/],
    [{kind: 0, valueType: 2}, /状态点支持/], [{kind: 1, valueType: 0}, /测量点支持/],
    [{kind: 2, valueType: 1}, /状态点支持/], [{kind: 0, valueType: '1'}, /状态点支持/],
  ]) assert.throws(() => write(text, {...initial, record: {...initial.record, ...patch}}), message);
});

test('large point and impact lists are searchable and bounded to pages without truncating the underlying impact', () => {
  const project = fixture();
  project.points.push(...Array.from({length: 2400}, (_, index) => ({id: `point-${index}`, name: index < 40 ? '定位点' : '普通点', kind: 0, valueType: 0, unit: ''})));
  project.bindings.push(...Array.from({length: 1200}, (_, index) => ({id: `linked-${index}`, pointId: 'input', channelId: 'target', mode: 1, enabled: false})));
  assert.equal(pagePointRecords(project, '').rows.length, 25);
  const filtered = pagePointRecords(project, '定位点', 25);
  assert.equal(filtered.total, 40);
  assert.equal(filtered.rows.length, 15);
  assert.equal(pagePointRecords(project, 'point-2399', 2375).offset, 0);
  const impact = pointDeletionImpact(project, 'input');
  assert.equal(impact.bindings.length, 1201);
  const page = pagePointRows(impact.bindings, 1200);
  assert.equal(page.total, 1201);
  assert.equal(page.rows.length, 1);
  assert.equal(pagePointRows(impact.bindings, 0, 1000).rows.length, 50);
});

test('cyclic unvalidated mappings do not trap the deletion preview or broaden its cascade', () => {
  const project = fixture();
  project.mappings.push({...project.mappings[0], id: 'cycle', sourcePointId: 'output', targetPointId: 'middle'});
  const impact = pointDeletionImpact(project, 'input');
  assert.equal(impact.routes[0].lostReachablePointIds.length, 3);
  assert.deepEqual(impact.mappings.map(mapping => mapping.id), ['first']);
  assert.equal(project.mappings.length, 3);
});

test('device point creation writes point and IEC104 input together, preserving all other records', () => {
  const original = fixture();
  original.channels[0] = {...original.channels[0], protocol: 0, role: 0, config: {type: 'iec104-client'}};
  const text = json(original), draft = beginPointDraft({text, revision: '7', channelId: 'source'});
  draft.record = {...draft.record, id: 'new-point', name: '设备新点'};
  assert.equal(draft.inputBinding.address.ioa, '', 'never invent a device address');
  draft.inputBinding.id = 'new-input'; draft.inputBinding.address.ioa = 23;
  const result = JSON.parse(write(text, draft));
  assert.deepEqual(result.points.slice(0, -1), original.points);
  assert.deepEqual(result.bindings.slice(0, -1), original.bindings);
  assert.deepEqual(result.bindings.at(-1), {id: 'new-input', enabled: true, address: {type: 'iec104', ioa: 23, typeId: 1}, channelId: 'source', pointId: 'new-point', mode: 0});
  for (const key of ['channels', 'extension', 'mappings', 'mappingGroups', 'forwardRules']) assert.deepEqual(result[key], original[key]);
  assert.equal(pagePointRecords(result, '', 0, 25, 'source').rows.some(point => point.id === 'new-point'), true);
  assert.deepEqual(JSON.parse(text), original);
  for (const mutate of [d => d.inputBinding.address.ioa = '', d => d.inputBinding.address.typeId = 13,
    d => d.inputBinding.id = 'input-binding', d => d.record.id = 'input']) {
    const invalid = structuredClone(draft); mutate(invalid); assert.throws(() => write(text, invalid));
  }
  assert.throws(() => write(text, draft, '8'), /修订已变化/);
});

test('device creation rejects unavailable scopes and reuses MMS address validation', () => {
  const project = fixture();
  project.channels[0] = {id: 'source', enabled: true, protocol: 1, role: 0, config: {type: 'iec61850-client'}};
  const text = json(project), draft = beginPointDraft({text, revision: '7', channelId: 'source'});
  draft.record = {...draft.record, id: 'mms-point', name: 'MMS 点'};
  draft.inputBinding.id = 'mms-input';
  assert.throws(() => write(text, draft), /domain/);
  draft.inputBinding.address.domain = 'IEDLD0'; draft.inputBinding.address.valueReference = 'GGIO1$ST$Ind1$stVal';
  const result = JSON.parse(write(text, draft));
  assert.equal(result.bindings.at(-1).address.access, 0);
  assert.equal(result.bindings.at(-1).pointId, 'mms-point');
  draft.inputBinding.address.access = 1;
  assert.throws(() => write(text, draft), /Observe/);
  for (const channel of [{...project.channels[0], enabled: false}, {...project.channels[0], role: 1}, {...project.channels[0], protocol: 99}]) {
    assert.throws(() => beginPointDraft({text: json({...project, channels: [channel]}), revision: '7', channelId: 'source'}), /采集通道/);
  }
  assert.throws(() => beginPointDraft({text, revision: '7', channelId: 'missing'}), /采集通道/);
  assert.throws(() => beginPointDraft({text: json({...project, channels: [project.channels[0], project.channels[0]]}), revision: '7', channelId: 'source'}), /采集通道/);
});
