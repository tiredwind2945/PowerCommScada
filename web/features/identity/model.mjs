import {auditCategoryNames,auditLevelNames,validAuditCategories,validAuditLevelFilter,matchesAuditLevel} from './audit-categories.mjs';
export const sections = Object.freeze({users: '用户账号', roles: '角色定义', bindings: '授权分配', systems: '系统主体', audit: '审计查询'});
export const readActions = Object.freeze({users: 'listUsers', roles: 'listRoles', bindings: 'listBindings', systems: 'listSystems', audit: 'listAudit', permissions: 'listPermissions', sessions: 'listSessions', access: 'viewAccess', memberCandidate: 'lookupMemberCandidate'});
export const scopeNames = Object.freeze({project: '整个工程', station: '站点', area: '区域', equipment: '设备', point: '逻辑点'});
export const subjectNames = Object.freeze({human_user: '用户', system: '系统主体'});
export const accessStates = Object.freeze({effective: '当前有效', disabled: '已停用', not_yet_valid: '尚未生效', expired: '已到期'});
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/.test(value);
export const validScopeId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$/.test(value);
export const validVersion = value => typeof value === 'string' && /^[1-9]\d{0,19}$/.test(value) && BigInt(value) <= 18446744073709551615n;
export const validUnsigned = value => value === '0' || validVersion(value);
export const validText = (value, max = 256) => typeof value === 'string' && value.length <= max && !/[\u0000-\u001f\u007f]/.test(value);
export const validTimestamp = value => typeof value === 'string' && /Z$/.test(value) && Number.isFinite(Date.parse(value));
// The service uses this exact UTC instant as the pre-release no-expiry marker.
export const isUnlimitedSessionExpiry = value => typeof value === 'string' && /^9999-12-31T00:00:00(?:\.0+)?Z$/.test(value);
const optionalTime = value => value === '' || value === null || validTimestamp(value);
export const auditContextKeys = Object.freeze(['requestId', 'sessionId', 'sourceId', 'reasonCode', 'taskId', 'commandId', 'configRevision', 'authzVersion']);
function validAuditContext(value) { return value === undefined || value && typeof value === 'object' && !Array.isArray(value) && !forbidden(value) && Object.keys(value).every(key => auditContextKeys.includes(key)) && Object.entries(value).every(([key, text]) => key === 'authzVersion' ? text === '' || validUnsigned(text) : validText(text, 128)); }
export const validPermission = value => validText(value, 128) && /^[a-z][A-Za-z0-9_.]*$/.test(value);
export const validPermissions = value => Array.isArray(value) && value.length <= 100 && value.every(validPermission) && new Set(value).size === value.length;
const metadata = value => validVersion(value.rowVersion) && optionalTime(value.createdAt) && optionalTime(value.updatedAt);
const forbidden = value => ['password', 'passwordHash', 'rawToken', 'token', 'tokenHash', 'csrfToken', 'salt', 'normalizedUsername', 'privateKey'].some(key => Object.hasOwn(value, key));
export const canAction = (actions, action) => Array.isArray(actions) && actions.includes(action);
export function validateRecord(section, value, projectId, userId = '') {
  if (!value || typeof value !== 'object' || Array.isArray(value) || forbidden(value)) return false;
  if (section === 'users' || section === 'memberCandidate') return validId(value.userId) && validText(value.username, 128) && !!value.username.trim() && validText(value.displayName) && typeof value.enabled === 'boolean' && typeof value.passwordChangeRequired === 'boolean' && validVersion(value.authzVersion) && metadata(value);
  if (section === 'roles') return validId(value.roleId) && validText(value.name, 128) && !!value.name.trim() && typeof value.enabled === 'boolean' && validPermissions(value.permissions) && (!Object.hasOwn(value, 'delegablePermissions') || validPermissions(value.delegablePermissions)) && metadata(value);
  if (section === 'bindings') return validId(value.bindingId) && value.projectId === projectId && Object.hasOwn(subjectNames, value.subjectType) && validId(value.subjectId) && (!userId || value.subjectType === 'human_user' && value.subjectId === userId) && validId(value.roleId) && Object.hasOwn(scopeNames, value.scopeType) && (!Object.hasOwn(value, 'scopeMatchPolicy') || ['exact_v1', 'descendant_read_v1'].includes(value.scopeMatchPolicy) && (value.scopeMatchPolicy !== 'descendant_read_v1' || ['station', 'area', 'equipment'].includes(value.scopeType))) && validScopeId(value.scopeId) && (value.scopeType !== 'project' || value.scopeId === projectId) && optionalTime(value.validFrom) && optionalTime(value.validUntil) && (!value.validFrom || !value.validUntil || Date.parse(value.validFrom) < Date.parse(value.validUntil)) && typeof value.enabled === 'boolean' && metadata(value);
  if (section === 'systems') return validId(value.systemId) && value.projectId === projectId && validText(value.displayName) && !!value.displayName.trim() && (!value.nodeId || validId(value.nodeId)) && (!value.channelId || validId(value.channelId)) && validText(value.peerIdentity, 512) && ['unverified', 'certificate_fingerprint', 'internal_rules'].includes(value.trustMode) && typeof value.enabled === 'boolean' && validVersion(value.authzVersion) && metadata(value);
  if (section === 'audit') return (!Object.hasOwn(value,'categories')||validAuditCategories(value.categories)) && (!Object.hasOwn(value,'level')||Object.hasOwn(auditLevelNames,value.level)) && validVersion(value.auditId) && (value.projectId === projectId || value.projectId === '') && (!value.actorId || validId(value.actorId)) && validText(value.action, 128) && !!value.action && validText(value.subjectType, 64) && (!value.subjectId || validId(value.subjectId)) && validText(value.outcome, 64) && !!value.outcome && validTimestamp(value.occurredAt) && value.details && typeof value.details === 'object' && !Array.isArray(value.details) && (!Object.hasOwn(value, 'moduleId') || value.moduleId === '' || validId(value.moduleId)) && (!Object.hasOwn(value, 'stableId') || value.stableId === '' || validId(value.stableId)) && (!Object.hasOwn(value, 'payloadSha256') || /^(|[a-f0-9]{64})$/.test(value.payloadSha256)) && validAuditContext(value.context);
  if (section === 'sessions') return validId(value.sessionId) && value.userId === userId && validVersion(value.rowVersion) && ['issuedAt', 'lastActivityAt', 'idleExpiresAt', 'absoluteExpiresAt'].every(key => validTimestamp(value[key])) && optionalTime(value.revokedAt) && typeof value.currentSession === 'boolean';
  if (section === 'access') return value.subjectType === 'human_user' && value.subjectId === userId && value.projectId === projectId && validId(value.bindingId) && validId(value.roleId) && Object.hasOwn(scopeNames, value.scopeType) && (!Object.hasOwn(value, 'scopeMatchPolicy') || ['exact_v1', 'descendant_read_v1'].includes(value.scopeMatchPolicy) && (value.scopeMatchPolicy !== 'descendant_read_v1' || ['station', 'area', 'equipment'].includes(value.scopeType))) && validScopeId(value.scopeId) && (value.scopeType !== 'project' || value.scopeId === projectId) && validPermissions(value.permissions) && validPermissions(value.delegablePermissions) && optionalTime(value.validFrom) && optionalTime(value.validUntil) && typeof value.roleEnabled === 'boolean' && typeof value.bindingEnabled === 'boolean' && Object.hasOwn(accessStates, value.state) && (value.state !== 'effective' || value.roleEnabled && value.bindingEnabled);
  return false;
}
export const recordId = (section, record) => record[{users: 'userId', memberCandidate: 'userId', roles: 'roleId', bindings: 'bindingId', systems: 'systemId', audit: 'auditId', sessions: 'sessionId', access: 'bindingId'}[section]];
export const collectionKey = section => ({access: 'effectiveAccess', memberCandidate: 'users'}[section] || section);
function validDictionary(body) {
  if (!validPermissions(body.permissions)) return false;
  if (body.roleTemplates && (!Array.isArray(body.roleTemplates) || body.roleTemplates.length > 16 || body.roleTemplates.some(item => !item || typeof item !== 'object' || !validId(item.templateId) || !validText(item.name, 128) || !validPermissions(item.permissions) || !validPermissions(item.delegablePermissions) || [...item.permissions, ...item.delegablePermissions].some(key => !body.permissions.includes(key))) || new Set(body.roleTemplates.map(item => item.templateId)).size !== body.roleTemplates.length)) return false;
  return !body.permissionDescriptors || Array.isArray(body.permissionDescriptors) && body.permissionDescriptors.length <= 128 && body.permissionDescriptors.every(item => item && typeof item === 'object' && validPermission(item.key) && body.permissions.includes(item.key) && validText(item.module, 64) && typeof item.sensitive === 'boolean') && new Set(body.permissionDescriptors.map(item => item.key)).size === body.permissionDescriptors.length;
}
export function validatePage(body, section, projectId, after = '', limit = 50, query = {}) {
  if (!body || body.schemaVersion !== 1 || body.projectId !== projectId || Object.hasOwn(body, 'minimumPasswordCharacters') && (!Number.isInteger(body.minimumPasswordCharacters) || body.minimumPasswordCharacters < 15 || body.minimumPasswordCharacters > 128)) return false;
  if(Object.hasOwn(body,'auditArchiveReadEnabled')&&typeof body.auditArchiveReadEnabled!=='boolean')return false;
  if (body.availableActions && (!Array.isArray(body.availableActions) || body.availableActions.length > 64 || body.availableActions.some(action => !validText(action, 64) || !/^[a-z][A-Za-z0-9]*$/.test(action)) || new Set(body.availableActions).size !== body.availableActions.length)) return false;
  if (section === 'capabilities') return Array.isArray(body.availableActions) && ['users', 'roles', 'bindings', 'systems', 'audit', 'sessions', 'effectiveAccess'].every(key => !body[key] || Array.isArray(body[key]) && body[key].length === 0);
  if (section === 'permissions') return validDictionary(body);
  if (['access', 'sessions'].includes(section) && (!validId(query.userId) || body.targetUserId !== query.userId)) return false;
  const rows = body[collectionKey(section)];
  if (section === 'audit' && query.auditScope === 'instance' && Array.isArray(rows) && rows.some(row => row.projectId !== '')) return false;
  if (!Array.isArray(rows) || rows.length > limit || section === 'memberCandidate' && rows.length > 1 || rows.some(row => !validateRecord(section, row, projectId, query.userId))) return false;
  if(section==='audit'&&rows.some(row=>query.category&&!row.categories?.includes(query.category)||query.level&&!matchesAuditLevel(row,query.level)))return false;
  if (section === 'memberCandidate' && body.targetUserId !== (rows[0]?.userId || '')) return false;
  const ids = rows.map(row => recordId(section, row));
  if (section === 'audit' && (!validUnsigned(body.throughAuditId) || (after && (!validUnsigned(after) || BigInt(after) > BigInt(body.throughAuditId))) || ids.some((id, index) => BigInt(id) > BigInt(body.throughAuditId) || (index > 0 && (query.order === 'desc' ? BigInt(id) >= BigInt(ids[index - 1]) : BigInt(id) <= BigInt(ids[index - 1]))) || (after && (query.order === 'desc' ? BigInt(id) >= BigInt(after) : BigInt(id) <= BigInt(after)))))) return false;
  if (new Set(ids).size !== ids.length || typeof body.nextAfter !== 'string' || (body.nextAfter && (!validId(body.nextAfter) || !rows.length || body.nextAfter !== ids.at(-1) || body.nextAfter === after))) return false;
  return !body.permissions || validPermissions(body.permissions);
}
export function freshEntity(section, projectId, id = globalThis.crypto.randomUUID()) {
  if (section === 'users') return {userId: id, username: '', displayName: '', enabled: true};
  if (section === 'roles') return {roleId: id, name: '', permissions: [], delegablePermissions: [], enabled: true};
  if (section === 'bindings') return {bindingId: id, subjectType: 'human_user', subjectId: '', roleId: '', scopeType: 'project', scopeId: projectId, scopeMatchPolicy: 'exact_v1', validFrom: '', validUntil: '', enabled: true};
  return {systemId: id, displayName: '', nodeId: '', channelId: '', peerIdentity: '', trustMode: 'unverified', enabled: false};
}
export function entityPayload(section, value) {
  return Object.fromEntries(Object.keys(freshEntity(section, value.projectId || '', 'placeholder')).map(key => [key, key === 'delegablePermissions' ? value[key] || [] : key === 'scopeMatchPolicy' ? value[key] || 'exact_v1' : value[key]]));
}
export function validatePassword(password, minimum = 15) {
  if (!Number.isInteger(minimum) || minimum < 15 || minimum > 128) minimum = 15;
  return typeof password === 'string' && [...password].length >= minimum && [...password].length <= 1024 ? '' : `口令须为 ${minimum}～1024 个字符。`;
}
export function validateMutation(section, value, projectId, password, create) {
  const id = recordId(section, value);
  if (!validId(id)) return '对象 ID 无效。';
  if (section === 'users') {
    if (!validText(value.username, 128) || !value.username.trim() || !validText(value.displayName) || !value.displayName.trim()) return '请填写有效的用户名与显示名称。';
    if (create && validatePassword(password)) return validatePassword(password);
  } else if (section === 'roles') {
    if (!validText(value.name, 128) || !value.name.trim() || !validPermissions(value.permissions) || !value.permissions.length || !validPermissions(value.delegablePermissions || [])) return '请填写不超过 128 字符的角色名称，并至少选择一项有效动作。';
  } else if (section === 'bindings') {
    if (!Object.hasOwn(subjectNames, value.subjectType) || !validId(value.subjectId) || !validId(value.roleId) || !Object.hasOwn(scopeNames, value.scopeType) || !validScopeId(value.scopeId) || value.scopeType === 'project' && value.scopeId !== projectId) return '请填写主体、角色和当前工程中的数据范围。';
    if (!['exact_v1', 'descendant_read_v1'].includes(value.scopeMatchPolicy || 'exact_v1') || value.scopeMatchPolicy === 'descendant_read_v1' && !['station', 'area', 'equipment'].includes(value.scopeType)) return '祖先只读仅适用于站点、区域或设备范围。';
    if (!optionalTime(value.validFrom) || !optionalTime(value.validUntil) || value.validFrom && value.validUntil && Date.parse(value.validFrom) >= Date.parse(value.validUntil)) return '生效时间须早于失效时间，并使用 UTC 时间。';
  } else if (section === 'systems') {
    if (!validText(value.displayName) || !value.displayName.trim() || value.nodeId && !validId(value.nodeId) || value.channelId && !validId(value.channelId) || !validText(value.peerIdentity, 512) || !['unverified', 'certificate_fingerprint', 'internal_rules'].includes(value.trustMode)) return '请填写有效的系统名称、节点、通道与身份信息。';
    if(value.trustMode==='internal_rules'&&(value.nodeId||value.channelId||value.peerIdentity!=='scada.rules'))return '内部规则主体使用 scada.rules，不关联外部节点或通道。';
    if (value.trustMode === 'certificate_fingerprint' && !/^[0-9a-fA-F]{64}$/.test(value.peerIdentity)) return '证书指纹须为 64 位十六进制 SHA-256。';
    if (create && value.enabled) return '新系统主体须先停用登记，核对后再编辑启用。';
  }
  return typeof value.enabled === 'boolean' ? '' : '状态无效。';
}
export function toUtc(local, offset = '+08:00') {
  if (!local) return '';
  if (!['+08:00', 'Z'].includes(offset) || !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}(?::\d{2})?$/.test(local)) throw new Error('时间格式无效。');
  const millis = Date.parse(local + offset);
  if (!Number.isFinite(millis)) throw new Error('时间格式无效。');
  if (fromUtc(new Date(millis).toISOString(), offset) !== (local.length === 16 ? local + ':00' : local)) throw new Error('日期或时间不存在。');
  return new Date(millis).toISOString();
}
export function fromUtc(utc, offset = '+08:00') {
  if (!utc) return '';
  return new Date(Date.parse(utc) + (offset === '+08:00' ? 8 * 3600000 : 0)).toISOString().slice(0, 19);
}
export function defaultAuditFilters(now = Date.now()) {
  return {category:'',level:'',auditScope: 'project', offset: '+08:00', from: fromUtc(new Date(now - 86400000).toISOString()), until: fromUtc(new Date(now).toISOString()), actorId: '', action: '', outcome: '', subjectId: '', relatedUserId: '', moduleId: '', requestId: '', taskId: '', commandId: '', reasonCode: '',sourceId:'',configRevision:''};
}
export function auditQuery(filters) {
  if (filters.auditScope && !['project', 'instance'].includes(filters.auditScope)) throw new Error('日志范围无效。');
  if(filters.category&&!Object.hasOwn(auditCategoryNames,filters.category)||filters.level&&!validAuditLevelFilter(filters.level))throw new Error('日志分类或等级无效。');
  const fromUtc = toUtc(filters.from, filters.offset), untilUtc = toUtc(filters.until, filters.offset);
  if (fromUtc && untilUtc && Date.parse(fromUtc) >= Date.parse(untilUtc)) throw new Error('开始须早于结束。');
  for (const key of ['actorId', 'subjectId', 'relatedUserId', 'moduleId']) if (filters[key] && !validId(filters[key])) throw new Error('主体 ID 格式无效。');
  for (const key of ['action', 'outcome', 'requestId', 'taskId', 'commandId', 'reasonCode','sourceId','configRevision']) if (filters[key] && !validText(filters[key], 128)) throw new Error('审计筛选条件无效。');
  return {...(filters.auditScope === 'instance' ? {auditScope: 'instance'} : {}), ...(fromUtc ? {fromUtc} : {}), ...(untilUtc ? {untilUtc} : {}), ...Object.fromEntries(['category','level','actorId', 'action', 'outcome', 'subjectId', 'relatedUserId', 'moduleId', 'requestId', 'taskId', 'commandId', 'reasonCode','sourceId','configRevision'].filter(key => filters[key]).map(key => [key, filters[key]]))};
}
export function auditCsv(rows) {
  const escape = value => {
    const raw = String(value ?? '');
    return '"' + (/^[\s]*[=+\-@]/.test(raw) ? "'" + raw : raw).replaceAll('"', '""') + '"';
  };
  return '\ufeff' + [['审计 ID', '工程 ID', 'UTC 时间', '操作人 ID', '动作', '对象类型', '对象 ID', '结果', '模块', '稳定审计标识', '请求 ID', '会话 ID', '来源 ID', '原因码', '任务 ID', '命令 ID', '配置版本', '授权版本', '载荷 SHA-256', '分类', '等级', '详情'], ...rows.map(row => [row.auditId, row.projectId, row.occurredAt, row.actorId, row.action, row.subjectType, row.subjectId, row.outcome, row.moduleId, row.stableId, ...auditContextKeys.map(key => row.context?.[key]), row.payloadSha256,(row.categories||[]).map(k=>auditCategoryNames[k]).join('、'),auditLevelNames[row.level]||'',JSON.stringify(row.details)])].map(row => row.map(escape).join(',')).join('\r\n');
}
