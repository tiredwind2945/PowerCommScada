import {validateArchivedAudit} from './archived-audit.mjs';
import {auditCategoryNames,auditLevelNames} from './audit-categories.mjs';
import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId, validVersion, validUnsigned, validText, validatePassword, validatePage, validateMutation, entityPayload, recordId, collectionKey} from './model.mjs';
const operations = {users: ['createUser', 'updateUser', 'user'], roles: ['createRole', 'updateRole', 'role'], bindings: ['createBinding', 'updateBinding', 'binding'], systems: ['createSystem', 'updateSystem', 'system']};
const endpoint = '/api/v1/iam/administration';
const fail = message => {throw new ScadaApiError(502, message);};
export function createIdentityClient(context, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  const archiveRequest=createScadaRequester(fetcher,{timeoutMs:65000});
  let passwordMinimum = 15;
  function scope() {if (!validId(context.projectId)) throw new ScadaApiError(400, '请先选择获授权工程。');}
  function protect() {scope(); if (!context.csrfToken) throw new ScadaApiError(401, '会话保护信息缺失，请重新登录。');}
  const post = (payload, signal) => {protect(); return request(endpoint, {method: 'POST', signal, headers: {'Content-Type': 'application/json', 'X-CSRF-Token': context.csrfToken}, body: JSON.stringify({schemaVersion: 1, projectId: context.projectId, ...payload})});};
  const client = {
    async list(section, {after = '', limit = 50, ...filters} = {}, signal) {
      scope();
      if (!['users', 'roles', 'bindings', 'systems', 'audit', 'permissions', 'sessions', 'access', 'capabilities', 'memberCandidate'].includes(section) || after && !validId(after) || !Number.isInteger(limit) || limit < 1 || limit > 50) throw new ScadaApiError(400, '查询范围或分页参数无效。');
      if (section === 'audit' && (after && !validUnsigned(after) || Object.hasOwn(filters, 'throughAuditId') && (!validUnsigned(filters.throughAuditId) || after && BigInt(after) > BigInt(filters.throughAuditId)) || after && !Object.hasOwn(filters, 'throughAuditId'))) throw new ScadaApiError(400, '审计分页序号或查询高水位无效。');
      const keys = section === 'audit' ? ['category','level','auditScope', 'order', 'fromUtc', 'untilUtc', 'actorId', 'action', 'outcome', 'subjectId', 'export', 'throughAuditId', 'relatedUserId', 'moduleId', 'requestId', 'taskId', 'commandId', 'reasonCode','sourceId','configRevision'] : section === 'users' ? ['search', 'userStatus'] : ['sessions', 'access', 'bindings'].includes(section) ? ['userId'] : section === 'memberCandidate' ? ['username'] : [];
      if (Object.keys(filters).some(key => !keys.includes(key))) throw new ScadaApiError(400, '查询筛选参数无效。');
      if (['sessions', 'access'].includes(section) && !validId(filters.userId) || filters.userId && !validId(filters.userId)) throw new ScadaApiError(400, '账号范围无效。');
      if (section === 'users' && (filters.search !== undefined && !validText(filters.search, 128) || filters.userStatus && !['all', 'enabled', 'disabled', 'unassigned'].includes(filters.userStatus))) throw new ScadaApiError(400, '账号查询条件无效。');
      if (section === 'memberCandidate' && (!validText(filters.username, 128) || !filters.username.trim() || after)) throw new ScadaApiError(400, '请填写精确用户名；候选查询不支持分页。');
      if(section==='audit'&&(filters.category!==undefined&&!Object.hasOwn(auditCategoryNames,filters.category)||filters.level!==undefined&&!Object.hasOwn(auditLevelNames,filters.level)))throw new ScadaApiError(400,'日志分类或等级无效。');
      if (section === 'audit' && filters.auditScope !== undefined && !['project', 'instance'].includes(filters.auditScope)) throw new ScadaApiError(400, '日志范围无效。');
      if (section === 'audit' && filters.order !== undefined && !['asc', 'desc'].includes(filters.order)) throw new ScadaApiError(400, '审计排序参数无效。');
      const query = new URLSearchParams({schemaVersion: '1', projectId: context.projectId, section, ...(section === 'memberCandidate' ? {} : {limit: String(limit), ...(after ? {after} : {})}), ...filters});
      const body = await request(`${endpoint}?${query}`, {signal});
      if (!validatePage(body, section, context.projectId, after, limit, filters)) fail('身份管理响应的范围、版本或内容未通过校验，请重新读取。');
      if (section === 'audit' && Object.hasOwn(filters, 'throughAuditId') && body.throughAuditId !== filters.throughAuditId) fail('审计查询高水位发生变化，请重新读取。');
      if (body.minimumPasswordCharacters) passwordMinimum = body.minimumPasswordCharacters;
      return body;
    },
    async archivedAudit(receipt,auditScope,signal){
      scope();
      if(!validVersion(receipt?.auditId)||receipt.action!=='audit.retention.record'||receipt.moduleId!=='audit.retention'
        ||!['project','instance'].includes(auditScope)||(auditScope==='instance'?receipt.projectId!=='':receipt.projectId!==context.projectId))throw new ScadaApiError(400,'归档回执或日志范围无效。');
      const query=new URLSearchParams({schemaVersion:'1',projectId:context.projectId,auditScope,receiptAuditId:receipt.auditId});
      let body;
      try{body=await archiveRequest(`/api/v1/iam/audit-archive?${query}`,{signal});}
      catch(error){if(error.status===0)throw new ScadaApiError(0,'归档原文读取未完成，请重试。');throw error;}
      if(!validateArchivedAudit(body,receipt,context.projectId,auditScope))fail('归档原文与所选回执不一致，请重新读取核验。');
      return body;
    },
    async all(section, filters = {}, signal, maxPages = 20) {
      if (!['users', 'roles', 'bindings', 'systems', 'sessions', 'access'].includes(section) || !Number.isInteger(maxPages) || maxPages < 1 || maxPages > 100) throw new ScadaApiError(400, '候选查询范围无效。');
      const rows = [], ids = new Set(); let after = '', latest;
      for (let page = 0; page < maxPages; page++) {
        latest = await client.list(section, {...filters, after}, signal);
        for (const row of latest[collectionKey(section)]) {
          const id = recordId(section, row); if (ids.has(id)) fail('候选目录分页重复，请重新读取。'); ids.add(id); rows.push(row);
        }
        after = latest.nextAfter; if (!after) break;
      }
      return {...latest, [collectionKey(section)]: rows, truncated: !!after};
    },
    async save(section, value, {expectedRowVersion = '', password = ''} = {}, signal) {
      protect(); const operation = operations[section];
      if (!operation || expectedRowVersion && !validVersion(expectedRowVersion)) throw new ScadaApiError(400, '保存对象或并发版本无效。');
      const error = section === 'users' && !expectedRowVersion && validatePassword(password, passwordMinimum) || validateMutation(section, value, context.projectId, password, !expectedRowVersion);
      if (error) throw new ScadaApiError(400, error);
      const payload = {operation: operation[expectedRowVersion ? 1 : 0], [operation[2]]: entityPayload(section, value), ...(expectedRowVersion ? {expectedRowVersion} : {}), ...(section === 'users' && !expectedRowVersion ? {password} : {})};
      const body = await post(payload, signal);
      if (!validatePage(body, section, context.projectId) || body[section].length !== 1 || recordId(section, body[section][0]) !== recordId(section, value)) fail('保存结果缺少匹配凭证；结果待核验，请按对象 ID 重新读取。');
      if (expectedRowVersion && BigInt(body[section][0].rowVersion) <= BigInt(expectedRowVersion)) fail('保存结果没有推进并发版本；结果待核验，请按对象 ID 重新读取。');
      if (body.minimumPasswordCharacters) passwordMinimum = body.minimumPasswordCharacters;
      return body;
    },
    async accountOperation(operation, user, {password = '', session} = {}, signal) {
      protect();
      if (!['resetPassword', 'revokeSession', 'addProjectMember', 'removeProjectMember'].includes(operation) || !validId(user?.userId) || !validVersion(user?.rowVersion)) throw new ScadaApiError(400, '账号操作范围或版本无效。');
      if (operation === 'resetPassword' && validatePassword(password, passwordMinimum)) throw new ScadaApiError(400, validatePassword(password, passwordMinimum));
      if (operation === 'revokeSession' && (!session || session.userId !== user.userId || !validId(session.sessionId) || !validVersion(session.rowVersion) || session.currentSession || session.revokedAt)) throw new ScadaApiError(400, '会话无效或已退出；当前会话请使用退出登录。');
      const expectedRowVersion = operation === 'revokeSession' ? session.rowVersion : user.rowVersion;
      const body = await post({operation, targetUserId: user.userId, expectedRowVersion, ...(operation === 'resetPassword' ? {password} : {}), ...(operation === 'revokeSession' ? {sessionId: session.sessionId} : {})}, signal);
      if (body.targetUserId !== user.userId) fail('账号操作结果与目标不匹配；结果待核验。');
      if (operation === 'revokeSession') {
        if (!validatePage(body, 'sessions', context.projectId, '', 50, {userId: user.userId}) || body.sessions.length !== 1 || body.sessions[0].sessionId !== session.sessionId || !body.sessions[0].revokedAt || BigInt(body.sessions[0].rowVersion) <= BigInt(expectedRowVersion)) fail('会话退出结果待核验，请重新读取原会话。');
      } else {
        if (!validatePage(body, 'users', context.projectId) || body.users.length !== 1 || body.users[0].userId !== user.userId || BigInt(body.users[0].rowVersion) <= BigInt(expectedRowVersion)) fail('账号操作结果待核验，请按原账号重新读取。');
      }
      if (body.minimumPasswordCharacters) passwordMinimum = body.minimumPasswordCharacters;
      return body;
    }
  };
  return client;
}
