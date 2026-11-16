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
test('stopped request cannot establish a socket and pages over 100 are rejected before fetching', async () => {
  let resolve, called = false;
  const runtime = setup(() => new Promise(done => resolve = done));
  const stop = subscribePage(context, () => {}, () => {}, runtime.environment);stop();resolve({ok: true, status: 200, json: async () => body});await flush();assert.equal(runtime.sockets.length, 0);
  let error;subscribePage({...context, points: Array.from({length: 101}, (_, n) => ({...points[0], pointId: `many${n}`}))}, () => {}, reason => error = reason, {...runtime.environment, fetch: () => {called = true;}});assert.equal(called, false);assert.match(error.message, /100/);
});
test('100 point page retains all four groups, merges updates and clears every group on revocation', async () => {
  const many = Array.from({length:100}, (_, n) => ({...points[0],pointId:`p${n}`,sources:[{...points[0].sources[0],bindingId:`b${n}`}]}));
  const subset = refs => ({schemaVersion:1,projectId:'project',points:refs.map(ref => {
    const n=Number(ref.pointId.slice(1)), item=structuredClone(body.points[0]);
    item.pointId=ref.pointId;item.state.point.pointId=ref.pointId;item.state.point.bindingId=`b${n}`;item.state.point.value.value=n;return item;
  })});
  const runtime=setup(async url=>({ok:true,status:200,json:async()=>subset(JSON.parse(new URL(url,'https://localhost').searchParams.get('points')))}));
  let state,error;const stop=subscribePage({...context,points:many},next=>state=next,reason=>error=reason,runtime.environment);
  await flush();assert.equal(runtime.sockets.length,4);assert.equal(Object.keys(state).length,100);
  const sizes=runtime.sockets.map(socket=>JSON.parse(new URL(socket.url).searchParams.get('points')).length);assert.deepEqual(sizes,[32,32,32,4]);
  for(const socket of runtime.sockets){const refs=JSON.parse(new URL(socket.url).searchParams.get('points'));socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states:subset(refs)})});}
  assert.equal(Object.values(state).filter(item=>item.confirmed).length,100);
  runtime.sockets[2].emit('close',{code:1008});assert.equal(error.status,403);assert.deepEqual(state,{});assert.ok(runtime.sockets.filter((_,index)=>index!==2).every(socket=>socket.closed));stop();
});
test('100 calculated points share one socket and reconnect without stale values', () => {
  const calculated=Array.from({length:100},(_,n)=>({pointId:`c${n}`,sourceStatus:'calculated',canReadRealtime:true,sources:[]}));
  const runtime=setup(()=>{throw new Error('unexpected request');});let state,error;
  const stop=subscribePage({...context,points:calculated},next=>state=next,reason=>error=reason,runtime.environment);
  assert.equal(runtime.sockets.length,1);assert.equal(JSON.parse(new URL(runtime.sockets[0].url).searchParams.get('pointIds')).length,100);
  const value=pointId=>({schemaVersion:1,sourceKind:'calculated',projectId:'project',configRevision:'revision',pointId,definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'float64',value:5},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,calculatedAt:{seconds:'1',nanos:0},errorCode:''});
  const states={schemaVersion:1,projectId:'project',points:calculated.map(({pointId})=>({pointId,point:pointId==='c99'?null:value(pointId)}))};
  runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states})});
  assert.equal(Object.keys(state).length,100);assert.equal(Object.values(state).filter(item=>item.state).length,99);
  runtime.sockets[0].emit('close',{code:1006});assert.ok(Object.values(state).every(item=>!item.confirmed&&!item.state));assert.match(error.message,/重新连接/);
  runtime.scheduled[0]();assert.equal(runtime.sockets.length,2);runtime.sockets[1].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states})});
  assert.equal(Object.values(state).filter(item=>item.state).length,99);runtime.sockets[1].emit('close',{code:1008});assert.equal(error.status,403);assert.deepEqual(state,{});stop();
});
test('mixed 100-point page combines two acquisition groups and one calculated group', async () => {
  const ordinary=Array.from({length:50},(_,n)=>({...points[0],pointId:`a${n}`}));
  const calculated=Array.from({length:50},(_,n)=>({pointId:`c${n}`,sourceStatus:'calculated',canReadRealtime:true,sources:[]}));
  const runtime=setup(async url=>({ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'project',points:JSON.parse(new URL(url,'https://localhost').searchParams.get('points')).map(ref=>({...ref,availability:'unavailable',state:null}))})}));
  let state;const stop=subscribePage({...context,points:[...ordinary,...calculated]},next=>state=next,()=>{},runtime.environment);await flush();
  assert.equal(runtime.sockets.length,3);assert.equal(runtime.sockets.filter(socket=>socket.url.includes('/calculations/points/subscribe')).length,1);
  const socket=runtime.sockets.find(socket=>socket.url.includes('/calculations/points/subscribe'));
  socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states:{schemaVersion:1,projectId:'project',points:calculated.map(({pointId})=>({pointId,point:null}))}})});
  assert.equal(Object.keys(state).length,100);assert.equal(Object.values(state).filter(value=>value.confirmed).length,50);stop();
});
test('calculated point-set rejects duplicate, missing, and mismatched revisions without displaying partial data', () => {
  const calculated=Array.from({length:2},(_,n)=>({pointId:`c${n}`,sourceStatus:'calculated',canReadRealtime:true,sources:[]}));
  const summary=pointId=>({schemaVersion:1,sourceKind:'calculated',projectId:'project',configRevision:'revision',pointId,definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'float64',value:5},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,calculatedAt:{seconds:'1',nanos:0},errorCode:''});
  for(const entries of [[{pointId:'c0',point:summary('c0')},{pointId:'c0',point:summary('c0')}],[{pointId:'c0',point:summary('c0')}],[{pointId:'c0',point:summary('c0')},{pointId:'c1',point:{...summary('c1'),configRevision:'old'}}]]){
    const runtime=setup(()=>{throw new Error('unexpected request');});let state,error;
    subscribePage({...context,points:calculated},next=>state=next,reason=>error=reason,runtime.environment);
    runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states:{schemaVersion:1,projectId:'project',points:entries}})});
    assert.ok(error);assert.ok(Object.values(state).every(item=>!item.state&&!item.confirmed));assert.ok(runtime.sockets[0].closed);
  }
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
  assert.equal(calls, 5);assert.equal(runtime.scheduled.length, 4);assert.match(error.message, /5 次.*刷新/);assert.equal(runtime.sockets.length, 0);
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
  assert.equal(calls,0);assert.equal(runtime.sockets.length,1);assert.match(runtime.sockets[0].url,/calculations\/points\/subscribe/);
  const result={schemaVersion:1,sourceKind:'calculated',projectId:'project',configRevision:'revision',pointId:'calculated',definitionSha256:'a'.repeat(64),executionId:'execution',sequence:'1',availability:'current',value:{kind:'int64',value:'9007199254740993'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,calculatedAt:{seconds:'1',nanos:0},dependencies:['input'],evidence:[],errorCode:''};
  const send=()=>{const {dependencies,evidence,...summary}=result;runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoints',states:{schemaVersion:1,projectId:'project',points:[{pointId:'calculated',point:summary}]}})});};
  send();
  const reading=Object.values(state)[0];assert.equal(reading.state.point.value.value,'9007199254740993');assert.equal(reading.state.sourceKind,'calculated');assert.equal(Object.hasOwn(reading.state,'nodeId'),false);
  result.sequence='2';result.value=null;result.availability='unavailable';result.errorCode='CALCULATION_INPUT_EXPIRED';result.quality.validity='bad';result.quality.freshness='unknown';
  send();assert.equal(Object.values(state)[0].state.point.value,null);
  runtime.sockets[0].emit('close',{code:1008});assert.equal(error.status,403);assert.deepEqual(state,{});assert.equal(runtime.scheduled.length,0);stop();
});
