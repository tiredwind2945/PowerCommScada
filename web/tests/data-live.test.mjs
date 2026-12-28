import test from 'node:test';
import assert from 'node:assert/strict';
import {subscribePage} from '../features/data/live.mjs';
import {subscribeCalculatedValue} from '../features/calculations/live.mjs';
import {subscribeAuthorityInvalidation} from '../shared/lifecycle/authority-events.mjs';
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
function socketFirstRuntime(fetcher) {
  const runtime = setup(fetcher), jobs = new Map();
  let id = 0;
  runtime.environment.timers = {
    setTimeout(fn, ms) {jobs.set(++id, {fn, ms});return id;},
    clearTimeout(key) {jobs.delete(key);},
  };
  return {...runtime, delays: () => [...jobs.values()].map(job => job.ms), runNext() {
    const [key, job] = [...jobs][0];jobs.delete(key);job.fn();
  }};
}
test('socket-first point table confirms complete frames immediately and reconnects without an HTTP preview', () => {
  const runtime = socketFirstRuntime(assert.fail);
  let state, failure;
  const stop = subscribePage({...context, webSocketFirst:true}, next => state=next, error => failure=error, runtime.environment);
  assert.equal(runtime.sockets.length,1);assert.deepEqual(runtime.delays(),[6500]);
  assert.ok(Object.values(state).every(value=>!value.confirmed&&!value.state));
  const first=runtime.sockets[0], frame=states=>({data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states})});
  first.emit('message',frame(body));
  assert.ok(Object.values(state).every(value=>value.confirmed));assert.deepEqual(runtime.delays(),[]);
  const newer=structuredClone(body);
  newer.points[0].state.point.receivedTime.nanos=999;
  first.emit('message',frame(newer));
  assert.equal(Object.values(state)[0].state.point.receivedTime.nanos,999);
  first.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'ResyncRequired',reason:'slowClient'})});
  assert.ok(Object.values(state).every(value=>!value.confirmed&&!value.state));
  assert.deepEqual(runtime.delays(),[1000]);runtime.runNext();
  assert.equal(runtime.sockets.length,2);assert.deepEqual(runtime.delays(),[6500]);
  first.emit('message',frame(newer));
  assert.ok(Object.values(state).every(value=>!value.confirmed&&!value.state));
  runtime.sockets[1].emit('close',{code:1008});
  assert.equal(failure.status,403);assert.deepEqual(state,{});assert.deepEqual(runtime.delays(),[]);stop();
});
test('a complete business snapshot can replace recovery display on the same subscription', () => {
  const runtime = socketFirstRuntime(assert.fail);
  const history = [];
  const stop = subscribePage({...context, webSocketFirst:true}, state => history.push(Object.values(state)),
    assert.fail, runtime.environment);
  const send = (streamId, nextSequence) => {
    const states = structuredClone(body);
    for (const {state} of states.points) Object.assign(state, {streamId, nextSequence});
    runtime.sockets[0].emit('message', {data:JSON.stringify({schemaVersion:1, messageType:'PointStates', states})});
  };
  send('display', '12000');
  const before = history.length;
  send('business', '1');
  send('business', '2');
  assert.equal(runtime.sockets.length, 1);
  assert.equal(history.length, before + 2);
  for (const [index, batch] of history.slice(before).entries()) {
    assert.equal(batch.length, points.length);
    assert.ok(batch.every(({confirmed, state}) => confirmed && state.availability === 'current'
      && state.configRevision === context.activeRevisionId && state.streamId === 'business'
      && state.nextSequence === String(index + 1)));
  }
  stop();
});
test('socket-first deadline rechecks current access and never confirms the diagnostic HTTP response', async () => {
  let state, error, calls=0;
  const runtime=socketFirstRuntime(async()=>++calls===1
    ? {ok:true,status:200,json:async()=>body} : {ok:false,status:403,json:async()=>({})});
  const stop=subscribePage({...context,webSocketFirst:true},next=>state=next,reason=>error=reason,runtime.environment);
  runtime.runNext();await flush();
  assert.equal(runtime.sockets[0].closed,true);assert.equal(calls,1);
  assert.ok(Object.values(state).every(value=>!value.confirmed&&!value.state));
  assert.deepEqual(runtime.delays(),[1000]);runtime.runNext();
  assert.deepEqual(runtime.delays(),[6500]);runtime.runNext();await flush();
  assert.equal(calls,2);assert.equal(error.status,403);assert.deepEqual(state,{});assert.deepEqual(runtime.delays(),[]);stop();
});
test('socket-first frames still validate the requested scope before confirming a baseline',()=>{
  let state,error;
  const runtime=socketFirstRuntime(assert.fail);
  const stop=subscribePage({...context,webSocketFirst:true},next=>state=next,reason=>error=reason,runtime.environment);
  const invalid=structuredClone(body);
  invalid.points[1].pointId='outside-page';
  runtime.sockets[0].emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'PointStates',states:invalid})});
  assert.equal(error.status,502);assert.equal(runtime.sockets[0].closed,true);assert.deepEqual(runtime.delays(),[]);
  assert.ok(Object.values(state).every(value=>!value.confirmed&&!value.state));stop();
});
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
test('terminal notices clear both subscription types before the close callback and ignore late frames', async () => {
  for (const calculated of [false, true]) {
    const runtime = setup(async () => ({ok: true, status: 200, json: async () => body}));
    const params = calculated ? {...context, points: [{pointId:'c', sourceStatus:'calculated', canReadRealtime:true, sources:[]}]} : context;
    let state, error;
    const stop = subscribePage(params, next => state = next, reason => error = reason, runtime.environment);
    await flush();
    const connection = runtime.sockets[0];
    connection.close = () => { connection.closed = true; };
    const frame = {data: JSON.stringify({schemaVersion:1, messageType:calculated?'CalculatedPoints':'PointStates',
      states:calculated?{schemaVersion:1,projectId:'project',points:[{pointId:'c',point:null}]}:body})};
    connection.emit('message', frame);
    assert.ok(Object.values(state).every(item => item.confirmed));
    connection.emit('message', {data:JSON.stringify({schemaVersion:1,messageType:'ResyncRequired',reason:'slowClient'})});
    assert.equal(connection.closed, true);
    connection.emit('message', frame);
    assert.ok(Object.values(state).every(item => !item.confirmed && !item.state));
    connection.emit('close', {code:1008});
    assert.equal(error.status, 403);
    assert.equal(runtime.scheduled.length, 0);
    stop();
  }
});
const scope = {projectId:'project',pointId:'calculated',activeRevisionId:'revision'};
const point = {projectId:'project',pointId:'calculated',schemaVersion:1,configRevision:'revision',sourceKind:'calculated',
  availability:'current',dependencies:[],evidence:[],quality:{},calculatedAt:{seconds:'1',nanos:0}};
const calculationFrame = point => ({data:JSON.stringify({schemaVersion:1,messageType:'CalculatedPoint',point})});
test('single calculated value rechecks access after resync and ignores late data', async () => {
  const frame = calculationFrame(point);
  let value, reads=0;
  const runtime=setup(async () => {
    ++reads;
    return reads===1 ? {ok:true,status:200,json:async()=>point} : {ok:false,status:403,json:async()=>({})};
  });
  const stop=subscribeCalculatedValue(scope, next=>value=next, null, runtime.environment);
  const socket=runtime.sockets[0];
  socket.emit('message',frame);
  assert.deepEqual(value,point);
  socket.emit('message',{data:JSON.stringify({schemaVersion:1,messageType:'ResyncRequired',reason:'slowClient'})});
  socket.emit('message',frame);
  assert.equal(value,null);
  await runtime.scheduled.shift()();
  assert.equal(reads,1);
  assert.equal(value,null);
  assert.equal(runtime.sockets.length,2);
  runtime.sockets[1].emit('message',frame);
  assert.deepEqual(value,point);
  runtime.sockets[1].emit('close',{code:1006});
  assert.equal(value,null);
  await runtime.scheduled.shift()();
  assert.equal(reads,2);
  assert.equal(runtime.scheduled.length,0);
  assert.equal(runtime.sockets.length,2);
  stop();
});
test('single calculated values are pinned to the authorized project, point and revision on both recovery paths', async t => {
  let refreshes = 0;
  t.after(subscribeAuthorityInvalidation(() => ++refreshes));
  for (const patch of [{configRevision:'old'}, {configRevision:undefined}, {projectId:'other'}, {pointId:'other'}]) {
    for (const mismatch of ['HTTP', 'WebSocket']) {
      const other = {...point, ...patch};
      const runtime = setup(async () => ({ok:true, status:200, json:async () => mismatch==='HTTP' ? other : point}));
      const before = refreshes;
      let value;
      const stop = subscribeCalculatedValue(scope, next => value = next, null, runtime.environment);
      runtime.sockets[0].emit('message', calculationFrame(point));
      assert.deepEqual(value, point);
      runtime.sockets[0].emit('close', {code:1006});
      await runtime.scheduled.shift()();
      assert.equal(value, null);
      if (mismatch === 'WebSocket') {
        runtime.sockets[1].emit('message', calculationFrame(point));
        assert.deepEqual(value, point);
        runtime.sockets[1].emit('message', calculationFrame(other));
        assert.equal(runtime.sockets[1].closed, true);
      } else assert.equal(runtime.sockets.length, 1);
      runtime.sockets.at(-1).emit('message', calculationFrame(point));
      assert.equal(value, null);
      assert.equal(refreshes, before + 1);
      assert.equal(runtime.scheduled.length, 0);
      stop();
    }
  }
});
test('a missing revision cannot subscribe and a canceled recovery cannot invalidate a newer view', async t => {
  let refreshes = 0, resolve;
  t.after(subscribeAuthorityInvalidation(() => ++refreshes));
  const runtime = setup(() => new Promise(done => resolve=done));
  subscribeCalculatedValue({...scope, activeRevisionId:null}, next => assert.equal(next,null), null, runtime.environment);
  assert.equal(runtime.sockets.length, 0);
  const stop = subscribeCalculatedValue(scope, () => {}, null, runtime.environment);
  runtime.sockets[0].emit('close', {code:1006});
  const pending = runtime.scheduled.shift()();
  stop();
  resolve({ok:true, status:200, json:async () => ({...point, configRevision:'other'})});
  await pending;
  assert.equal(runtime.sockets.length, 1);
  assert.equal(refreshes, 0);
});
test('known delivery limits retry locally at most four times, with authorization loss taking precedence', async t => {
  let refreshes = 0;
  t.after(subscribeAuthorityInvalidation(() => ++refreshes));
  const calculated = {...context, points:[{pointId:'c', sourceStatus:'calculated', canReadRealtime:true, sources:[]}]};
  for (const params of [context, calculated, scope]) {
    for (const reason of ['slowClient', 'responseLimit', 'authUnavailable']) {
      const runtime = setup(async () => ({ok:true, status:200, json:async () => params===scope ? point : body}));
      const before = refreshes;
      const stop = params===scope ? subscribeCalculatedValue(scope, () => {}, null, runtime.environment)
        : subscribePage(params, () => {}, () => {}, runtime.environment);
      await flush();
      for (let i = 0; i < 5; ++i) {
        const connection = runtime.sockets[i];
        connection.close = () => {};
        connection.emit('message', {data:JSON.stringify({schemaVersion:1, messageType:'ResyncRequired', reason})});
        assert.equal(refreshes, before + (reason==='authUnavailable' ? 1 : 0));
        const revoked = reason === 'authUnavailable';
        connection.emit('close', {code:revoked ? 1008 : 1006});
        if (revoked) {
          assert.equal(refreshes, before + 2);
          break;
        }
        assert.equal(refreshes, before);
        if (i === 4) break;
        assert.equal(runtime.scheduled.length, 1);
        await runtime.scheduled.shift()();
        await flush();
      }
      assert.equal(runtime.scheduled.length, 0);
      stop();
    }
  }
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
