import assert from 'node:assert/strict';
import {createScene, createElement} from '../features/screens/model.mjs';
import {subscribeScene} from '../features/screens/live.mjs';
import {subscribeAuthorityInvalidation} from '../shared/lifecycle/authority-events.mjs';
import {advanceMeasurementReadings} from '../features/screens/measurements.mjs';
import {createScreenClient} from '../features/screens/client.mjs';

const scene = createScene('project', 'screen', '接线图');
const e = createElement('value');
e.binding = {pointId:'point', nodeId:'node', property:'value', unit:'', decimals:0, states:[]};
scene.elements = [e];
class Socket {
  static all = [];
  handlers = {};
  constructor(url) {this.url = url; Socket.all.push(this);}
  addEventListener(name, handler) {this.handlers[name] = handler;}
  emit(name, value = {}) {this.handlers[name](value);}
  close() {this.closed = true; this.emit('close');}
}
const value = {schemaVersion:1, projectId:'project', nodeId:'node', instanceId:'instance', streamId:'stream', sessionEpoch:'1',
  configRevision:'revision', availability:'current', point:{pointId:'point', bindingId:'binding', channelId:'channel', sourceGeneration:'1',
    value:{kind:'float64', value:42}, quality:{validity:'good', freshness:'fresh', test:false, substituted:false, raw:null},
    sourceTime:null, receivedTime:{seconds:'1', nanos:0}}};
const rowVersion = '9007199254740993';
const frame = (points, seq = 1, extras = {}) => ({data: JSON.stringify({
  schemaVersion:1, messageType:seq === 1 ? 'ScreenSnapshot' : 'ScreenDelta', sequence:String(seq),
  projectId:'project', screenId:'screen', revisionId:'revision', rowVersion, deviceKey:'', points, ...extras,
})});
const item = state => ({nodeId:state.nodeId, pointId:state.point.pointId, availability:state.availability, state});
const missing = (nodeId, pointId = 'point') => ({nodeId, pointId, availability:'unavailable', state:null});
let latest, error;
const timers = {scheduled:new Map(), id:0, setTimeout(fn) {const id = ++this.id; this.scheduled.set(id, () => {this.scheduled.delete(id); fn();}); return id;},
  clearTimeout(id) {this.scheduled.delete(id);}};
const env = {WebSocket:Socket, baseUrl:'https://localhost/', timers};
const start = view => subscribeScene({scene:view, revisionId:'revision', rowVersion},
  data => {latest = advanceMeasurementReadings(latest || {}, data);}, reason => {error = reason;}, env);
const key = node => JSON.stringify([node, 'point']);
const two = {...scene, elements:[e, {...e, id:'second', binding:{...e.binding, nodeId:'other-node'}}]};
const stop = start(two);
assert.equal(Socket.all.length, 1);
const socket = Socket.all[0], url = new URL(socket.url);
assert.equal(url.pathname, '/api/v1/screens/subscribe');
assert.deepEqual(Object.fromEntries(url.searchParams), {projectId:'project', screenId:'screen', revisionId:'revision', rowVersion});
assert.deepEqual(latest, {});
const other = {...value, nodeId:'other-node'};
socket.emit('message', frame([item(other), item(value)]));
assert.equal(latest[key('node')].confirmed, true);
assert.equal(latest[key('other-node')].state.nodeId, 'other-node');
const firstPoint = latest[key('node')].state.point;
socket.emit('message', frame([missing('other-node')], 2));
assert.equal(latest[key('other-node')].confirmed, false);
socket.emit('message', frame([{...item(value), partition:{partitionId:'partition', planSha256:'b'.repeat(64), sessionEpoch:'1', incarnation:'2'}}], 3));
socket.emit('message', frame([], 4));
assert.equal(latest[key('node')].state.point, firstPoint);
assert.equal(latest[key('node')].trail.length, 1, 'partition metadata and heartbeats do not create samples');
const coverage = {schemaVersion:1, catalogSha256:'a'.repeat(64), pointAvailability:'current', streamTrusted:true,
  baselineSequence:'42', bindingId:'binding', channelId:'channel'};
const covered = {...item({...value, schemaVersion:2, coverage, point:{...value.point, value:{kind:'float64', value:43}}}),
  coverage, configRevision:'revision'};
socket.emit('message', frame([covered], 5));
assert.equal(latest[key('node')].trail.length, 2);
const bad = {...value, point:{...value.point, quality:{...value.point.quality, validity:'bad'}}};
socket.emit('message', frame([item(bad)], 6));
assert.equal(latest[key('node')].state.point.quality.validity, 'bad');
assert.deepEqual(latest[key('node')].trail, []);
socket.emit('message', frame([], 8));
assert.equal(socket.closed, true);
assert.deepEqual(latest, {});
socket.emit('message', frame([item(other), item(value)]));
assert.deepEqual(latest, {}, 'a retired connection cannot restore readings');
assert.equal(timers.scheduled.size, 1);
const retry = [...timers.scheduled.values()][0];
retry();
const replacement = Socket.all.at(-1);
replacement.emit('message', frame([item(other), item(value)]));
assert.equal(latest[key('node')].trail.length, 1);
replacement.emit('message', {data:JSON.stringify({schemaVersion:1, messageType:'ResyncRequired'})});
assert.deepEqual(latest, {});
stop(); retry();
assert.equal(Socket.all.length, 2);
assert.equal(timers.scheduled.size, 0);

let refreshes = 0;
const unsubscribe = subscribeAuthorityInvalidation(() => ++refreshes);
for (const reason of ['slowClient', 'responseLimit', 'authUnavailable']) {
  const end = start(scene), active = Socket.all.at(-1);
  active.emit('message', frame([item(value)]));
  active.emit('message', {data:JSON.stringify({schemaVersion:1, messageType:'ResyncRequired', reason})});
  assert.deepEqual(latest, {});
  assert.equal(timers.scheduled.size, 1);
  assert.equal(refreshes, reason === 'authUnavailable' ? 1 : 0);
  end();
}
const stopRetired = start(scene), retired = Socket.all.at(-1);
retired.close = () => {};
retired.emit('message', {data:JSON.stringify({schemaVersion:1, messageType:'ResyncRequired', reason:'slowClient'})});
retired.emit('message', frame([item(value)]));
assert.deepEqual(latest, {});
retired.emit('close', {code:1008});
assert.equal(error.status, 403);
assert.equal(refreshes, 2);
assert.equal(timers.scheduled.size, 0);
stopRetired();
unsubscribe();

for (const invalid of [
  frame([]), frame([item(other)]), frame([item(value), item(value)]),
  frame([item({...value, configRevision:'draft'})]), frame([{...covered, configRevision:'draft'}]),
  frame([{...covered, coverage:{...coverage, baselineSequence:'3'}}]),
  frame([item({...value, point:{...value.point, quality:{}}})]),
]) {
  const end = start(scene), active = Socket.all.at(-1);
  active.emit('message', invalid);
  assert.equal(active.closed, true);
  assert.deepEqual(latest, {});
  end();
}
const stopMismatch = start(scene);
Socket.all.at(-1).emit('message', frame([item(value)], 1, {rowVersion:'9007199254740992'}));
assert.equal(error.status, 409);
assert.deepEqual(latest, {});
stopMismatch();
const stopDenied = start(scene);
Socket.all.at(-1).emit('message', frame([item(value)]));
Socket.all.at(-1).emit('close', {code:1008});
assert.equal(error.status, 403);
assert.deepEqual(latest, {});
stopDenied();
const many = {...scene, elements:Array.from({length:257}, (_,n) => ({...e, id:`e${n}`, binding:{...e.binding, pointId:`p${n}`}}))};
const before = Socket.all.length;
start(many)();
assert.equal(Socket.all.length, before);
assert.match(error.message, /256/);
many.elements.pop();
const stopMany = start(many);
assert.equal(Socket.all.length, before + 1);
Socket.all.at(-1).emit('message', frame(many.elements.map(el => missing('node', el.binding.pointId))));
assert.equal(Object.keys(latest).length, 256);
stopMany();
const ambiguous = {...scene, elements:[{...e,id:'first',binding:{...e.binding,nodeId:'a:b',pointId:'c'}},
  {...e,id:'second',binding:{...e.binding,nodeId:'a',pointId:'b:c'}}]};
const stopAmbiguous = start(ambiguous);
Socket.all.at(-1).emit('message', frame([missing('a:b', 'c'), missing('a', 'b:c')]));
assert.equal(Object.keys(latest).length, 2, 'colon-containing IDs cannot collide');
stopAmbiguous();
const staticCount = Socket.all.length;
start({...scene, elements:[]})();
assert.equal(Socket.all.length, staticCount);
assert.equal(timers.scheduled.size, 0);
const detail = {schemaVersion:1, projectId:'project', revisionId:'revision', rowVersion, scene};
const client = createScreenClient({projectId:'project', revisionId:'draft', csrfToken:'token'}, async () => ({ok:true, json:async () => detail}));
assert.equal((await client.get('screen', true)).rowVersion, rowVersion);
await assert.rejects(client.get('screen', false), /范围或版本/);
console.log('screens live: authorization, revision, snapshots, deltas, trend, resync, cleanup, 256-point bounds OK');
