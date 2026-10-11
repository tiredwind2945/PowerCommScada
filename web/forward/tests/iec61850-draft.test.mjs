import test from 'node:test';
import assert from 'node:assert/strict';
import {beginChannelDraft, writeChannelDraft} from '../src/features/management/channelDraft.mjs';
import {beginMappingDraft, writeMappingDraft, changeBindingProtocol, isEditableBinding} from '../src/features/management/mappingDraft.mjs';
import {iec61850ConfigDefaults, subscriptionDefaults, iec61850AddressDefaults, validateIec61850Address, catalogPointSuggestions} from '../src/features/management/iec61850Draft.mjs';
import {createResourceState, resourceDraftConflict, writeResourceDraft, acceptResourceResponse, readSclFile, pageCatalog} from '../src/features/management/iec61850Resource.mjs';

const revision = '9223372036854775806';
const resource = (id = 'a'.repeat(64), contentBase64 = 'PD94bWw/Pg==') => ({id, sha256: id, fileName: 'station.scd', contentBase64});
const fixture = () => ({schemaVersion: 6, extension: {keep: true}, channels: [], points: [{id: 'point', name: '状态', kind: 0, valueType: 0}], bindings: [],
  mappings: [], mappingGroups: [], forwardRules: [], iec61850Resources: [resource()]});
const text = value => JSON.stringify(value, null, 2);
function channel(type, id) {
  const config = iec61850ConfigDefaults(type);
  Object.assign(config, {scdResourceId: resource().id});
  if (type.endsWith('client')) Object.assign(config, {remoteAddress: '127.0.0.1', expectedIed: 'IED1', defaultAccessPoint: 'AP1'});
  else config.iedFilter = ['IED1'];
  return {id, name: id, protocol: 1, role: type.endsWith('client') ? 0 : 1, enabled: true, config};
}

test('MMS roles, subscriptions and copies retain the full engineering graph and opaque fields', () => {
  const original = fixture();
  for (const type of ['iec61850-client', 'iec61850-server']) {
    const source = text(original), draft = beginChannelDraft({text: source, revision, type});
    draft.record = {...channel(type, type), vendor: {keep: true}, requestQueue: {capacity: 17}};
    draft.record.config.vendor = {preserve: 'config'};
    if (draft.record.role === 0) draft.record.config.subscriptions = [{...subscriptionDefaults(), id: 'report-1', domain: 'IED1LD0', reportControlReference: 'LLN0$BR$brcb', vendor: {opaque: true}}];
    const created = JSON.parse(writeChannelDraft({text: source, revision, draft}));
    for (const key of ['extension', 'iec61850Resources', 'bindings', 'points', 'mappings', 'mappingGroups', 'forwardRules']) assert.deepEqual(created[key], original[key]);
    const savedText = text(created), edit = beginChannelDraft({text: savedText, revision, mode: 'edit', id: type});
    edit.record.name = '更新名称';
    if (edit.record.role === 0) edit.record.config.subscriptions[0].required = false;
    const edited = JSON.parse(writeChannelDraft({text: savedText, revision, draft: edit})).channels[0];
    assert.deepEqual(edited.config.vendor, {preserve: 'config'}); assert.deepEqual(edited.requestQueue, {capacity: 17});
    if (edited.role === 0) assert.deepEqual(edited.config.subscriptions[0].vendor, {opaque: true});
    edit.record.id = 'other'; assert.throws(() => writeChannelDraft({text: savedText, revision, draft: edit}), /稳定 ID/);
    const copy = beginChannelDraft({text: savedText, revision, mode: 'copy', id: type}); copy.record.id = 'copy';
    const copied = JSON.parse(writeChannelDraft({text: savedText, revision, draft: copy}));
    assert.equal(copied.channels[1].enabled, false); assert.deepEqual(copied.channels[1].config, created.channels[0].config);
    assert.deepEqual(copied.bindings, created.bindings); assert.deepEqual(copied.iec61850Resources, original.iec61850Resources);
  }
});

test('MMS forms reject duplicate subscriptions, invalid integer limits and unsupported capability masks before writing', () => {
  const original = fixture(); original.channels = [channel('iec61850-client', 'client'), channel('iec61850-server', 'server')];
  const source = text(original);
  for (const [id, key, invalid] of [['client', 'port', 0], ['client', 'requestTimeoutMs', 0], ['client', 'associationTimeoutMs', 1.5],
    ['client', 'reconnectIntervalMs', 2147483648], ['server', 'requiredCapabilities', 2], ['server', 'requiredCapabilities', 65], ['server', 'maximumConnections', 0]]) {
    const draft = beginChannelDraft({text: source, revision, mode: 'edit', id}); draft.record.config[key] = invalid;
    assert.throws(() => writeChannelDraft({text: source, revision, draft}));
  }
  const draft = beginChannelDraft({text: source, revision, mode: 'edit', id: 'client'});
  const report = {...subscriptionDefaults(), id: 'same', domain: 'IED1LD0', reportControlReference: 'LLN0$RP$urcb'};
  draft.record.config.subscriptions = [report, {...report}];
  assert.throws(() => writeChannelDraft({text: source, revision, draft}), /不能重复/);
  draft.record.config.subscriptions = [{...report, maximumSegments: 33}];
  assert.throws(() => writeChannelDraft({text: source, revision, draft}), /最大分段/);
  draft.record.config.subscriptions = [{...report, reservationSeconds: 65536}];
  assert.throws(() => writeChannelDraft({text: source, revision, draft}), /保留秒数/);
});

test('existing MMS implicit server and report defaults remain editable without losing extensions', () => {
  const original = fixture(); original.channels = [channel('iec61850-server', 'server'), channel('iec61850-client', 'client')];
  original.channels[0].config.networkBindings = [{serviceAddress: '127.0.0.1', ied: 'IED1', accessPoint: 'AP1', extension: {keep: true}}];
  original.channels[1].config.subscriptions = [{id: 'report', domain: 'IED1LD0', reportControlReference: 'LLN0$BR$rcb', extension: true}];
  const source = text(original);
  for (const id of ['server', 'client']) {
    const draft = beginChannelDraft({text: source, revision, mode: 'edit', id}); draft.record.name = '只改名称';
    const saved = JSON.parse(writeChannelDraft({text: source, revision, draft})).channels.find(item => item.id === id);
    if (id === 'server') {assert.equal(saved.config.networkBindings[0].networkLeg, ''); assert.deepEqual(saved.config.networkBindings[0].extension, {keep: true});}
    else {assert.equal(saved.config.subscriptions[0].maximumBytes, 1048576); assert.equal(saved.config.subscriptions[0].extension, true);}
  }
});

test('MMS binding data addresses derive Observe/Publish from direction and retain nested extensions', () => {
  const original = fixture(); original.channels = [channel('iec61850-client', 'client'), channel('iec61850-server', 'server')];
  const source = text(original);
  for (const mode of [0, 1]) {
    let draft = changeBindingProtocol(beginMappingDraft({text: source, revision, kind: 'bindings'}), 'iec61850');
    draft.record = {...draft.record, id: `binding-${mode}`, pointId: 'point', channelId: mode === 0 ? 'client' : 'server', mode,
      address: {...iec61850AddressDefaults(mode), ied: mode === 0 ? '' : 'IED1', accessPoint: mode === 0 ? '' : 'AP1', domain: 'IED1LD0', valueReference: 'GGIO1$ST$Ind1$stVal', extension: {keep: true}}, extension: 'binding'};
    const next = JSON.parse(writeMappingDraft({text: source, revision, draft}));
    assert.equal(next.bindings[0].address.access, mode); assert.ok(isEditableBinding(next.bindings[0], next));
    const saved = text(next), edit = beginMappingDraft({text: saved, revision, kind: 'bindings', id: `binding-${mode}`});
    edit.record.address.valueReference = 'GGIO1$ST$Ind2$stVal';
    assert.deepEqual(JSON.parse(writeMappingDraft({text: saved, revision, draft: edit})).bindings[0].address.extension, {keep: true});
    assert.throws(() => changeBindingProtocol(edit, 'iec104'), /不可/);
    edit.record.address.type = 'iec104'; assert.throws(() => writeMappingDraft({text: saved, revision, draft: edit}), /不可/);
    draft.record.address.access = 1 - mode; assert.throws(() => writeMappingDraft({text: source, revision, draft}), /Observe/);
  }
  assert.throws(() => validateIec61850Address({...iec61850AddressDefaults(), domain: 'D', valueReference: 'GGIO1$CO$SPCSO1$ctlVal'}, 0), /控制/);
  assert.doesNotThrow(() => validateIec61850Address({...iec61850AddressDefaults(), domain: 'D', valueReference: 'GGIO1$CO$SPCSO1$ctlVal'}, 0, {enabled: false}));
  assert.throws(() => validateIec61850Address({...iec61850AddressDefaults(), domain: 'D', valueReference: 'GGIO1$ST$Ind1$stVal', qualityReference: 'GGIO1$CO$Ind1$q'}, 0), /控制/);
  assert.throws(() => validateIec61850Address({...iec61850AddressDefaults(1), domain: 'D', valueReference: 'GGIO1$ST$Ind1$stVal'}, 1), /显式/);
});

test('SCL file upload preserves every byte without decoding or parsing XML', async () => {
  const bytes = Uint8Array.from([0xef, 0xbb, 0xbf, 0x3c, 0x80, 0x00, 0xff, 0x3e]);
  const file = {name: '原件.scd', size: bytes.length, arrayBuffer: async () => bytes.buffer};
  const result = await readSclFile(file);
  assert.equal(result.name, file.name); assert.equal(result.size, bytes.length);
  assert.deepEqual(Uint8Array.from(atob(result.contentBase64), char => char.charCodeAt(0)), bytes);
  await assert.rejects(() => readSclFile({...file, size: 2 * 1024 * 1024 + 1}), /2 MiB/);
  await assert.rejects(() => readSclFile({...file, arrayBuffer: async () => new ArrayBuffer(0)}), /非空/);
});

test('resource adoption is idempotent, retains original metadata, enforces limits and rejects stale form/response ownership', () => {
  const original = fixture(), source = text(original), state = createResourceState({text: source, revision});
  state.file = {contentBase64: resource().contentBase64}; state.inspection = {resource: {...resource(), fileName: 'renamed.scd'}, catalog: {}};
  assert.equal(writeResourceDraft({text: source, revision, state}), source);
  state.inspection.resource = resource('b'.repeat(64));
  const next = JSON.parse(writeResourceDraft({text: source, revision, state}));
  assert.equal(next.iec61850Resources.length, 2); assert.deepEqual(next.iec61850Resources[0], original.iec61850Resources[0]);
  assert.deepEqual(next.extension, original.extension);
  assert.match(resourceDraftConflict(state, source, 'next'), /已保留/);
  assert.throws(() => writeResourceDraft({text: source + ' ', revision, state}), /工程文本/);
  const token = {sessionId: state.sessionId, requestId: 1}, pending = {...state, busy: 'inspect', requestId: 1};
  assert.equal(acceptResourceResponse(null, token, {inspection: {}}), null);
  assert.equal(acceptResourceResponse({...pending, sessionId: 999}, token, {} ).sessionId, 999);
  assert.equal(acceptResourceResponse({...pending, requestId: 2}, token, {busy: null}).busy, 'inspect');
  assert.equal(acceptResourceResponse(pending, token, {busy: null}).busy, null);
  const full = {...original, iec61850Resources: ['a', 'c', 'd', 'e'].map(char => resource(char.repeat(64)))};
  const fullText = text(full); state.baselineText = fullText;
  assert.throws(() => writeResourceDraft({text: fullText, revision, state}), /4 个/);
  const large = {...original, iec61850Resources: [resource('a'.repeat(64), 'YWFh'.repeat(699050))]};
  const largeText = text(large); state.baselineText = largeText;
  state.inspection.resource = resource('b'.repeat(64), 'YWFh'.repeat(699050)); state.file = {contentBase64: state.inspection.resource.contentBase64};
  const two = JSON.parse(writeResourceDraft({text: largeText, revision, state}));
  const twoText = text(two); state.baselineText = twoText; state.inspection.resource = resource('c'.repeat(64)); state.file = {contentBase64: state.inspection.resource.contentBase64};
  assert.throws(() => writeResourceDraft({text: twoText, revision, state}), /合计/);
});

test('resource deletion requires explicit confirmation and checks disabled channel references', () => {
  const original = fixture(); original.iec61850Resources.push(resource('b'.repeat(64)));
  original.channels = [{...channel('iec61850-client', 'client'), enabled: false}];
  const source = text(original), referenced = createResourceState({text: source, revision, mode: 'delete', resource: original.iec61850Resources[0]});
  assert.throws(() => writeResourceDraft({text: source, revision, state: referenced}), /确认/);
  referenced.confirmed = true; assert.throws(() => writeResourceDraft({text: source, revision, state: referenced}), /全部引用/);
  const unused = createResourceState({text: source, revision, mode: 'delete', resource: original.iec61850Resources[1]}); unused.confirmed = true;
  const next = JSON.parse(writeResourceDraft({text: source, revision, state: unused}));
  assert.deepEqual(next.iec61850Resources, [original.iec61850Resources[0]]); assert.deepEqual(next.channels, original.channels);
});

test('catalog suggestions and browsing bound rendered data and apply IED/AP filtering without inventing references', () => {
  const catalog = {points: Array.from({length: 1000}, (_, index) => ({ied: index < 40 ? 'IED1' : 'IED2', accessPoint: 'AP1', domain: 'D', valueReference: `GGIO1$ST$Ind${index}$stVal`, valueType: 0})), truncated: true};
  const suggestions = catalogPointSuggestions(catalog, '', {ied: 'IED1', accessPoint: 'AP1'});
  assert.equal(suggestions.total, 40); assert.equal(suggestions.items.length, 20);
  const page = pageCatalog(catalog, 'points', 'IED1', 25); assert.equal(page.items.length, 15); assert.equal(page.total, 40);
  assert.equal(pageCatalog(catalog, 'points', '', 0).items.length, 25); assert.equal(pageCatalog(null, 'points').total, 0);
});
