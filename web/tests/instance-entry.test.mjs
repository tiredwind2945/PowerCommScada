import test from 'node:test';
import assert from 'node:assert/strict';
import {createInstanceEntry} from '../app/instance-entry.mjs';

const response = (value, ok = true) => {const copy = structuredClone(value);return {ok,json:async () => copy};};
function fixture({lostReply = false, conflict = false, failStartup = false, wrongPassword = false} = {}) {
  const events = [];
  let state = {schemaVersion:'1',business:null,version:'0',phase:'unconfigured'}, running = false, authCount = 0;
  const entry = createInstanceEntry({token:'local-token',operationId:() => 'original-operation',
    request:async (path, options = {}) => {
      const method = options.method || 'GET', body = options.body && JSON.parse(options.body);
      events.push({path,method,body});
      if (path === '/api/v1/web/business') return response({state:'fixed',business:state.business,runtimeReady:running},running);
      if (path === '/api/v1/instance') return response(state);
      assert.equal(options.headers['X-Instance-Token'],'local-token');
      if (path === '/api/v1/instance/business') {
        assert.equal(state.version,'0');
        assert.deepEqual(Object.keys(body).sort(),['business','expectedVersion','operationId','schemaVersion']);
        state = {schemaVersion:'1',business:body.business,version:'1',phase:'selected',operationId:conflict?'someone-else':body.operationId};
        if (lostReply || conflict) throw Error('reply lost');
        return response(state);
      }
      assert.equal(path,'/api/v1/instance/start');
      assert.deepEqual(body,{schemaVersion:'1'});
      running = true; return response(state);
    }, pause:async () => {
      if (failStartup) state = {...state,phase:'failed',code:'LOCAL_MYSQL_UNAVAILABLE'};
      else running = true;
    }, authenticate:async (username, secret) => {
      events.push({authenticate:true});
      assert.equal(state.version,'1'); assert.equal(running,true);
      assert.equal(username,'admin'); assert.equal(secret,'test-password');
      if (wrongPassword && ++authCount === 1) throw Error('密码错误');
      return {user:{username}};
    }});
  return {entry, events, state:() => state};
}
const credentials = {username:'admin',secret:'test-password',business:'forward'};

test('opening the original login page reads only SQLite state',async () => {
  const {entry,events} = fixture();
  assert.equal((await entry.read()).business,null);
  assert.deepEqual(events.map(value => value.path),['/api/v1/instance']);
});
test('one login submission persists the business and waits for runtime before authenticating',async () => {
  const {entry,events} = fixture();
  await entry.login(credentials);
  assert.equal(events.at(-1).authenticate,true);
  assert.equal(events.filter(value => value.method === 'POST').length,1);
  assert.equal(JSON.stringify(events).includes(credentials.secret),false);
});
test('a lost selection reply is resolved from the original receipt without resubmitting',async () => {
  const {entry,events} = fixture({lostReply:true});
  await entry.login(credentials);
  assert.equal(events.filter(value => value.method === 'POST').length,1);
  assert.equal(events.at(-1).authenticate,true);
});
test('another selection operation cannot release authentication after a lost reply',async () => {
  const {entry,events} = fixture({conflict:true});
  await assert.rejects(entry.login(credentials),/reply lost/);
  assert.equal(events.some(value => value.authenticate),false);
});
test('missing MySQL after choosing a platform business stays on the login page without authenticating',async () => {
  const {entry,events,state} = fixture({failStartup:true});
  await assert.rejects(entry.login({...credentials,business:'auxiliary'}),/本机 MySQL 未运行/);
  assert.equal(state().business,'auxiliary');
  assert.equal(events.some(value => value.authenticate),false);
  assert.equal(events.filter(value => value.method === 'POST').length,1);
});
test('retry after startup failure only restarts the selected business',async () => {
  const {entry,events} = fixture({failStartup:true});
  await assert.rejects(entry.login({...credentials,business:'central'}));
  await entry.login({...credentials,business:'central'});
  assert.deepEqual(events.filter(value => value.method === 'POST').map(value => value.path),['/api/v1/instance/business','/api/v1/instance/start']);
  assert.equal(events.at(-1).authenticate,true);
});
test('a wrong-password retry uses the running service without the retired setup API',async () => {
  const {entry,events} = fixture({wrongPassword:true});
  await assert.rejects(entry.login(credentials),/密码错误/);
  const boundary = events.length;
  await entry.login(credentials);
  assert.deepEqual(events.slice(boundary).map(value => value.path || 'authenticate'),['/api/v1/web/business','authenticate']);
});
