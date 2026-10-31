import assert from 'node:assert/strict';
import test from 'node:test';
import {parseChannelProject, beginChannelDraft, beginChannelDeletion, writeChannelDraft,
  channelDraftConflict, channelReferenceImpact, pageChannelRecords} from '../src/features/management/channelDraft.mjs';

const fixture = () => ({
  schemaVersion: 6, extension: {keep: true}, forwardConflictPolicy: 0, channelFailurePolicy: 1,
  channels: [
    {id: 'client', name: '采集', enabled: true, protocol: 0, role: 0, extension: {keep: 'client'},
      requestQueue: {capacity: 19, timing: {operationTimeoutMs: 777, extension: true}, vendor: 'queue'},
      config: {type: 'iec104-client', remoteAddress: '127.0.0.1', port: 2404, commonAddress: 1, localAddress: '', stationTimeZone: 'Asia/Shanghai',
        autoReconnect: true, reconnectIntervalMs: 5000, automaticGeneralInterrogation: true, vendor: {keep: 'config'}}},
    {id: 'server', name: '转发', enabled: true, protocol: 0, role: 1,
      config: {type: 'iec104-server', listenAddress: '127.0.0.1', port: 2405, commonAddress: 1,
        maximumConnections: 4, independentSessions: false, interrogationEnabled: true, clockSynchronizationEnabled: true}},
    {id: 'udp', name: '其他协议', enabled: false, protocol: 3, role: 3,
      config: {type: 'udp-receiver', listenAddress: '127.0.0.1', listenPort: 4000, opaque: {array: [1, 2], policy: 'preserve'}},
      requestQueue: {capacity: 33}, extension: {keep: 'udp'}},
  ],
  points: [{id: 'source', name: '源点'}, {id: 'derived', name: '派生点'}],
  bindings: [{id: 'same-id', channelId: 'client', pointId: 'source', enabled: false},
    {id: 'same-id', channelId: 'server', pointId: 'derived', enabled: true},
    {id: 'udp-input', channelId: 'udp', pointId: 'source', enabled: false}],
  forwardRules: [{id: 'same-id', sourceChannelId: 'client', targetChannelId: 'server', mappingGroupId: 'g', enabled: false},
    {id: 'same-id', sourceChannelId: 'udp', targetChannelId: 'server', mappingGroupId: 'g', enabled: true}],
  mappings: [{id: 'invert', sourcePointId: 'source', targetPointId: 'derived', groupId: 'g', operation: 4}],
  mappingGroups: [{id: 'g', name: '取反', enabled: true}],
});
const json = project => JSON.stringify(project, null, 2);
const write = (text, draft, revision = '3') => JSON.parse(writeChannelDraft({text, revision, draft}));

test('creates both supported IEC104 roles without replacing the existing engineering graph', () => {
  for (const type of ['iec104-client', 'iec104-server']) {
    const original = fixture(), text = json(original);
    const draft = beginChannelDraft({text, revision: '3', type});
    draft.record.id = 'new-channel'; draft.record.name = '新通道';
    if (type === 'iec104-client') draft.record.config.remoteAddress = '127.0.0.2';
    const next = write(text, draft);
    assert.equal(next.channels.length, 4);
    assert.equal(next.channels.at(-1).protocol, 0);
    assert.equal(next.channels.at(-1).role, type === 'iec104-client' ? 0 : 1);
    assert.equal(next.channels.at(-1).config.type, type);
    assert.deepEqual(next.channels.slice(0, 3), original.channels);
    for (const key of ['points', 'bindings', 'forwardRules', 'mappings', 'mappingGroups', 'extension']) assert.deepEqual(next[key], original[key]);
  }
});

test('copies only one deep-cloned channel, defaults to disabled and accepts an offline same-port server copy', () => {
  for (const id of ['client', 'server', 'udp']) {
    const original = fixture(), text = json(original);
    const draft = beginChannelDraft({text, revision: '3', mode: 'copy', id});
    assert.equal(draft.record.id, ''); assert.equal(draft.record.enabled, false);
    assert.throws(() => write(text, draft), /稳定 ID/);
    draft.record.id = `${id}-copy`;
    const next = write(text, draft), copy = next.channels.at(-1), source = original.channels.find(channel => channel.id === id);
    assert.equal(copy.enabled, false); assert.deepEqual(copy.config, id === 'server' ? {...source.config, stationTimeZone:'UTC'} : source.config);
    assert.deepEqual(copy.requestQueue, source.requestQueue); assert.deepEqual(copy.extension, source.extension);
    for (const key of ['bindings', 'forwardRules', 'points', 'mappings', 'mappingGroups']) assert.deepEqual(next[key], original[key]);
    if (id === 'client') {draft.record.config.vendor.keep = 'changed'; assert.equal(source.config.vendor.keep, 'config');}
  }
});

test('edits client/server full communication fields and name while preserving queue and unknown fields', () => {
  const original = fixture(), text = json(original);
  const draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'});
  draft.record.name = '改名'; draft.record.config = {...draft.record.config, remoteAddress: '127.0.0.2', port: 2500,
    commonAddress: 42, localAddress: '127.0.0.3', stationTimeZone: 'UTC', autoReconnect: false, reconnectIntervalMs: 123,
    automaticGeneralInterrogation: false};
  const next = write(text, draft);
  assert.equal(next.channels[0].name, '改名'); assert.equal(next.channels[0].config.reconnectIntervalMs, 123);
  assert.equal(next.channels[0].config.autoReconnect, false); assert.equal(next.channels[0].config.automaticGeneralInterrogation, false);
  assert.deepEqual(next.channels[0].requestQueue, original.channels[0].requestQueue);
  assert.deepEqual(next.channels[0].config.vendor, original.channels[0].config.vendor);
  assert.deepEqual(next.channels[0].extension, original.channels[0].extension);
  const server = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'server'});
  server.record.config = {...server.record.config, maximumConnections: 10, independentSessions: true,
    interrogationEnabled: false, clockSynchronizationEnabled: false};
  assert.deepEqual(write(text, server).channels[1].config, server.record.config);
});

test('other protocol name/enable edits keep opaque communication data and prohibit type or config rewrites', () => {
  const original = fixture(), text = json(original);
  const draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'udp'});
  draft.record.name = 'UDP 改名'; draft.record.enabled = true;
  const next = write(text, draft);
  assert.deepEqual(next.channels[2], {...original.channels[2], name: 'UDP 改名', enabled: true});
  draft.record.config.opaque.policy = 'unexpected';
  assert.throws(() => write(text, draft), /工程 JSON 编辑/);
  draft.record.config = structuredClone(original.channels[2].config); draft.record.role = 2;
  assert.throws(() => write(text, draft), /协议、角色/);
});

test('deletion previews all disabled references and cascades by foreign keys rather than duplicate child IDs', () => {
  const original = fixture(), text = json(original);
  const draft = beginChannelDeletion({text, revision: '3', id: 'client'});
  assert.equal(draft.impact.bindings.length, 1); assert.equal(draft.impact.routes.length, 1);
  assert.equal(draft.impact.bindings[0].enabled, false); assert.equal(draft.impact.routes[0].enabled, false);
  assert.deepEqual(draft.impact.pointIds, ['source', 'derived']);
  assert.deepEqual(draft.impact.mappingIds, ['invert']);
  assert.throws(() => write(text, draft), /确认通道及关联/);
  draft.confirmed = true;
  const next = write(text, draft);
  assert.deepEqual(next.channels, original.channels.slice(1));
  assert.deepEqual(next.bindings, original.bindings.slice(1));
  assert.deepEqual(next.forwardRules, original.forwardRules.slice(1));
  for (const key of ['points', 'mappings', 'mappingGroups', 'extension']) assert.deepEqual(next[key], original[key]);
  assert.equal(original.channels.length, 3);
});

test('deleting a target previews and removes routes in either direction while keeping unrelated channels and graph records', () => {
  const original = fixture(); original.forwardRules.push({id: 'server-source', sourceChannelId: 'server', targetChannelId: 'udp', mappingGroupId: 'g', enabled: false});
  const text = json(original), draft = beginChannelDeletion({text, revision: '3', id: 'server'});
  assert.equal(draft.impact.routes.length, 3);
  draft.confirmed = true;
  const next = write(text, draft);
  assert.deepEqual(next.forwardRules, []); assert.deepEqual(next.bindings, [original.bindings[0], original.bindings[2]]);
  assert.deepEqual(next.points, original.points); assert.deepEqual(next.mappings, original.mappings);
});

test('disable impact retains all references for explicit server validation rather than silently repairing the graph', () => {
  const original = fixture(), text = json(original), impact = channelReferenceImpact(original, 'client');
  assert.equal(impact.bindings.length, 1); assert.equal(impact.routes.length, 1);
  const draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'}); draft.record.enabled = false;
  const next = write(text, draft);
  assert.equal(next.channels[0].enabled, false); assert.deepEqual(next.bindings, original.bindings); assert.deepEqual(next.forwardRules, original.forwardRules);
});

test('all draft actions preserve unfinished edits and reject a changed text or revision', () => {
  const text = json(fixture());
  for (const draft of [beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'}),
    beginChannelDraft({text, revision: '3', mode: 'copy', id: 'client'}), beginChannelDeletion({text, revision: '3', id: 'client'})]) {
    draft.record.name = '未写入字段';
    assert.match(channelDraftConflict(draft, text, '4'), /草稿修订已变化/);
    assert.throws(() => write(text, draft, '4'), /草稿修订已变化/);
    assert.throws(() => write(`${text} `, draft), /工程文本/);
    assert.throws(() => write('{', draft), /工程文本/);
    assert.equal(draft.record.name, '未写入字段');
  }
});

test('rejects duplicate IDs, protocol conversion, malformed collections and invalid complete communication fields', () => {
  const text = json(fixture());
  const copy = beginChannelDraft({text, revision: '3', mode: 'copy', id: 'server'});
  copy.record.id = 'server'; assert.throws(() => write(text, copy), /相同通道 ID/);
  copy.record.id = '   '; assert.throws(() => write(text, copy), /稳定 ID/);
  for (const [fields, expression] of [[{port: 0}, /端口/], [{commonAddress: 65536}, /公共地址/],
    [{maximumConnections: 11}, /最大连接数/], [{independentSessions: 'true'}, /布尔值/]]) {
    const draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'server'});
    Object.assign(draft.record.config, fields); assert.throws(() => write(text, draft), expression);
  }
  const edited = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'});
  edited.record.id = 'renamed'; assert.throws(() => write(text, edited), /稳定 ID 不可修改/);
  assert.throws(() => beginChannelDraft({text, revision: '3', type: 'mqtt'}), /仅支持 IEC104/);
  assert.throws(() => parseChannelProject(json({...fixture(), bindings: {}})), /bindings 必须是数组/);
  assert.throws(() => parseChannelProject(json({...fixture(), schemaVersion: 5})), /schemaVersion 6/);
  const duplicated = fixture(); duplicated.channels.push({...duplicated.channels[0]});
  assert.throws(() => beginChannelDeletion({text: json(duplicated), revision: '3', id: 'client'}), /ID 重复/);
});

test('engineering channel IDs accept nonempty Unicode and spaces without inheriting SOE projection limits', () => {
  const text = json(fixture());
  const draft = beginChannelDraft({text, revision: '3', mode: 'copy', id: 'server'});
  draft.record.id = '新通道 with spaces ' + 'x'.repeat(80);
  assert.equal(write(text, draft).channels.at(-1).id, draft.record.id);
});

test('existing legal full-schema intervals and common address 65535 survive metadata edits and channel copies', () => {
  for (const interval of [3600001, 2147483647]) {
    const original = fixture(); original.channels[0].config.reconnectIntervalMs = interval;
    original.channels[0].config.commonAddress = 65535; original.channels[1].config.commonAddress = 65535;
    const text = json(original);
    for (const mode of ['edit', 'copy']) {
      const client = beginChannelDraft({text, revision: '3', mode, id: 'client'});
      client.record.name = '只改名称'; if (mode === 'copy') client.record.id = 'copy-client';
      const saved = write(text, client).channels.find(channel => channel.id === client.record.id);
      assert.equal(saved.config.reconnectIntervalMs, interval); assert.equal(saved.config.commonAddress, 65535);
      const server = beginChannelDraft({text, revision: '3', mode, id: 'server'});
      server.record.name = '只改名称'; if (mode === 'copy') server.record.id = 'copy-server';
      assert.equal(write(text, server).channels.find(channel => channel.id === server.record.id).config.commonAddress, 65535);
    }
  }
  const text = json(fixture());
  for (const interval of [0, -1, 1.25, 2147483648]) {
    const draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'});
    draft.record.config.reconnectIntervalMs = interval;
    assert.throws(() => write(text, draft), /重连间隔/);
  }
});

test('metadata editing expands implicit valid channel defaults without changing unknown fields', () => {
  const project = fixture(); delete project.channels[0].enabled;
  project.channels[0].config = {type: 'iec104-client', remoteAddress: '127.0.0.1', vendor: {keep: true}};
  const text = json(project), draft = beginChannelDraft({text, revision: '3', mode: 'edit', id: 'client'});
  draft.record.name = '默认字段通道';
  const saved = write(text, draft).channels[0];
  assert.equal(saved.enabled, true); assert.equal(saved.config.port, 2404);
  assert.equal(saved.config.automaticGeneralInterrogation, true); assert.deepEqual(saved.config.vendor, {keep: true});
});

test('channel lists search before pagination and bound rendering with thousands of imported channels', () => {
  const project = fixture(); project.channels = Array.from({length: 2500}, (_, index) => ({id: `channel-${index}`, name: `通道${index}`, config: {type: index < 40 ? 'iec104-server' : 'iec104-client'}}));
  assert.equal(pageChannelRecords(project).rows.length, 25);
  const second = pageChannelRecords(project, 'IEC104-SERVER', 25);
  assert.equal(second.total, 40); assert.equal(second.rows.length, 15); assert.equal(second.rows[0].id, 'channel-25');
  assert.equal(pageChannelRecords(project, '', 0, 2500).rows.length, 50);
  assert.equal(pageChannelRecords(project, 'channel-2499', 2400).offset, 0);
  assert.deepEqual(pageChannelRecords(null).rows, []);
});


test('channel scopes partition Client/Receiver and Server/Sender without changing records', () => {
  const project = fixture();
  project.channels.push({id: 'sender', role: 2, config: {type: 'udp-sender', opaque: true}}, {id: 'unknown', role: 99});
  const before = structuredClone(project);
  assert.deepEqual(pageChannelRecords(project, '', 0, 25, 'forwarding').rows.map(row => row.id), ['server', 'sender']);
  assert.deepEqual(pageChannelRecords(project, '', 0, 25, 'acquisition').rows.map(row => row.id), ['client', 'udp', 'unknown']);
  assert.deepEqual(project, before);
});
