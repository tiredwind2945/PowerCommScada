import test from 'node:test';
import assert from 'node:assert/strict';
import {subscribePage} from '../features/data/live.mjs';
const flush = () => new Promise(resolve => setImmediate(resolve));
function setup(fetcher) {
  const sockets = [], scheduled = [];
  class Socket {
    handlers = {};
    constructor(url) {this.url = url;sockets.push(this);}
    addEventListener(name, handler) {(this.handlers[name] ||= []).push(handler);}
    emit(name, event = {}) {for (const handler of this.handlers[name] || []) handler(event);}
    close() {this.closed = true;this.emit('close', {code: 1000});}
  }
  return {sockets, scheduled, environment: {fetch: fetcher, WebSocket: Socket, baseUrl: 'https://localhost/', timers: {setTimeout(fn) {scheduled.push(fn);return scheduled.length;}, clearTimeout() {}}}};
}
const points = Array.from({length: 3}, (_, n) => ({pointId: `p${n}`, sourceStatus: 'active', canReadRealtime: true, sources: [{nodeId: n === 2 ? 'other-node' : 'node', channelId: 'channel', bindingId: `b${n}`, enabled: true}]}));
const body = {schemaVersion: 1, projectId: 'project', points: points.map((point, n) => ({nodeId: point.sources[0].nodeId, pointId: point.pointId, availability: 'current', state: {schemaVersion: 1, projectId: 'project', nodeId: point.sources[0].nodeId, instanceId: 'instance', configRevision: 'revision', streamId: 'stream', sessionEpoch: '1', nextSequence: '2', availability: 'current', point: {pointId: point.pointId, bindingId: `b${n}`, channelId: 'channel', sourceGeneration: '1', value: {kind: 'float64', value: n}, quality: {validity: 'good', freshness: 'fresh', test: false, substituted: false, raw: null}, sourceTime: null, receivedTime: {seconds: '1', nanos: 0}}}}))};
const context = {projectId: 'project', activeRevisionId: 'revision', points};
test('one page spanning multiple nodes creates one socket and HTTP cache awaits live confirmation', async () => {
  let state, error;
  const runtime = setup(async () => ({ok: true, status: 200, json: async () => body}));
  const stop = subscribePage(context, next => state = next, reason => error = reason, runtime.environment);
  await flush();assert.equal(runtime.sockets.length, 1);assert.equal(Object.keys(state).length, 3);assert.equal(Object.values(state)[0].confirmed, false);
  const socket = runtime.sockets[0];assert.match(socket.url, /^wss:/);assert.equal(JSON.parse(new URL(socket.url).searchParams.get('points')).length, 3);
  socket.emit('message', {data: JSON.stringify({schemaVersion: 1, messageType: 'PointStates', states: body})});assert.equal(Object.values(state)[0].confirmed, true);assert.equal(error, undefined);
  stop();socket.emit('message', {data: JSON.stringify({schemaVersion: 1, messageType: 'PointStates', states: body})});assert.equal(socket.closed, true);
});
test('resync clears all values and canceled retry cannot reopen an old page', async () => {
  let state;
  const runtime = setup(async () => ({ok: true, status: 200, json: async () => body}));
  const stop = subscribePage(context, next => state = next, () => {}, runtime.environment);await flush();
  runtime.sockets[0].emit('message', {data: JSON.stringify({schemaVersion: 1, messageType: 'ResyncRequired', reason: 'slowClient'})});
  assert.ok(Object.values(state).every(item => !item.state && !item.confirmed));assert.equal(runtime.scheduled.length, 1);
  stop();runtime.scheduled[0]();await flush();assert.equal(runtime.sockets.length, 1);
});
test('an older observation on one node remains stale and does not restart the directory or lose other nodes', async () => {
  const mixed = structuredClone(body);
  mixed.points[0].state.configRevision = 'previous-revision';
  let state, errors = 0, calls = 0;
  const runtime = setup(async () => {calls++;return {ok:true,status:200,json:async()=>mixed};});
  const stop = subscribePage(context, next => state = next, () => errors++, runtime.environment);
  await flush();
  runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states:mixed})});
  assert.equal(Object.values(state)[0].state.availability,'stale');
  assert.equal(Object.values(state)[1].state.availability,'current');
  assert.equal(errors,0);assert.equal(calls,1);assert.equal(runtime.scheduled.length,0);
  stop();
});
test('permission revocation clears values and does not retry cached grants', async () => {
  let state, error;
  const runtime = setup(async () => ({ok: true, status: 200, json: async () => body}));
  subscribePage(context, next => state = next, reason => error = reason, runtime.environment);await flush();
  runtime.sockets[0].emit('close', {code: 1008});assert.equal(error.status, 403);assert.ok(Object.values(state).every(item => !item.state));assert.equal(runtime.scheduled.length, 0);
});
test('normal server close followed by current HTTP denial stops retrying and clears prior data', async () => {
  let state, error, calls = 0;
  const runtime = setup(async () => ++calls === 1
    ? {ok:true,status:200,json:async()=>body}
    : {ok:false,status:403,json:async()=>({code:'POINT_ACCESS_DENIED',message:'无权读取请求点集'})});
  const stop = subscribePage(context,next=>state=next,reason=>error=reason,runtime.environment);
  await flush();
  runtime.sockets[0].emit('close',{code:1000});
  assert.ok(Object.values(state).every(item=>!item.state));
  runtime.scheduled[0]();await flush();
  assert.equal(error.status,403);assert.equal(calls,2);assert.equal(runtime.sockets.length,1);
  stop();
});
test('stopped request cannot establish a socket and 33-point pages are rejected before fetching', async () => {
  let resolve, called = false;
  const runtime = setup(() => new Promise(done => resolve = done));
  const stop = subscribePage(context, () => {}, () => {}, runtime.environment);stop();resolve({ok: true, status: 200, json: async () => body});await flush();assert.equal(runtime.sockets.length, 0);
  let error;subscribePage({...context, points: Array.from({length: 33}, (_, n) => ({...points[0], pointId: `many${n}`}))}, () => {}, reason => error = reason, {...runtime.environment, fetch: () => {called = true;}});assert.equal(called, false);assert.match(error.message, /32/);
});
test('oversized responses fail explicitly without an endless retry loop', async () => {
  let error;
  const runtime = setup(async () => ({ok: false, status: 413, json: async () => ({code: 'REALTIME_RESPONSE_LIMIT', message: '缩小页大小'})}));
  subscribePage(context, () => {}, reason => error = reason, runtime.environment);await flush();assert.equal(error.status, 413);assert.equal(runtime.scheduled.length, 0);assert.equal(runtime.sockets.length, 0);
});
test('five consecutive synchronization failures stop retries until manual resynchronization', async () => {
  let error, calls = 0;
  const runtime = setup(async () => {calls++;return {ok: false, status: 503, json: async () => ({message: '认证服务暂不可用'})};});
  subscribePage(context, () => {}, reason => error = reason, runtime.environment);await flush();
  for (let index = 0; index < 4; index++) {runtime.scheduled[index]();await flush();}
  assert.equal(calls, 5);assert.equal(runtime.scheduled.length, 4);assert.match(error.message, /5 次.*重新同步/);assert.equal(runtime.sockets.length, 0);
});
test('one live confirmation resets the consecutive failure budget', async () => {
  let error;
  const runtime = setup(async () => ({ok: true, status: 200, json: async () => body}));
  const stop = subscribePage(context, () => {}, reason => error = reason, runtime.environment);await flush();
  for (let index = 0; index < 4; index++) {runtime.sockets[index].emit('close', {code: 1000});runtime.scheduled[index]();await flush();}
  runtime.sockets[4].emit('message', {data: JSON.stringify({schemaVersion: 1, messageType: 'PointStates', states: body})});
  runtime.sockets[4].emit('close', {code: 1000});assert.equal(runtime.scheduled.length, 5);assert.doesNotMatch(error.message, /5 次/);stop();
});
test('calculated subscriptions keep their explicit origin and null invalid value, then revoke the page', async () => {
  let state,error,calls=0;
  const runtime=setup(async()=>{calls++;throw new Error('A calculation has no acquisition endpoint');});
  const point={pointId:'calculated',sourceStatus:'calculated',canReadRealtime:true,sources:[],metadataRevisionId:'revision'};
  const stop=subscribePage({...context,points:[point]},next=>state=next,reason=>error=reason,runtime.environment);
  assert.equal(calls,0);assert.equal(runtime.sockets.length,1);assert.match(runtime.sockets[0].url,/calculations\/subscribe/);
  const result={schemaVersion:1,sourceKind:'calculated',projectId:'project',configRevision:'revision',pointId:'calculated',definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'int64',value:'9007199254740993'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,calculatedAt:{seconds:'1',nanos:0},dependencies:['input'],evidence:[],errorCode:''};
  runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoint',point:result})});
  const reading=Object.values(state)[0];assert.equal(reading.state.point.value.value,'9007199254740993');assert.equal(reading.state.sourceKind,'calculated');assert.equal(Object.hasOwn(reading.state,'nodeId'),false);
  result.sequence='2';result.value=null;result.availability='unavailable';result.errorCode='CALCULATION_INPUT_EXPIRED';result.quality.validity='bad';result.quality.freshness='unknown';
  runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoint',point:result})});assert.equal(Object.values(state)[0].state.point.value,null);
  runtime.sockets[0].emit('close',{code:1008});assert.equal(error.status,403);assert.ok(Object.values(state).every(item=>item.state===null));assert.equal(runtime.scheduled.length,0);stop();
});
