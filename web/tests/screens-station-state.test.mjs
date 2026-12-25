import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createElement, createScene, validateScene, collectBindings} from '../features/screens/model.mjs';
import {stationSymbols} from '../features/screens/station/catalog.mjs';
import {equipmentStatuses, equipmentBadges, stationContactState, updateStatusBinding, defaultStatusBinding,
  readingKey, sceneBindingDisplayRows} from '../features/screens/equipment-status.mjs';
import {serializeSelection, normalizeSelectionSnippet} from '../features/screens/editing.mjs';
import {subscribeScene} from '../features/screens/live.mjs';

const binding = (pointId = 'position', states = []) => ({pointId, nodeId: 'node', property: 'state', unit: '', decimals: 0, states});
const quality = {validity: 'good', freshness: 'fresh', test: false, substituted: false};
const live = (value = {kind: 'singlePoint', value: true}, fields = {}) => ({confirmed: true, state: {availability: 'current',
  point: {value, quality, sourceTime: {seconds: '1', nanos: 12}, receivedTime: {seconds: '2', nanos: 34}, ...fields}}});
const scene = element => ({...createScene('p', 's', '监视'), elements: [element]});

test('all 61 station kinds are valid, unbound and agree with the authoritative schema', async () => {
  const schema = JSON.parse(await readFile(new URL('../../contracts/screens/v1/scene.schema.json', import.meta.url)));
  const s = {...createScene('p', 's', '图库'), elements: stationSymbols.map(symbol => createElement(symbol.kind))};
  assert.deepEqual(validateScene(s), []); assert.deepEqual(collectBindings(s), []);
  for (const {kind} of stationSymbols) assert.ok(schema.properties.elements.items.properties.kind.enum.includes(kind), kind);
  const a = createElement('scSmokeDetector'), b = createElement('scSmokeDetector');
  a.fill = '#ff0000'; assert.notEqual(a.fill, b.fill);
});

test('native double-point intermediate and contradictory positions survive misleading mappings', () => {
  const e = {...createElement('scWithdrawableBreaker'), binding: binding('position', [
    {value: 'intermediate', label: '合闸', color: '#ff0000', meaning: 'closed'},
    {value: 'indeterminate', label: '合闸', color: '#ff0000', meaning: 'closed'}])};
  assert.equal(stationContactState(e, live({kind: 'doublePoint', value: 'intermediate'})), 'intermediate');
  assert.equal(stationContactState(e, live({kind: 'doublePoint', value: 'indeterminate'})), 'invalid');
  assert.equal(stationContactState(e, live({kind: 'doublePoint', value: 'on'})), 'closed');
  assert.equal(stationContactState(e, live({kind: 'singlePoint', value: false})), 'open');
});

test('enumeration codes are mapped explicitly; numeric and text readings cannot become contacts', () => {
  const e = {...createElement('scThreePositionSwitch'), binding: binding()};
  assert.equal(stationContactState(e, live({kind: 'enumeration', code: '1'})), 'unknown');
  e.binding.states = [{value: 'grounded', label: '已接地', color: '#0f766e', meaning: 'earthed'}];
  assert.equal(stationContactState(e, live({kind: 'enumeration', code: 'grounded'})), 'earthed');
  for (const value of [{kind: 'float64', value: 1}, {kind: 'int64', value: '1'}, {kind: 'text', value: 'grounded'}])
    assert.equal(stationContactState(e, live(value)), 'unknown');
  for (const patch of [{validity: 'bad'}, {validity: 'suspect'}, {freshness: 'stale'}, {test: true}, {substituted: true}])
    assert.equal(stationContactState(e, live({kind: 'enumeration', code: 'grounded'}, {quality: {...quality, ...patch}})), 'unknown');
});

test('independent statuses resolve only compatible meanings and retain separate quality and timestamps', () => {
  const racking = binding('racking', [{value: '2', label: '试验位置', color: '#1768e8', meaning: 'test'}]);
  const trip = defaultStatusBinding('trip', {pointId: 'trip'}, 'node');
  const e = {...createElement('scWithdrawableBreaker'), statusBindings: {racking, trip}};
  const readings = {[readingKey(racking)]: live({kind: 'enumeration', code: '2'}), [readingKey(trip)]: live()};
  const statuses = equipmentStatuses(e, readings);
  assert.equal(statuses.racking.meaning, 'test'); assert.equal(statuses.racking.text, '试验位置');
  assert.equal(statuses.trip.meaning, 'active'); assert.equal(statuses.trip.text, '跳闸');
  assert.deepEqual(statuses.trip.sourceTime, {seconds: '1', nanos: 12});
  readings[readingKey(trip)] = live(undefined, {quality: {...quality, validity: 'bad'}});
  assert.equal(equipmentStatuses(e, readings).trip.text, '未知');
  assert.equal(equipmentStatuses(e, readings).racking.text, '试验位置');
  e.statusBindings.racking.states[0].meaning = 'active';
  assert.equal(equipmentStatuses(e, readings).racking.status, 'unknown');
});

test('simultaneous stale, bad, test and substituted quality flags all appear without a primary binding', () => {
  const e = {...createElement('scWaterLeak'), statusBindings: {alarm: binding('alarm')}};
  const readings = {[readingKey(e.statusBindings.alarm)]: live(undefined, {quality: {...quality,
    validity: 'bad', freshness: 'stale', test: true, substituted: true}})};
  assert.deepEqual(equipmentBadges(e, null, readings).map(item => item.key), ['stale', 'bad', 'test', 'substituted']);
  assert.deepEqual(equipmentBadges(e, null, {[readingKey(e.statusBindings.alarm)]: live()}), []);
  assert.deepEqual(equipmentBadges(e, null, {}), [{key: 'unknown', text: '待同步', color: '#64748b'}]);
});

test('all bindings share deduplication and capacity, including status-only elements and runtime rows', () => {
  const e = {...createElement('scCamera'), statusBindings: {alarm: binding('alarm'), blocked: binding('alarm')}};
  assert.deepEqual(collectBindings(scene(e)), [{nodeId: 'node', pointId: 'alarm'}]);
  const rows = sceneBindingDisplayRows(scene(e), {[readingKey(binding('alarm'))]: live()});
  assert.equal(rows.length, 1); assert.equal(rows[0].element.id, e.id); assert.equal(rows[0].state.status, 'current');
  const contactRows = sceneBindingDisplayRows(scene({...e, kind: 'scWithdrawableBreaker'}), {[readingKey(binding('alarm'))]: live()});
  assert.equal(contactRows[0].state.text, 'true', 'a trip/alarm flag is not a contact position');
  const many = {...createScene('p', 's', '容量'), elements: Array.from({length: 256}, (_, index) => ({
    ...createElement('scCamera'), statusBindings: {alarm: binding(`point-${index}`)}}))};
  assert.deepEqual(validateScene(many), []);
  many.elements[0].binding = binding('overflow'); assert.ok(validateScene(many).some(error => error.includes('256')));
});

test('invalid roles, properties, meanings, scripts and real bindings in templates are rejected', () => {
  const e = createElement('scCamera');
  for (const statuses of [{unknown: binding()}, {trip: {...binding(), property: 'value'}},
    {trip: {...binding(), states: [{value: '1', label: '1', color: '#123456', meaning: 'script'}]}}, {trip: {...binding(), script: 'x'}}])
    assert.ok(validateScene(scene({...e, statusBindings: statuses})).length);
  const s = scene({...e, statusBindings: {trip: binding()}});
  const snippet = serializeSelection(s, [e.id]); assert.equal(snippet.elements[0].statusBindings, undefined);
  assert.throws(() => normalizeSelectionSnippet({...snippet, elements: [{...snippet.elements[0], statusBindings: {}}]}));
  const template = {schemaVersion: 1, id: 't', name: '模板', width: 200, height: 200, elements: s.elements, resources: []};
  assert.ok(validateScene({...s, componentTemplates: [template]}).some(error => error.includes('实际点位')));
  const cleared = updateStatusBinding(s, e.id, 'trip', null);
  assert.equal(cleared.elements[0].statusBindings, undefined); assert.deepEqual(collectBindings(cleared), []);
});

test('status-only points enter the real subscription orchestration and denied authorization clears them', () => {
  const e = {...createElement('scCamera'), statusBindings: {alarm: binding('alarm')}};
  let socket, denied, last;
  const stop = subscribeScene({scene: scene(e), revisionId: 'revision', rowVersion: '1'}, result => {last = result;}, error => {denied = error;}, {
    baseUrl: 'http://localhost/', WebSocket: class extends EventTarget {
      constructor(url) {super();this.url=new URL(url);socket=this;}
      close() {}
    },
  });
  assert.equal(socket.url.pathname, '/api/v1/screens/subscribe');
  assert.equal(socket.url.searchParams.has('points'), false);
  socket.dispatchEvent(new MessageEvent('message', {data: JSON.stringify({
    schemaVersion: 1, messageType: 'ScreenSnapshot', sequence: '1', deviceKey: '',
    projectId: scene(e).projectId, screenId: scene(e).screenId, revisionId: 'revision', rowVersion: '1',
    points: [{nodeId: 'node', pointId: 'alarm', availability: 'unavailable', state: null}],
  })}));
  assert.equal(last[readingKey(binding('alarm'))].confirmed, false);
  socket.dispatchEvent(Object.assign(new Event('close'),{code:1008}));
  assert.equal(denied.status, 403);
  assert.deepEqual(last, {}); stop();
});
