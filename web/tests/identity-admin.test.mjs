import test from 'node:test';
import assert from 'node:assert/strict';
import {createIdentityClient} from '../features/identity/client.mjs';
import {validVersion, validScopeId, validatePassword, canAction, isUnlimitedSessionExpiry, readActions, validatePage, validateMutation, freshEntity, entityPayload, auditCsv, auditQuery, fromUtc, toUtc} from '../features/identity/model.mjs';
import {groupedPermissions, permissionLabel, auditActionLabel} from '../features/identity/labels.mjs';

const projectId = 'project-1', timestamp = '2026-10-13T01:02:03.000Z';
const metadata = {rowVersion: '9007199254740993', createdAt: timestamp, updatedAt: timestamp};
const user = () => ({...metadata, userId: 'user-1', username: 'operator', displayName: '运行员', enabled: false, passwordChangeRequired: true, authzVersion: '9007199254740995'});
const role = () => ({...metadata, roleId: 'role-1', name: '运行员', enabled: true, permissions: ['point.read', 'workspace.ops.enter']});
const binding = () => ({...metadata, bindingId: 'binding-1', projectId, subjectType: 'human_user', subjectId: 'user-1', roleId: 'role-1', scopeType: 'station', scopeId: 'station-1', validFrom: '', validUntil: '', enabled: true});
const system = () => ({...metadata, systemId: 'system-1', projectId, displayName: '上级系统', nodeId: '', channelId: '', peerIdentity: '', trustMode: 'unverified', enabled: false, authzVersion: '1'});
const audit = () => ({auditId: '901', projectId, actorId: 'user-1', action: 'iam.user.update', subjectType: 'human_user', subjectId: 'user-2', outcome: 'success', occurredAt: timestamp, details: {enabled: false}});
const page = (section, rows, fields = {}) => ({schemaVersion: 1, projectId, [section]: rows, nextAfter: '', throughAuditId: section === 'audit' ? '999' : '', ...fields});
const response = (body, status = 200) => new Response(JSON.stringify(body), {status});

test('only the exact no-expiry session instant is unlimited', () => {
  for (const value of ['9999-12-31T00:00:00.000Z', '9999-12-31T00:00:00Z']) assert.equal(isUnlimitedSessionExpiry(value), true);
  for (const value of ['9999-12-31T00:00:00.001Z', '9999-12-31T01:00:00.000Z', timestamp, '', null]) assert.equal(isUnlimitedSessionExpiry(value), false);
});

test('permission groups retain each action and support names, keys and module search', () => {
  assert.equal(permissionLabel('equipment.read'), '查看设备'); assert.equal(permissionLabel('equipment.edit'), '编辑设备'); assert.equal(permissionLabel('project.structure.edit'), '编辑工程结构');
  for (const action of ['identity.bootstrap', 'identity.recovery', 'equipment.directory.save', 'alarm.ack', 'alarm.activated', 'alarm.recovered', 'project.publication.create', 'project.publication.transition', 'project.publication.applied', 'project.publication.recovery', 'project.publication.reconcile']) assert.notEqual(auditActionLabel(action), action);
  const keys = ['workspace.ops.enter', 'point.read', 'point.edit', 'iam.user.manage', 'control.request', 'diagnostics.read'];
  const groups = groupedPermissions(keys);
  assert.deepEqual(groups.flatMap(group => group.permissions).sort(), keys.slice().sort());
  assert.deepEqual(groupedPermissions(keys, '点表').flatMap(group => group.permissions), ['point.edit']);
  assert.deepEqual(groupedPermissions(keys, 'iam.user.manage').flatMap(group => group.permissions), ['iam.user.manage']);
  assert.deepEqual(groupedPermissions(keys, '控制与机密').flatMap(group => group.permissions), ['control.request']);
});

test('administration reads are bounded same-origin and retain disabled users and exact 64-bit versions', async () => {
  let observed;
  const client = createIdentityClient({projectId}, async (url, options) => {observed = {url, options}; return response(page('users', [user()]));});
  const result = await client.list('users');
  const url = new URL(observed.url, 'https://scada.example');
  assert.equal(url.pathname, '/api/v1/iam/administration');
  assert.deepEqual(Object.fromEntries(url.searchParams), {schemaVersion: '1', projectId, section: 'users', limit: '50'});
  assert.equal(observed.options.credentials, 'same-origin'); assert.equal(observed.options.cache, 'no-store');
  assert.equal(result.users[0].enabled, false); assert.equal(result.users[0].rowVersion, metadata.rowVersion);
  assert.equal(validVersion('18446744073709551615'), true); assert.equal(validVersion('18446744073709551616'), false);
});

test('directories reject foreign scope, credentials, duplicate identities and unrelated page cursors', async () => {
  const corruptions = [body => {body.projectId = 'project-other';}, body => {body.schemaVersion = '1';}, body => {body.users[0].password = 'secret';}, body => {body.users[0].rowVersion = 9007199254740993;}, body => {body.users.push(structuredClone(body.users[0]));}, body => {body.nextAfter = 'different-user';}, body => {body.users = []; body.nextAfter = 'user-1';}];
  for (const corrupt of corruptions) {const body = page('users', [user()]); corrupt(body); await assert.rejects(createIdentityClient({projectId}, async () => response(body)).list('users'), /未通过校验/);}
  const body = page('bindings', [binding()]); body.bindings[0].projectId = 'project-other'; assert.equal(validatePage(body, 'bindings', projectId), false);
  assert.equal(validatePage(page('users', [user()], {nextAfter: 'user-1'}), 'users', projectId, 'user-1'), false);
});

test('create account preserves the password, protects CSRF and sends no server metadata', async () => {
  const value = {...freshEntity('users', projectId, 'user-1'), username: 'new-user', displayName: '新用户'};
  const password = '  unchanged-password  '; let observed;
  const client = createIdentityClient({projectId, csrfToken: 'csrf-current'}, async (url, options) => {observed = {url, options, body: JSON.parse(options.body)}; return response(page('users', [{...user(), ...value, enabled: true, rowVersion: '1', authzVersion: '1'}]));});
  await client.save('users', value, {password});
  assert.equal(observed.options.method, 'POST'); assert.equal(observed.options.headers['X-CSRF-Token'], 'csrf-current');
  assert.deepEqual(observed.body, {schemaVersion: 1, projectId, operation: 'createUser', user: value, password});
  assert.equal(Object.hasOwn(observed.body, 'approved'), false);
  assert.equal(Object.hasOwn(entityPayload('users', user()), 'authzVersion'), false);
});

test('updates send exact CAS and retain same-row subject role and scope bindings', async () => {
  let payload;
  const value = {...binding(), enabled: false};
  const client = createIdentityClient({projectId, csrfToken: 'csrf'}, async (url, options) => {payload = JSON.parse(options.body); return response(page('bindings', [{...value, rowVersion: '9007199254740994'}]));});
  await client.save('bindings', value, {expectedRowVersion: metadata.rowVersion});
  assert.equal(payload.expectedRowVersion, metadata.rowVersion); assert.equal(payload.operation, 'updateBinding');
  assert.deepEqual(payload.binding, {bindingId: 'binding-1', subjectType: 'human_user', subjectId: 'user-1', roleId: 'role-1', scopeType: 'station', scopeId: 'station-1', scopeMatchPolicy: 'exact_v1', validFrom: '', validUntil: '', enabled: false});
  assert.equal(Object.hasOwn(payload, 'password'), false);
});

test('invalid IDs, passwords, scopes and concurrency versions fail before network requests', async () => {
  let calls = 0; const client = createIdentityClient({projectId, csrfToken: 'csrf'}, async () => {calls++; return response({});});
  await assert.rejects(client.save('users', {...freshEntity('users', projectId, 'user-1'), username: 'u', displayName: '用户'}, {password: 'short'}), /15/);
  await assert.rejects(client.save('roles', role(), {expectedRowVersion: '01'}), /并发版本/);
  await assert.rejects(client.list('users', {after: '../escape'}), /分页参数/);
  await assert.rejects(client.list('users', {limit: 51}), /分页参数/);
  await assert.rejects(client.list('users', {export: 'true'}), /筛选参数/);
  assert.ok(validateMutation('bindings', {...binding(), scopeType: 'project', scopeId: 'other-project'}, projectId, '', false));
  assert.equal(calls, 0);
  for (const size of [65, 128]) {
    const value = {...binding(), scopeId: 'a'.repeat(size)};
    assert.equal(validScopeId(value.scopeId), true);
    assert.equal(validateMutation('bindings', value, projectId, '', false), '');
    assert.equal(validatePage(page('bindings', [value]), 'bindings', projectId), true);
  }
  assert.equal(validScopeId('a'.repeat(129)), false);
  assert.ok(validateMutation('bindings', {...binding(), scopeId: 'a'.repeat(129)}, projectId, '', false));
});

test('save rejects mismatched receipts and propagates authorization, conflict and unknown network results', async () => {
  const context = {projectId, csrfToken: 'csrf'}, value = role();
  await assert.rejects(createIdentityClient(context, async () => response(page('roles', [{...role(), roleId: 'other-role'}]))).save('roles', value, {expectedRowVersion: '1'}), /结果待核验/);
  await assert.rejects(createIdentityClient(context, async () => response(page('roles', [role()]))).save('roles', value, {expectedRowVersion: metadata.rowVersion}), /没有推进并发版本/);
  for (const status of [401, 403, 409, 503]) await assert.rejects(createIdentityClient(context, async () => response({message: '未获确认'}, status)).save('roles', value, {expectedRowVersion: '1'}), error => error.status === status);
  await assert.rejects(createIdentityClient(context, async () => {throw new Error('offline');}).save('roles', value, {expectedRowVersion: '1'}), error => error.status === 0);
});

test('system registration retains trust metadata without granting or asserting control approval', async () => {
  let payload; const value = {...system(), enabled: true, trustMode: 'certificate_fingerprint', peerIdentity: 'a'.repeat(64)};
  await createIdentityClient({projectId, csrfToken: 'csrf'}, async (url, options) => {payload = JSON.parse(options.body); return response(page('systems', [value]));}).save('systems', value, {expectedRowVersion: '1'});
  assert.equal(payload.system.enabled, true); assert.equal(payload.system.peerIdentity, 'a'.repeat(64));
  assert.equal(Object.hasOwn(payload.system, 'controlEnabled'), false); assert.equal(Object.hasOwn(payload, 'approved'), false);
  assert.ok(validateMutation('systems', {...value, peerIdentity: 'wrong'}, projectId, '', false));
});

test('audit filters express explicit UTC range and each export page requests fresh export authorization', async () => {
  const filters = {offset: '+08:00', from: '2026-10-13T08:00', until: '2026-10-13T09:00', actorId: 'user-1', action: 'iam.user.update', subjectId: 'user-2', outcome: 'success'};
  const query = auditQuery(filters); assert.equal(query.fromUtc, '2026-10-13T00:00:00.000Z'); assert.equal(query.untilUtc, '2026-10-13T01:00:00.000Z');
  const calls = []; const client = createIdentityClient({projectId}, async (url, options) => {calls.push({url, options}); return response(page('audit', [audit()]));});
  await client.list('audit', {...query, export: 'true'}); await client.list('audit', {...query, after: '900', export: 'true', throughAuditId: '999'});
  for (const call of calls) {assert.equal(new URL(call.url, 'https://scada.example').searchParams.get('export'), 'true'); assert.equal(call.options.cache, 'no-store');}
  assert.throws(() => auditQuery({...filters, from: filters.until}), /开始须早于/);
  assert.deepEqual(auditQuery({...filters, from: '', until: '', actorId: '', action: '', subjectId: '', outcome: ''}), {});
  assert.equal(auditQuery({...filters, from: ''}).fromUtc, undefined);
  assert.equal(auditQuery({...filters, until: ''}).untilUtc, undefined);
  assert.throws(() => toUtc('2026-02-30T08:00', '+08:00'), /不存在/);
  assert.equal(fromUtc(timestamp, '+08:00'), '2026-10-13T09:02:03');
  assert.equal(validatePage(page('audit', [{...audit(), auditId: '899'}]), 'audit', projectId, '900'), false);
  assert.equal(validatePage(page('audit', [{...audit(), auditId: '901'}, {...audit(), auditId: '900'}]), 'audit', projectId), false);
  assert.equal(validatePage(page('audit', [audit()], {throughAuditId: '900'}), 'audit', projectId), false);
  assert.equal(validatePage(page('audit', [], {throughAuditId: '0'}), 'audit', projectId), true);
  await assert.rejects(client.list('audit', {...query, after: '900'}), /高水位/);
  await assert.rejects(client.list('audit', {...query, after: '900', throughAuditId: '899'}), /高水位/);
  await assert.rejects(client.list('audit', {...query, throughAuditId: '998'}), /高水位发生变化/);
});

test('audit CSV includes all query columns, escapes quotes and prevents spreadsheet formula interpretation', () => {
  const record = {...audit(), action: '=HYPERLINK("bad")', details: {note: 'quoted " value, newline\n'}};
  const csv = auditCsv([record]);
  assert.match(csv, /^\ufeff/); assert.match(csv, /UTC 时间/); assert.match(csv, /工程 ID/);
  assert.match(csv, /"'=HYPERLINK\(""bad""\)"/); assert.match(csv, /iam|HYPERLINK/); assert.match(csv, /"901"/);
});

test('legacy password-change flag does not override workspace selection or explicit password route', async () => {
  const {resolveRoute, createNativeRouter} = await import('../app/router.mjs');
  const {minimumPasswordCharacters} = await import('../app/host-client.mjs');
  const registry = {hostKind:'scada', authKind:'sessionCookie', documentRoutes:['/login','/password','/workspaces','/ops','/engineering'], workspacePaths:['/ops','/engineering']};
  const session = {user:{userId:'user-1',passwordChangeRequired:true},minimumPasswordCharacters:18};
  const context = {workspaces:[{id:'ops',entryPath:'/ops'},{id:'engineering',entryPath:'/engineering'}],modules:[]};
  for (const path of ['/login','/engineering','/ops','/workspaces']) {
    const resolved=resolveRoute({registry,session,context,path,selectedWorkspaceId:null});
    assert.equal(resolved.page,'workspaces'); assert.equal(resolved.path,'/workspaces');
  }
  assert.equal(resolveRoute({registry,session,context,path:'/password'}).page,'password');
  assert.equal(resolveRoute({registry,session,context,path:'/engineering',selectedWorkspaceId:'engineering'}).page,'workspace');
  assert.equal(resolveRoute({registry,session,context:{...context,workspaces:[]},path:'/ops'}).page,'workspaces');
  assert.equal(resolveRoute({registry,session,context:{...context,workspaces:[context.workspaces[0]]},path:'/workspaces'}).workspace,'ops');
  assert.equal(minimumPasswordCharacters(session),18);
  for(const minimumPasswordCharacters of [0,14,129,NaN,'18',null])
    assert.equal((await import('../app/host-client.mjs')).minimumPasswordCharacters({minimumPasswordCharacters}),15);
  const events=new Map(),location={pathname:'/engineering'};
  const browser={location,history:{replaceState(a,b,path){location.pathname=path;},pushState(a,b,path){location.pathname=path;}},addEventListener(key,callback){events.set(key,callback);},removeEventListener(key){events.delete(key);}};
  const apply=path=>{const next=resolveRoute({registry,session,context,path});browser.history.replaceState({},'',next.path);};
  const router=createNativeRouter({browser,onChange:apply});
  router.navigate('/workspaces');assert.equal(location.pathname,'/workspaces');
  location.pathname='/ops';events.get('popstate')();assert.equal(location.pathname,'/workspaces');
  router.close();assert.equal(events.size,0);
});

test('capabilities discovery is fail-closed, directory-free and distinguishes reads from writes', async () => {
  const availableActions = ['listUsers', 'listRoles', 'listPermissions', 'viewAccess', 'listAudit'];
  let observed;
  const client = createIdentityClient({projectId}, async url => {observed = new URL(url, 'https://scada.example'); return response(page('users', [], {availableActions, minimumPasswordCharacters: 18}));});
  const body = await client.list('capabilities');
  assert.equal(observed.searchParams.get('section'), 'capabilities');
  assert.equal(canAction(body.availableActions, readActions.users), true); assert.equal(canAction(body.availableActions, 'updateUser'), false);
  assert.equal(canAction(undefined, 'updateUser'), false); assert.equal(canAction([], 'listUsers'), false);
  assert.equal(validatePage(page('users', [user()], {availableActions}), 'capabilities', projectId), false);
  for (const fields of [{availableActions: ['listUsers', 'listUsers']}, {availableActions: ['../bad']}, {availableActions, minimumPasswordCharacters: 14}, {availableActions, minimumPasswordCharacters: 129}]) assert.equal(validatePage(page('users', [], fields), 'capabilities', projectId), false);
});

test('user name and status filters are server queries while unknown directory fields are rejected', async () => {
  let url;
  const client = createIdentityClient({projectId}, async request => {url = new URL(request, 'https://scada.example'); return response(page('users', [user()]));});
  await client.list('users', {search: '运行员 + operator', userStatus: 'unassigned'});
  assert.equal(url.searchParams.get('search'), '运行员 + operator'); assert.equal(url.searchParams.get('userStatus'), 'unassigned');
  for (const fields of [{userStatus: 'global'}, {search: 'x'.repeat(129)}, {search: '\n'}, {userId: 'user-1'}]) await assert.rejects(client.list('users', fields), error => error.status === 400);
});

test('candidate directory walks bounded pages beyond the first 50 and reports incomplete results', async () => {
  let calls = 0;
  const first = Array.from({length: 50}, (_, index) => ({...role(), roleId: `role-${String(index).padStart(3, '0')}`}));
  const second = [{...role(), roleId: 'role-050'}];
  const fetcher = async url => {calls++; const after = new URL(url, 'https://scada.example').searchParams.get('after'); return response(after ? page('roles', second) : page('roles', first, {nextAfter: 'role-049'}));};
  const client = createIdentityClient({projectId}, fetcher);
  const full = await client.all('roles'); assert.equal(full.roles.length, 51); assert.equal(full.truncated, false); assert.equal(calls, 2);
  calls = 0; const bounded = await client.all('roles', {}, undefined, 1); assert.equal(bounded.roles.length, 50); assert.equal(bounded.truncated, true); assert.equal(calls, 1);
  const repeats = createIdentityClient({projectId}, async () => response(page('roles', [role()], {nextAfter: 'role-1'})));
  await assert.rejects(repeats.all('roles'), /校验|重复/);
});

const accessRow = fields => ({bindingId: 'binding-1', roleId: 'role-1', subjectType: 'human_user', subjectId: 'user-1', projectId, scopeType: 'station', scopeId: 'station-1', permissions: ['point.read'], delegablePermissions: ['alarm.read'], validFrom: '', validUntil: '', roleEnabled: true, bindingEnabled: true, state: 'effective', ...fields});
const sessionRow = fields => ({sessionId: 'session-1', userId: 'user-1', issuedAt: timestamp, lastActivityAt: timestamp, idleExpiresAt: '2026-10-14T01:02:03.000Z', absoluteExpiresAt: '2026-10-15T01:02:03.000Z', revokedAt: '', rowVersion: '7', currentSession: false, ...fields});

test('access preview retains distinct binding scope, expiry and delegation without permission union', async () => {
  const rows = [accessRow(), accessRow({bindingId: 'binding-2', scopeType: 'equipment', scopeId: 'equipment-1', permissions: ['alarm.ack'], delegablePermissions: [], state: 'expired', validUntil: '2026-10-12T00:00:00.000Z'})];
  const body = page('effectiveAccess', rows, {targetUserId: 'user-1'});
  const value = await createIdentityClient({projectId}, async () => response(body)).list('access', {userId: 'user-1'});
  assert.deepEqual(value.effectiveAccess, rows); assert.equal(Object.hasOwn(value, 'combinedPermissions'), false);
  const corruptions = [draft => {draft.targetUserId = 'foreign-user';}, draft => {draft.effectiveAccess[0].subjectId = 'foreign-user';}, draft => {draft.effectiveAccess[0].subjectType = 'system';}, draft => {draft.effectiveAccess[0].projectId = 'foreign-project';}, draft => {draft.effectiveAccess[0].bindingEnabled = false;}, draft => {draft.effectiveAccess[0].state = 'approved';}];
  for (const corrupt of corruptions) {const draft = structuredClone(body); corrupt(draft); assert.equal(validatePage(draft, 'access', projectId, '', 50, {userId: 'user-1'}), false);}
});

test('session records correlate to target and reject credentials and current-session revoke before network', async () => {
  const body = page('sessions', [sessionRow()], {targetUserId: 'user-1'});
  assert.equal(validatePage(body, 'sessions', projectId, '', 50, {userId: 'user-1'}), true);
  for (const fields of [{userId: 'foreign'}, {rawToken: 'bad'}, {tokenHash: 'bad'}, {currentSession: 'true'}]) assert.equal(validatePage(page('sessions', [sessionRow(fields)], {targetUserId: 'user-1'}), 'sessions', projectId, '', 50, {userId: 'user-1'}), false);
  let calls = 0; const client = createIdentityClient({projectId, csrfToken: 'csrf'}, async () => {calls++; return response(body);});
  await assert.rejects(client.accountOperation('revokeSession', user(), {session: sessionRow({currentSession: true})}), /当前会话/);
  await assert.rejects(client.accountOperation('revokeSession', user(), {session: sessionRow({userId: 'foreign'})}), /会话无效/);
  assert.equal(calls, 0);
});

test('session revoke CAS uses session version while reset and membership use user version', async () => {
  const observed = [];
  const client = createIdentityClient({projectId, csrfToken: 'csrf'}, async (url, options) => {
    const request = JSON.parse(options.body); observed.push(request);
    return response(request.operation === 'revokeSession' ? page('sessions', [sessionRow({rowVersion: '8', revokedAt: timestamp})], {targetUserId: 'user-1'}) : page('users', [{...user(), rowVersion: '9007199254740994'}], {targetUserId: 'user-1'}));
  });
  await client.accountOperation('revokeSession', user(), {session: sessionRow()});
  await client.accountOperation('resetPassword', user(), {password: 'a varied passphrase to change'});
  await client.accountOperation('addProjectMember', user()); await client.accountOperation('removeProjectMember', user());
  assert.equal(observed[0].expectedRowVersion, '7'); assert.equal(observed[0].sessionId, 'session-1');
  for (const request of observed.slice(1)) {assert.equal(request.expectedRowVersion, metadata.rowVersion); assert.equal(request.targetUserId, 'user-1'); assert.equal(Object.hasOwn(request, 'user'), false);}
  assert.equal(observed[1].password, 'a varied passphrase to change'); assert.equal(Object.hasOwn(observed[2], 'password'), false);
  assert.equal(Object.hasOwn(observed[3], 'enabled'), false);
});

test('account writes accept reset without forced-change flag and reject foreign targets and unchanged CAS receipts', async () => {
  const context = {projectId, csrfToken: 'csrf'};
  const accepted = page('users', [{...user(), passwordChangeRequired: false, rowVersion: '9007199254740994'}], {targetUserId: 'user-1'});
  const result = await createIdentityClient(context, async () => response(accepted)).accountOperation('resetPassword', user(), {password: 'a varied passphrase to change'});
  assert.equal(result.users[0].passwordChangeRequired, false);
  for (const fields of [{targetUserId: 'foreign'}, {targetUserId: 'user-1', users: [{...user(), userId: 'foreign', rowVersion: '9007199254740994'}]}, {targetUserId: 'user-1', users: [user()]}]) {
    await assert.rejects(createIdentityClient(context, async () => response(page('users', [{...user(), rowVersion: '9007199254740994'}], fields))).accountOperation('resetPassword', user(), {password: 'a varied passphrase to change'}), /待核验/);
  }
});

test('member lookup is exact and correlates a bounded public candidate with the returned target', async () => {
  let url;
  const client = createIdentityClient({projectId}, async value => {url = new URL(value, 'https://scada.example'); return response(page('users', [user()], {targetUserId: 'user-1'}));});
  await client.list('memberCandidate', {username: 'operator'}); assert.equal(url.searchParams.get('username'), 'operator'); assert.equal(url.searchParams.has('search'), false); assert.equal(url.searchParams.has('limit'), false); assert.equal(url.searchParams.has('after'), false);
  for (const fields of [{search: 'op'}, {username: 'operator', after: 'user-1'}, {username: ''}]) await assert.rejects(client.list('memberCandidate', fields), error => error.status === 400);
  assert.equal(validatePage(page('users', [user()], {targetUserId: 'foreign'}), 'memberCandidate', projectId), false);
  assert.equal(validatePage(page('users', [], {targetUserId: ''}), 'memberCandidate', projectId), true);
});

test('role templates and explicit delegation preserve independent capability sets', async () => {
  const permissions = ['point.read', 'alarm.read', 'workspace.ops.enter'];
  const body = page('permissions', permissions, {roleTemplates: [{templateId: 'operator', name: '运行监视', permissions: ['point.read'], delegablePermissions: []}], permissionDescriptors: permissions.map(key => ({key, module: 'runtime', sensitive: false}))});
  assert.equal(validatePage(body, 'permissions', projectId), true);
  const bad = structuredClone(body); bad.roleTemplates[0].permissions = ['not.registered']; assert.equal(validatePage(bad, 'permissions', projectId), false);
  let posted; const value = {...role(), delegablePermissions: ['alarm.read']};
  await createIdentityClient({projectId, csrfToken: 'csrf'}, async (url, options) => {posted = JSON.parse(options.body); return response(page('roles', [{...value, rowVersion: '9007199254740994'}]));}).save('roles', value, {expectedRowVersion: metadata.rowVersion});
  assert.deepEqual(posted.role.delegablePermissions, ['alarm.read']); assert.equal(posted.role.permissions.includes('alarm.read'), false);
});

test('password policy counts Unicode codepoints and honors discovered server minimum', async () => {
  assert.equal(validatePassword('😀'.repeat(15)), ''); assert.match(validatePassword('😀'.repeat(14)), /15/); assert.match(validatePassword('x'.repeat(16), 18), /18/);
  let writes = 0; const client = createIdentityClient({projectId, csrfToken: 'csrf'}, async (url, options) => {if (options.method === 'POST') {writes++; return response({});} return response(page('users', [], {availableActions: ['createUser'], minimumPasswordCharacters: 18}));});
  await client.list('capabilities'); await assert.rejects(client.save('users', {...freshEntity('users', projectId, 'user-1'), username: 'operator', displayName: '运行员'}, {password: 'x'.repeat(17)}), /18/);
  await assert.rejects(client.accountOperation('resetPassword', user(), {password: 'x'.repeat(17)}), /18/); assert.equal(writes, 0);
});

test('audit relation and context filters share one fixed watermark and CSV preserves correlation', async () => {
  const context = {requestId: 'request-1', sessionId: 'session-stable-id', sourceId: 'http', reasonCode: 'IAM_CONFLICT', taskId: '', commandId: 'command-1', configRevision: 'revision-1', authzVersion: '9007199254740995'};
  const row = {...audit(), subjectType: 'publication_task', moduleId: 'project', stableId: 'audit-stable-1', payloadSha256: 'a'.repeat(64), context};
  assert.equal(validatePage(page('audit', [row]), 'audit', projectId), true);
  assert.equal(validatePage(page('audit', [{...row, payloadSha256: 'invalid'}]), 'audit', projectId), false);
  assert.equal(validatePage(page('audit', [{...row, context: {...context, rawToken: 'must-never-appear'}}]), 'audit', projectId), false);
  let url; const client = createIdentityClient({projectId}, async value => {url = new URL(value, 'https://scada.example'); return response(page('audit', [row]));});
  const query = auditQuery({offset: 'Z', from: '', until: '', relatedUserId: 'user-1', moduleId: 'project', requestId: 'request-1', taskId: '', commandId: 'command-1', reasonCode: 'IAM_CONFLICT'});
  await client.list('audit', {...query, throughAuditId: '999'}); assert.equal(url.searchParams.get('relatedUserId'), 'user-1'); assert.equal(url.searchParams.get('throughAuditId'), '999');
  const csv = auditCsv([row]); assert.match(csv, /稳定审计标识/); assert.match(csv, /request-1/); assert.match(csv, /command-1/); assert.match(csv, /IAM_CONFLICT/); assert.match(csv, /9007199254740995/);
});

// Render the real components to verify capability gating and accessible form names.
const {createRequire} = await import('node:module');
const {mkdtemp, rm, writeFile} = await import('node:fs/promises');
const {tmpdir} = await import('node:os');
const {join, basename} = await import('node:path');
const {pathToFileURL} = await import('node:url');
const {build} = await import('esbuild');
const React = (await import('react')).default;
const {renderToStaticMarkup} = await import('react-dom/server');
const require = createRequire(import.meta.url);
const compiled = await build({entryPoints: ['UserOperations', 'PermissionsEditor', 'Selectors'].map(name => new URL(`../features/identity/${name}.jsx`, import.meta.url).pathname), outdir: 'unused-identity-render', bundle: true, write: false, format: 'esm', platform: 'node', logLevel: 'silent', loader: {'.css': 'empty'}, plugins: [{name: 'shared-react', setup(builder) {builder.onResolve({filter: /^react$/}, () => ({path: pathToFileURL(require.resolve('react')).href, external: true}));}}]});
const temporary = await mkdtemp(join(tmpdir(), 'powercomm-identity-render-'));
let UserOperations, sessionExpiry, PermissionsEditor, NamePicker, ScopePicker;
try {
  for (const output of compiled.outputFiles.filter(file => file.path.endsWith('.js'))) await writeFile(join(temporary, basename(output.path).replace(/\.js$/, '.mjs')), output.text);
  ({UserOperations, sessionExpiry} = await import(pathToFileURL(join(temporary, 'UserOperations.mjs')).href));
  ({PermissionsEditor} = await import(pathToFileURL(join(temporary, 'PermissionsEditor.mjs')).href));
  ({NamePicker, ScopePicker} = await import(pathToFileURL(join(temporary, 'Selectors.mjs')).href));
} finally {await rm(temporary, {recursive: true, force: true});}
const render = (Component, props) => renderToStaticMarkup(React.createElement(Component, props));

test('session expiry display preserves ordinary UTC dates', () => {
  assert.equal(sessionExpiry('9999-12-31T00:00:00.000Z'), '不限');
  assert.equal(sessionExpiry('9999-12-31T00:00:00.001Z'), '9999-12-31 00:00:00.001 UTC');
  assert.equal(sessionExpiry(timestamp), '2026-10-13 01:02:03 UTC');
});

test('account read-only view offers preview and sessions without account or grant mutation buttons', () => {
  const markup = render(UserOperations, {user: user(), actorId: 'admin-1', actions: ['viewAccess', 'listSessions', 'listAudit']});
  assert.match(markup, /有效权限预览/); assert.match(markup, /登录会话/); assert.match(markup, /查看相关审计/);
  assert.doesNotMatch(markup, /重置临时口令|移出本工程|为此账号分配角色与范围|确认全局重置/);
});

test('admin account actions distinguish membership from global password and exclude self-reset', () => {
  const actions = ['viewAccess', 'listSessions', 'resetPassword', 'removeProjectMember', 'createBinding'];
  const other = render(UserOperations, {user: user(), actorId: 'admin-1', actions});
  assert.match(other, /重置临时口令/); assert.match(other, /移出本工程/); assert.match(other, /为此账号分配角色与范围/); assert.match(other, /账号全局启停与本工程成员资格分别管理/);
  const self = render(UserOperations, {user: user(), actorId: 'user-1', actions});
  assert.doesNotMatch(self, /重置临时口令|移出本工程/); assert.match(self, /顶部“修改密码”/); assert.match(self, /顶部“退出登录”/);
  const reset = render(UserOperations, {user: user(), actorId: 'admin-1', actions, initialMode: 'reset', minimumPasswordCharacters: 18});
  assert.match(reset, /至少 18 个字符/); assert.match(reset, /该账号全部工程的登录/); assert.match(reset, /autoComplete="new-password"|autoComplete|autocomplete="new-password"/i);
});

test('role permission editor groups modules, labels separate delegation and applies server templates only to drafts', () => {
  const value = {...role(), delegablePermissions: ['alarm.read']};
  const markup = render(PermissionsEditor, {permissions: ['workspace.ops.enter', 'point.read', 'alarm.read'], templates: [{templateId: 'viewer', name: '运行监视模板', permissions: ['point.read'], delegablePermissions: []}], value, onChange() {}, descriptors: [{key: 'point.read', module: 'realtime', sensitive: false}]});
  assert.match(markup, /工作区入口/); assert.match(markup, /运行监控/); assert.match(markup, /运行监视模板/); assert.match(markup, /名称、模块或权限码/); assert.match(markup, /可执行/); assert.match(markup, /可授予/); assert.match(markup, /模板只填写待保存内容/);
  assert.doesNotMatch(markup, /type="submit"|自动获得全部/);
});

test('binding selectors use authorized names and explicitly load real published resources', () => {
  const named = render(NamePicker, {label: '角色', value: 'role-1', items: [{id: 'role-1', name: '值班员'}], onChange() {}, truncated: true});
  assert.match(named, /<option value="role-1" selected="">值班员<\/option>/); assert.match(named, /aria-label="查找角色"/); assert.match(named, /列表尚未读完/);
  const missing = render(NamePicker, {label: '角色', value: 'role-original', items: [], currentLabel: '原登记角色', onChange() {}}); assert.match(missing, /原登记角色/);
  const scope = render(ScopePicker, {context: {projectId}, value: binding(), onChange() {}});
  assert.match(scope, /读取已发布资源/); assert.match(scope, /高级：按范围标识核对/); assert.doesNotMatch(scope, /测试站点|模拟设备|设备正常/);
});


test('scope policy is explicit, old responses default exact, and inherited policy is limited to hierarchy scopes', () => {
  assert.equal(freshEntity('bindings', projectId, 'new-binding').scopeMatchPolicy, 'exact_v1');
  assert.equal(entityPayload('bindings', binding()).scopeMatchPolicy, 'exact_v1');
  const inherited = {...binding(), scopeMatchPolicy: 'descendant_read_v1'};
  assert.equal(entityPayload('bindings', inherited).scopeMatchPolicy, 'descendant_read_v1');
  assert.equal(validatePage(page('bindings', [inherited]), 'bindings', projectId), true);
  assert.equal(validateMutation('bindings', inherited, projectId, '', false), '');
  for (const scopeType of ['project', 'point']) {
    const invalid = {...inherited, scopeType, scopeId: scopeType === 'project' ? projectId : 'point-1'};
    assert.equal(validatePage(page('bindings', [invalid]), 'bindings', projectId), false);
    assert.match(validateMutation('bindings', invalid, projectId, '', false), /祖先只读/);
  }
  assert.equal(validatePage(page('bindings', [{...inherited, scopeMatchPolicy: 'descendant_write_v1'}]), 'bindings', projectId), false);
});

test('descending audit validates both within-page and cross-page order under the same watermark', async () => {
  const rows = ['903', '902'].map(auditId => ({...audit(), auditId}));
  const body = page('audit', rows, {nextAfter: '902'});
  assert.equal(validatePage(body, 'audit', projectId, '904', 50, {order:'desc'}), true);
  assert.equal(validatePage(body, 'audit', projectId, '902', 50, {order:'desc'}), false);
  assert.equal(validatePage({...body, audit:[...rows].reverse(), nextAfter:'903'}, 'audit', projectId, '', 50, {order:'desc'}), false);
  const client = createIdentityClient({projectId}, async url => {
    assert.equal(new URL(url,'http://localhost').searchParams.get('order'), 'desc');
    return response(body);
  });
  await client.list('audit', {order:'desc', after:'904', throughAuditId:'999'});
  await assert.rejects(() => client.list('audit', {order:'invalid'}), /排序/);
});

test('a recorded connection loss is shown as an event rather than a successful connection', async () => {
  const {auditOutcome} = await import('../features/identity/audit-presentation.mjs');
  assert.deepEqual(auditOutcome({action:'forward.connection.observed', outcome:'success', context:{reasonCode:'transport_disconnected'}}), {label:'连接断开',tone:'warning'});
  assert.deepEqual(auditOutcome({action:'iam.user.update', outcome:'failed'}), {label:'失败',tone:'failed'});
});
test('sampled network evidence cannot appear as a successful device connection',async()=>{
  const {auditOutcome,auditDetailText}=await import('../features/identity/audit-presentation.mjs');
  assert.deepEqual(auditOutcome({action:'network.channel.observed',outcome:'success',details:{toState:'running'}}),{label:'运行中（采样）',tone:'event'});
  assert.deepEqual(auditOutcome({action:'network.channel.unavailable',outcome:'success',details:{toState:'unknown'}}),{label:'观测不可用',tone:'warning'});
  assert.equal(auditOutcome({action:'network.channel.window.warning',outcome:'success'}).tone,'warning');
  assert.equal(auditDetailText('delta','counterBasis'),'窗口增量');assert.equal(auditDetailText('network','telemetryCoverage'),'网络与协议计数');
});


test('account operation navigation exposes exactly the current mode', () => {
  const actions = ['viewAccess', 'listSessions', 'resetPassword', 'removeProjectMember'];
  for (const [initialMode, label] of [['overview', '账号概况'], ['access', '有效权限预览'], ['sessions', '登录会话'], ['reset', '重置临时口令'], ['remove', '移出本工程']]) {
    const markup = render(UserOperations, {user: user(), actorId: 'admin-1', actions, initialMode});
    const navigation = markup.match(/<nav[^>]+aria-label="账号管理操作"[\s\S]*?<\/nav>/)[0];
    assert.equal((navigation.match(/aria-current="page"/g) || []).length, 1);
    assert.match(navigation, new RegExp('aria-current="page"[^>]*>' + label + '<'));
  }
});


test('instance audit uses explicit scope and rejects project rows and invalid scopes', async () => {
  let seen;
  const row={...audit(),projectId:'',moduleId:'security.authentication'};
  const client=createIdentityClient({projectId},async(url)=>{seen=url;return response(page('audit',[row]));});
  await client.list('audit',{auditScope:'instance'});
  assert.equal(new URL(seen,'https://scada.example').searchParams.get('auditScope'),'instance');
  assert.equal(validatePage(page('audit',[audit()]),'audit',projectId,'',50,{auditScope:'instance'}),false);
  await assert.rejects(client.list('audit',{auditScope:'all'}),/范围/);
  await assert.rejects(client.list('users',{auditScope:'instance'}),/筛选/);
  assert.equal(permissionLabel('audit.instance.read'),'查询系统与安全日志');
});

test('abnormal audit mode sends the query and accepts only warning, error or explicitly disconnected rows',async()=>{
  const row={...audit(),level:'warning',categories:['operation']};
  const rows=[row,{...row,auditId:'902',action:'forward.connection.observed',level:'info',details:{phase:'disconnected'}}];
  const client=createIdentityClient({projectId},async url=>{
    assert.equal(new URL(url,'https://scada.example').searchParams.get('level'),'abnormal');
    return response(page('audit',rows));
  });
  assert.equal((await client.list('audit',{level:'abnormal'})).audit.length,2);
  rows[1].details={phase:'connected'};
  await assert.rejects(client.list('audit',{level:'abnormal'}),/未通过校验/);
});
