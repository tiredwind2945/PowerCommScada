import test from 'node:test';
import assert from 'node:assert/strict';
import {createContextRevalidator, createHostClient, createRequestScope, validateContext, validateHost, validateSession} from '../app/host-client.mjs';
import {createNativeRouter, resolveRoute} from '../app/router.mjs';
import {sameOriginApiPath} from '../features/common/same-origin.mjs';

const forward = {hostKind: 'forwardLocal', webContractVersion: '1', authKind: 'bearerToken', workspacePaths: ['/'], documentRoutes: ['/', '/login', '/workspaces', '/configuration'], modules: ['acquisition', 'configuration']};
const scada = {hostKind: 'scada', webContractVersion: '1', authKind: 'sessionCookie', workspacePaths: ['/ops', '/engineering', '/diagnostics'], documentRoutes: ['/', '/login', '/workspaces', '/password', '/ops', '/engineering', '/diagnostics'], modules: ['acquisition', 'monitoring']};
const context = {schemaVersion: '1', hostKind: 'forwardLocal', configAuthority: 'localForward', workspaces: [{id: 'forward', name: '采集转发', entryPath: '/'}], modules: ['acquisition', 'configuration', 'unregistered']};
const session = {schemaVersion: '1', user: {userId: 'actor', username: 'engineer'}, csrfToken: 'csrf-memory', authzVersion: '4'};
const json = (payload, status = 200) => new Response(JSON.stringify(payload), {status});

test('host discovery compares the compiled registry before authenticated requests', async () => {
  const requests = [], client = createHostClient(forward, {transport: async (url, options) => {requests.push({url, options}); return json({schemaVersion: '1', webContractVersion: '1', hostKind: 'scada', authKind: 'sessionCookie'});}});
  await assert.rejects(client.discover(), {code: 'incompatible_web_host'});
  assert.equal(requests.length, 1); assert.equal(requests[0].url, '/api/v1/web/host');
  assert.equal(requests[0].options.headers.Authorization, undefined);
  for (const change of [{webContractVersion: '2'}, {schemaVersion: 1}, {authKind: 'sessionCookie'}]) {
    assert.throws(() => validateHost({schemaVersion: '1', webContractVersion: '1', hostKind: 'forwardLocal', authKind: 'bearerToken', ...change}, forward), {code: 'incompatible_web_host'});
  }
});

test('Forward context uses only same-origin bearer and filters unknown module hints', async () => {
  let observed;
  const client = createHostClient(forward, {transport: async (url, options) => {observed = {url, options}; return json(context);}});
  const result = await client.context({token: 'only-memory-token'});
  assert.equal(observed.url, '/api/v1/web/context');
  assert.equal(observed.options.headers.Authorization, 'Bearer only-memory-token');
  assert.equal(observed.options.credentials, 'omit');
  assert.equal(observed.options.cache, 'no-store');
  assert.deepEqual(result.modules, ['acquisition', 'configuration']);
  assert.equal(result.user, undefined); assert.equal(result.authzVersion, undefined);
});

test('context rejects a second configuration authority, mismatched entry IDs, and duplicate workspaces', () => {
  assert.throws(() => validateContext({...context, configAuthority: 'scadaProject'}, forward), {code: 'invalid_web_context'});
  for (const workspaces of [[{id: 'engineering', name: '坏入口', entryPath: '/ops'}], [{id: 'ops', name: '监控', entryPath: '/ops'}, {id: 'ops', name: '重复', entryPath: '/ops'}]]) {
    assert.throws(() => validateContext({...context, hostKind: 'scada', configAuthority: 'scadaProject', workspaces}, scada), {code: 'invalid_web_context'});
  }
});

test('only explicit scoped SCADA loopback simulation hints are accepted', () => {
  const base={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',workspaces:[{id:'engineering',name:'工程配置',entryPath:'/engineering'}],modules:['acquisition']};
  const sim={projectId:'project-1',nodeId:'node-1',remoteAddress:'127.0.0.1',remotePort:9300};
  assert.deepEqual(validateContext({...base,patrolUdpSimulation:sim},scada).patrolUdpSimulation,sim);
  assert.equal(validateContext({...base,patrolUdpSimulation:{...sim,simulatedInputDeclared:true}},scada).patrolUdpSimulation.simulatedInputDeclared,true);
  assert.equal(validateContext({...base,patrolUdpSimulation:{...sim,simulatedInputDeclared:false}},scada).patrolUdpSimulation.simulatedInputDeclared,false);
  for (const invalid of [{...sim,remoteAddress:'192.0.2.1'}, {...sim,remotePort:65536}, {...sim,nodeId:'../x'}, {...sim,other:true}, {...sim,simulatedInputDeclared:'true'}])
    assert.throws(()=>validateContext({...base,patrolUdpSimulation:invalid},scada),{code:'invalid_web_context'});
  assert.throws(()=>validateContext({...context,patrolUdpSimulation:sim},forward),{code:'invalid_web_context'});
});

test('SCADA login, password and logout preserve identity request contracts', async () => {
  const requests = [], client = createHostClient(scada, {transport: async (url, options) => {requests.push({url, options}); return json(session);}});
  assert.deepEqual(await client.login('engineer', 'temporary-password'), session);
  await client.password(session, 'old-password', 'new-longer-password'); await client.logout(session);
  assert.deepEqual(JSON.parse(requests[0].options.body), {schemaVersion: '1', username: 'engineer', password: 'temporary-password'});
  assert.deepEqual(JSON.parse(requests[1].options.body), {schemaVersion: '1', currentPassword: 'old-password', newPassword: 'new-longer-password'});
  assert.equal(requests[1].options.headers['X-CSRF-Token'], 'csrf-memory');
  assert.equal(requests[2].options.headers['X-CSRF-Token'], 'csrf-memory');
  assert.ok(requests.every(item => item.options.credentials === 'same-origin' && item.options.headers.Authorization === undefined));
  assert.throws(() => validateSession({...session, csrfToken: undefined}), {code: 'invalid_session'});
});

test('session generation aborts pending requests and refuses a late transport reply', async () => {
  const scope = createRequestScope(); let finish, signal;
  const client = createHostClient(forward, {scope, transport: async (_url, options) => {signal = options.signal; return new Promise(resolve => {finish = resolve;});}});
  const pending = client.context({token: 'old'}); scope.advance();
  assert.equal(signal.aborted, true); finish(json(context));
  await assert.rejects(pending, {name: 'AbortError'});
});

test('multi-workspace deep links/history cannot choose the workspace for a new session', () => {
  const ctx = {workspaces: [{id: 'ops', entryPath: '/ops'}, {id: 'engineering', entryPath: '/engineering'}]};
  const input = {registry: scada, session, context: ctx, selectedWorkspaceId: null, path: '/engineering'};
  assert.deepEqual(resolveRoute(input), {page: 'workspaces', path: '/workspaces'});
  assert.deepEqual(resolveRoute({...input, selectedWorkspaceId: 'engineering'}), {page: 'workspace', path: '/engineering', workspace: 'engineering'});
  assert.deepEqual(resolveRoute({...input, selectedWorkspaceId: 'ops'}), {page: 'workspaces', path: '/workspaces'});
  assert.deepEqual(resolveRoute({...input, session: {...session, user: {...session.user, passwordChangeRequired: true}}}), {page: 'workspaces', path: '/workspaces'});
});

test('workspace count and current session selection remain the authority for navigation', () => {
  const all = [{id:'ops',entryPath:'/ops'}, {id:'engineering',entryPath:'/engineering'}, {id:'diagnostics',entryPath:'/diagnostics'}];
  for (const path of ['/ops', '/engineering', '/diagnostics', '/workspaces']) {
    assert.deepEqual(resolveRoute({registry:scada, session, context:{workspaces:[]}, selectedWorkspaceId:'ops', path}), {page:'workspaces',path:'/workspaces'});
    assert.deepEqual(resolveRoute({registry:scada, session, context:{workspaces:[all[1]]}, selectedWorkspaceId:null, path}), {page:'workspace',workspace:'engineering',path:'/engineering'});
    for (const selectedWorkspaceId of [null, 'ops', 'engineering', 'diagnostics']) {
      const actual=resolveRoute({registry:scada,session,context:{workspaces:all},selectedWorkspaceId,path});
      const target=all.find(item=>item.entryPath===path);
      if (target && target.id===selectedWorkspaceId) assert.deepEqual(actual,{page:'workspace',workspace:target.id,path});
      else assert.deepEqual(actual,{page:'workspaces',path:'/workspaces'});
    }
  }
  const local={workspaces:[{id:'forward',entryPath:'/'}]};
  assert.deepEqual(resolveRoute({registry:forward,session,context:local,selectedWorkspaceId:null,path:'/configuration'}),{page:'workspace',workspace:'forward',path:'/configuration'});
});

test('native router guards browser history as well as UI links and removes its listener', () => {
  let pop, removed = false; const changes = [], visits = [];
  const browser = {location: {pathname: '/engineering'}, history: {pushState(_state, _title, path) {visits.push(['push', path]); browser.location.pathname = path;}, replaceState(_state, _title, path) {visits.push(['replace', path]); browser.location.pathname = path;}},
    addEventListener(name, listener) {assert.equal(name, 'popstate'); pop = listener;}, removeEventListener(_name, listener) {removed = listener === pop;}};
  const router = createNativeRouter({browser, canNavigate: path => path !== '/ops', onChange: path => changes.push(path)});
  assert.equal(router.navigate('//outside'), false); assert.equal(router.navigate('/ops'), false);
  browser.location.pathname = '/ops'; pop(); assert.equal(browser.location.pathname, '/engineering'); assert.deepEqual(changes, []);
  assert.equal(router.navigate('/workspaces'), true); assert.deepEqual(changes, ['/workspaces']);
  router.close(); assert.equal(removed, true);
});

test('shared transport paths cannot select a remote origin or traverse API directories', () => {
  for (const path of ['https://node.example/api/v1/system', '//node.example/api/v1/system', '/api/../admin', '/api/%2e%2e/admin', '/api/v1\\remote', '/api/v1/system#token', '/ops']) assert.throws(() => sameOriginApiPath(path), TypeError);
  assert.equal(sameOriginApiPath('/api/v1/web/context?projectId=authorized%2Fvalue'), '/api/v1/web/context?projectId=authorized%2Fvalue');
});

test('context revalidation coalesces requests and reports actual authorization/workspace changes', async () => {
  const scope = createRequestScope(); let currentSession = session, currentContext = {...context, authzVersion: '1'}, complete, calls = 0;
  const changes = [], checker = createContextRevalidator({scope, client: {context: () => {calls += 1; return new Promise(resolve => {complete = resolve;});}},
    getSession: () => currentSession, getContext: () => currentContext,
    onChange: next => {changes.push(next); currentContext = next;}, onUnauthorized: () => {currentSession = null;}});
  const first = checker.refresh(), second = checker.refresh(); assert.equal(first, second); assert.equal(calls, 1);
  complete(currentContext); await first; assert.deepEqual(changes, []);
  const changed = checker.refresh(); complete({...currentContext, authzVersion: '2', workspaces: []}); await changed;
  assert.equal(changes.length, 1); assert.deepEqual(changes[0].workspaces, []); assert.equal(changes[0].authzVersion, '2'); checker.close();
});

test('logout/closure rejects late context refresh and 401 clears the current session', async () => {
  const scope = createRequestScope(); let currentSession = session, complete, expired = 0, changed = 0;
  const checker = createContextRevalidator({scope, client: {context: () => new Promise(resolve => {complete = resolve;})}, getSession: () => currentSession, getContext: () => context, onChange: () => {changed += 1;}, onUnauthorized: () => {expired += 1;}});
  const old = checker.refresh(); currentSession = null; scope.advance(); complete({...context, modules: []}); await old; assert.equal(changed, 0); checker.close();
  currentSession = session;
  const denied = createContextRevalidator({scope, client: {context: async () => {throw Object.assign(new Error('expired'), {status: 401});}}, getSession: () => currentSession, getContext: () => context, onChange: () => {changed += 1;}, onUnauthorized: () => {expired += 1; currentSession = null;}});
  await denied.refresh(); assert.equal(expired, 1); assert.equal(currentSession, null); assert.equal(changed, 0); denied.close();
});

test('optional project context keeps the authorized project identifier encoded', async () => {
  let url; const client = createHostClient(scada, {transport: async path => {url = path; return json({...context, hostKind:'scada', configAuthority:'scadaProject', workspaces: []});}});
  await client.context(session, '工程/1'); assert.equal(url, '/api/v1/web/context?projectId=%E5%B7%A5%E7%A8%8B%2F1');
});

test('deployment business selection is validated, read anonymously, and cannot invent a writable setting', async () => {
  const {validateBusinessSetting} = await import('../app/host-client.mjs');
  const fixed={schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false};
  assert.equal(validateBusinessSetting(fixed).business,'auxiliary');
  for (const candidate of [{...fixed,business:'unknown'},{...fixed,writable:true},{...fixed,state:'unconfigured'},{...fixed,schemaVersion:1}]) assert.throws(()=>validateBusinessSetting(candidate),{code:'invalid_business_setting'});
  let observed;
  const client=createHostClient(scada,{transport:async(url,options)=>{observed={url,options};return json(fixed);}});
  assert.equal((await client.businessSetting()).business,'auxiliary');
  assert.equal(observed.url,'/api/v1/web/business');assert.equal(observed.options.headers.Authorization,undefined);
  const old=createHostClient(scada,{transport:async()=>json({message:'not found'},404)});
  assert.equal((await old.businessSetting()).state,'unconfigured');
  const failed=createHostClient(scada,{transport:async()=>json({message:'unavailable'},503)});
  await assert.rejects(failed.businessSetting(),{status:503});
  let called=false;const local=createHostClient(forward,{transport:async()=>{called=true;throw Error('unexpected');}});
  assert.equal((await local.businessSetting()).business,'forward');assert.equal(called,false);
});

test('authority recovery returns success only for a current verified context', async () => {
  const scope=createRequestScope();let failure=false,complete;
  const checker=createContextRevalidator({scope,getSession:()=>session,getContext:()=>context,
    client:{context:()=>failure?Promise.reject(Error('offline')):new Promise(resolve=>{complete=resolve;})},onError:()=>{}});
  let pending=checker.refresh();complete(context);assert.equal(await pending,true);
  failure=true;assert.notEqual(await checker.refresh(),true);
  failure=false;pending=checker.refresh();scope.advance();complete(context);assert.notEqual(await pending,true);
  checker.close();
});

test('first business selection submits once and resolves an uncertain reply by original operation',async()=>{
  const calls=[],fixed={schemaVersion:'1',state:'fixed',business:'forward',writable:false,version:'1'};
  const client=createHostClient(scada,{transport:async(url,options)=>{
    calls.push({url,options});
    if(options.method==='POST')throw Error('response lost');
    return json({...fixed,operationId:'op-first'});
  }});
  assert.equal((await client.initializeBusiness(session,'forward','op-first')).business,'forward');
  assert.equal(calls.length,2);assert.equal(calls[0].options.method,'POST');
  assert.deepEqual(JSON.parse(calls[0].options.body),{schemaVersion:'1',business:'forward',expectedVersion:'0',operationId:'op-first'});
  assert.equal(calls[1].url,'/api/v1/web/business/operation?operationId=op-first');
  assert.equal(calls[1].options.method,'GET');
});
test('concurrent first selections adopt the authoritative fixed setting without another mutation',async()=>{
  const calls=[];
  const client=createHostClient(scada,{transport:async(url,options)=>{calls.push(options.method);return options.method==='POST'?json({code:'WEB_BUSINESS_FIXED'},409):json({schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false});}});
  assert.equal((await client.initializeBusiness(session,'forward','op-later')).business,'auxiliary');
  assert.deepEqual(calls,['POST','GET']);
});

test('committed business waits through runtime replacement without repeating the mutation',async()=>{
  const calls=[],fixed={schemaVersion:'1',state:'fixed',business:'forward',writable:false,version:'1'};
  let reads=0;
  const client=createHostClient(scada,{runtimeRetryMs:0,transport:async(url,options)=>{
    calls.push({url,method:options.method});
    if(options.method==='POST')return json({...fixed,runtimeReady:false});
    if(++reads===1)throw Error('runtime replacing transport');
    return json({...fixed,runtimeReady:reads>=3});
  }});
  assert.equal((await client.initializeBusiness(session,'forward','op-committed')).runtimeReady,true);
  assert.equal(calls.filter(c=>c.method==='POST').length,1);
  assert.equal(reads,3);assert.ok(calls.slice(1).every(c=>c.url==='/api/v1/web/business'));
});

test('runtime readiness polling is cancelled when its session context changes',async()=>{
  const scope=createRequestScope();let observed;
  const pendingRead=new Promise(resolve=>{observed=resolve;});
  const client=createHostClient(scada,{scope,runtimeRetryMs:0,transport:async()=>{
    observed();return json({schemaVersion:'1',state:'fixed',business:'forward',writable:false,runtimeReady:false});
  }});
  const pending=client.businessSetting();await pendingRead;scope.advance();
  await assert.rejects(pending,{name:'AbortError'});
});

test('runtime selection mismatch fails without another mutation or operation lookup',async()=>{
  const calls=[];
  const client=createHostClient(scada,{runtimeRetryMs:0,transport:async(url,options)=>{
    calls.push({url,method:options.method});
    return json({schemaVersion:'1',state:'fixed',business:options.method==='POST'?'forward':'central',writable:false,runtimeReady:false});
  }});
  await assert.rejects(client.initializeBusiness(session,'forward','op-mismatch'),{code:'business_runtime_mismatch'});
  assert.deepEqual(calls.map(c=>c.method),['POST','GET']);
});

test('business reselection binds the displayed version and recovers only its original receipt',async()=>{
  const calls=[],fixed={schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false,reselectable:true,version:'2',operationId:'op-change',operationBusiness:'auxiliary',operationVersion:'2',runtimeReady:true};
  const client=createHostClient(scada,{transport:async(url,options)=>{
    calls.push({url,options});if(options.method==='POST')throw Error('response lost');return json(fixed);
  }});
  assert.equal((await client.reselectBusiness(session,'auxiliary','1','op-change')).business,'auxiliary');
  assert.equal(calls.length,2);assert.equal(calls[0].url,'/api/v1/web/business/reselect');
  assert.deepEqual(JSON.parse(calls[0].options.body),{schemaVersion:'1',business:'auxiliary',expectedVersion:'1',operationId:'op-change'});
  assert.equal(calls[1].url,'/api/v1/web/business/operation?operationId=op-change');
});
test('business reselection rejects configured, forbidden and stale requests without another mutation',async()=>{
  for(const status of [401,403,409]){
    const calls=[];const client=createHostClient(scada,{transport:async(url,options)=>{calls.push({url,options});return json({message:'refused'},status);}});
    await assert.rejects(client.reselectBusiness(session,'central','1','op-change'),{status});assert.equal(calls.length,1);
  }
});
test('business reselection cannot mistake an old or superseded operation for success',async()=>{
  const fixed={schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false,reselectable:true,version:'2',operationId:'op-change',operationBusiness:'auxiliary',operationVersion:'2',runtimeReady:true};
  for(const wrong of [{...fixed,operationId:'other'},{...fixed,operationBusiness:'central'},{...fixed,operationVersion:'3'},{...fixed,version:'4'},{...fixed,business:'central'}]){
    const client=createHostClient(scada,{transport:async()=>json(wrong)});
    await assert.rejects(client.reselectBusiness(session,'auxiliary','1','op-change'),{code:'business_runtime_mismatch'});
  }
  const client=createHostClient(scada,{transport:async()=>{throw Error('must not request');}});
  for(const version of ['0','01','-1','18446744073709551615','18446744073709551616',undefined])
    await assert.rejects(client.reselectBusiness(session,'auxiliary',version,'op-change'),{code:'invalid_business_setting'});
});
test('reselection waits for the same committed version through a backend rebuild',async()=>{
  const fixed={schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false,reselectable:true,version:'2',operationId:'op-change',operationBusiness:'auxiliary',operationVersion:'2'};
  let reads=0,posts=0;
  const client=createHostClient(scada,{runtimeRetryMs:0,transport:async(url,options)=>{
    if(options.method==='POST'){posts++;return json({...fixed,runtimeReady:false});}
    if(++reads===1)throw Error('rebuilding');return json({...fixed,runtimeReady:true});
  }});
  assert.equal((await client.reselectBusiness(session,'auxiliary','1','op-change')).runtimeReady,true);
  assert.equal(posts,1);assert.equal(reads,2);
});

test('SQLite reselection recovers a lost reply from the exact public receipt after old session expires', async () => {
  const calls=[], setting={schemaVersion:'1',state:'fixed',business:'central',writable:false,reselectable:true,version:'4',runtimeReady:true,
    instanceManaged:true,operationId:'switch-4',operationBusiness:'central',operationVersion:'4',operationStatus:'completed'};
  const client=createHostClient(scada,{runtimeRetryMs:1,transport:async(url,options)=>{
    calls.push([url,options.method]);
    if(options.method==='POST')throw Error('connection closed');
    if(url.includes('/operation?'))return json({code:'AUTH_SESSION_INVALID'},401);
    return json(setting);
  }});
  assert.equal((await client.reselectBusiness(session,'central','3','switch-4')).version,'4');
  assert.equal(calls.filter(x=>x[1]==='POST').length,1);
  assert.equal(calls.length,3);
});

test('SQLite reselection refuses another public receipt and reports automatic rollback', async () => {
  for (const change of [{operationId:'another'}, {business:'forward',version:'5',operationStatus:'failed'}]) {
    let mutations=0;
    const setting={schemaVersion:'1',state:'fixed',business:'central',writable:false,reselectable:true,version:'4',runtimeReady:true,
      instanceManaged:true,operationId:'switch-4',operationBusiness:'central',operationVersion:'4',operationStatus:'completed',...change};
    const client=createHostClient(scada,{transport:async(url,options)=>{
      if(options.method==='POST'){mutations++;throw Error('connection closed');}
      if(url.includes('/operation?'))return json({code:'AUTH_SESSION_INVALID'},401);
      return json(setting);
    }});
    await assert.rejects(client.reselectBusiness(session,'central','3','switch-4'),{code:change.operationStatus==='failed'?'business_switch_failed':'business_runtime_mismatch'});
    assert.equal(mutations,1);
  }
});

test('SQLite pending switch observes rollback during readiness polling without resubmission', async () => {
  let mutations=0;
  const pending={schemaVersion:'1',state:'fixed',business:'central',writable:false,reselectable:false,version:'2',runtimeReady:false,
    instanceManaged:true,operationId:'switch-2',operationBusiness:'central',operationVersion:'2',operationStatus:'pending'};
  const client=createHostClient(scada,{runtimeRetryMs:1,transport:async(url,options)=>{
    if(options.method==='POST'){mutations++;return json(pending);}
    return json({...pending,business:'forward',version:'3',runtimeReady:true,reselectable:true,operationStatus:'failed'});
  }});
  await assert.rejects(client.reselectBusiness(session,'central','1','switch-2'),{code:'business_switch_failed'});
  assert.equal(mutations,1);
});

test('SQLite rollback reports missing platform credentials without disclosing environment names or secrets',async()=>{
  const pending={schemaVersion:'1',state:'fixed',business:'auxiliary',writable:false,reselectable:false,version:'2',runtimeReady:false,
    instanceManaged:true,operationId:'switch-2',operationBusiness:'auxiliary',operationVersion:'2',operationStatus:'pending'};
  const client=createHostClient(scada,{runtimeRetryMs:1,transport:async(url,options)=>json(options.method==='POST'?pending:
    {...pending,business:'forward',version:'3',runtimeReady:true,reselectable:true,operationStatus:'failed',operationCode:'MYSQL_CREDENTIALS_REQUIRED'})});
  await assert.rejects(client.reselectBusiness(session,'auxiliary','1','switch-2'),error=>error.code==='business_switch_failed'&&/尚未配置数据库账号凭据/.test(error.message)&&/已恢复原业务/.test(error.message)&&!error.message.includes('POWERCOMM'));
});
