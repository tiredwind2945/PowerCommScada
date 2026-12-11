import {createConfigurationJournal} from './configuration-journal.mjs';
import {recoverPublicationRead} from './publication-read.mjs';
import {invalidateChangedAuthority} from '../../shared/lifecycle/authority-events.mjs';
import {readMappingReview} from '../forwarding/forward-mapping-review.mjs';
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const versionPattern = /^[1-9][0-9]*$/;
const statuses = new Set(['pending_authorization', 'preparing', 'prepared', 'activating', 'node_applied_pending_commit', 'completed', 'rejected', 'failed', 'actual_unknown', 'expired']);
const temporaryStatuses = new Set([408, 429, 500, 502, 503, 504]);
export class EngineeringFlowError extends Error {
  constructor(message, status = 0, details = {}) {super(message); this.status = status; Object.assign(this, details);}
}
const validId = value => typeof value === 'string' && idPattern.test(value);
const validVersion = value => typeof value === 'string' && versionPattern.test(value) && value.length <= 20 && BigInt(value) <= 18446744073709551615n;
const validBase = value => value === null || validId(value);
function requireValid(condition) {if (!condition) throw new EngineeringFlowError('服务响应无法核验，请重新读取。', 502, {invalidEvidence:true});}

// This only orchestrates existing, separately authorized server operations.
// A review never dispatches, and uncertain writes are never replayed.
export function createEngineeringWorkflow({projectId, csrfToken, fetchImpl = fetch, isCurrent = () => true,
  makeId = prefix => prefix + '-' + crypto.randomUUID(), onProgress = () => {}, requestTimeoutMs = 120000, readAttempts = 8, recoveryWait,actorUserId='admin',journalOptions}) {
  requireValid(validId(projectId) && typeof csrfToken === 'string' && !!csrfToken);
  const journal=createConfigurationJournal({key:`powercomm.configuration:publication:${actorUserId}:${projectId}`,scope:`publication:${actorUserId}:${projectId}`,...journalOptions});
  const draftJournal=createConfigurationJournal({key:`powercomm.configuration:draft:${actorUserId}:${projectId}`,scope:`draft:${actorUserId}:${projectId}`,...journalOptions});
  const reviews = new WeakSet();
  const consumed = new WeakSet();
  function current() {if (!isCurrent()) throw new EngineeringFlowError('工程或会话已切换，本次操作已停止。', 0, {stale: true});}
  function progress(message) {current(); onProgress(message);}
  async function request(path, body, timeoutMs = requestTimeoutMs) {
    current();
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeoutMs);
    try {
      const response = await fetchImpl(path, {method: body ? 'POST' : 'GET', credentials: 'same-origin', cache: 'no-store',
        signal: controller.signal, ...(body ? {headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken}, body: JSON.stringify(body)} : {})});
      current();
      let payload;
      try {payload = await response.json();} catch (error) {throw new EngineeringFlowError('响应结果待核验，请重新读取。', response.ok ? 502 : response.status,
        {invalidEvidence:response.ok&&error?.name!=='AbortError',retryable: error?.name === 'AbortError' || (!response.ok && temporaryStatuses.has(response.status))});}
      current();
      if (!response.ok) invalidateChangedAuthority(payload?.code,{publicationRecovery:true});
      if (!response.ok) throw new EngineeringFlowError(payload?.message || (response.status === 409
        ? '配置或版本已变化，请重新读取并检查。' : response.status === 403 ? '当前没有执行此操作的权限。' : '操作未完成，请重新核验。'), response.status, {code: payload?.code, retryable: temporaryStatuses.has(response.status),
          ...(response.status === 409 && ['PUBLICATION_UNSETTLED_TASK', 'NODE_ARTIFACT_PUBLICATION_UNSETTLED'].includes(payload?.code) && validId(payload.relatedPublicationId)
            ? {relatedPublicationId: payload.relatedPublicationId} : {})});
      requireValid(payload?.schemaVersion === '1' && payload.projectId === projectId);
      return payload;
    } catch (error) {
      if (error instanceof EngineeringFlowError) throw error;
      throw new EngineeringFlowError('请求结果待核验，请重新读取；系统不会自动重复下发。', 0, {retryable: true});
    } finally {clearTimeout(timer);}
  }
  function get(path, parameters, attempts=readAttempts) {return recoverPublicationRead(()=>request(path + '?' + new URLSearchParams({projectId, ...parameters})), {current:isCurrent,attempts,wait:recoveryWait,onRetry:()=>progress('服务暂时繁忙，正在自动继续读取本次发布状态…')});}
  function readDirectory(path, parameters = {}) {
    return request(path + '?' + new URLSearchParams({projectId, ...parameters}), undefined, Math.min(requestTimeoutMs, 15000));
  }
  function post(path, fields) {return request(path, {schemaVersion: '1', projectId, ...fields});}
  function draftValid(draft, revisionId) {
    requireValid(draft.status === 'draft' && draft.revisionId === revisionId && validBase(draft.basedOnRevisionId)
      && validVersion(draft.rowVersion) && validVersion(draft.revisionNumber));
    return draft;
  }
  async function readDraft(revisionId) {requireValid(validId(revisionId)); return draftValid(await get('/api/v1/draft-revisions', {revisionId}), revisionId);}
  async function settleDraftCreation() {
    const pending=draftJournal.read();
    if(!pending)return;
    if(pending.action!=='create-draft'||!validId(pending.ref.revisionId)||!validBase(pending.ref.basedOnRevisionId))throw Error('原草稿创建记录无法核验。');
    const original=await readDraft(pending.ref.revisionId);
    requireValid(original.basedOnRevisionId===pending.ref.basedOnRevisionId);
    draftJournal.clear(pending);
  }
  async function listDrafts(beforeRevisionNumber) {
    if(draftJournal.read())await draftJournal.lock(settleDraftCreation);
    if (beforeRevisionNumber) requireValid(validVersion(beforeRevisionNumber));
    const payload = await readDirectory('/api/v1/draft-revisions/list', {limit:'50', ...(beforeRevisionNumber ? {beforeRevisionNumber} : {})});
    requireValid(validBase(payload.activeRevisionId) && validVersion(payload.projectRowVersion)
      && Array.isArray(payload.drafts) && payload.drafts.length <= 50
      && (payload.nextBeforeRevisionNumber === null || validVersion(payload.nextBeforeRevisionNumber)));
    let previous = beforeRevisionNumber;
    const known = new Set();
    for (const draft of payload.drafts) {
      requireValid(draft.schemaVersion === '1' && draft.projectId === projectId && validId(draft.revisionId)
        && draft.basedOnRevisionId === payload.activeRevisionId && typeof draft.changeNote === 'string'
        && typeof draft.updatedAtUtc === 'string' && Number.isFinite(Date.parse(draft.updatedAtUtc)) && /Z$/.test(draft.updatedAtUtc)
        && !known.has(draft.revisionId));
      draftValid(draft, draft.revisionId);
      if (previous) requireValid(BigInt(draft.revisionNumber) < BigInt(previous));
      previous = draft.revisionNumber; known.add(draft.revisionId);
    }
    requireValid(payload.nextBeforeRevisionNumber === null || (payload.drafts.length > 0 && payload.nextBeforeRevisionNumber === previous));
    return payload;
  }
  async function createDraft(project) {
    requireValid(project.projectId === projectId && validVersion(project.rowVersion)
      && validBase(project.activeRevisionId ?? null) && ['active', 'pending_activation'].includes(project.status));
    const revisionId = makeId('draft'); requireValid(validId(revisionId));
    const basedOnRevisionId = project.activeRevisionId ?? null;
    const draft=await draftJournal.lock(async()=>{
      await settleDraftCreation();
      current();const pending=draftJournal.begin('create-draft',{revisionId,basedOnRevisionId});let created;
      try{created=draftValid(await post('/api/v1/draft-revisions',{revisionId,expectedActiveRevisionId:basedOnRevisionId,expectedProjectRowVersion:project.rowVersion,changeNote:'工程配置修改'}),revisionId);}
      catch(error){
        if(!error.stale&&error.status>=400&&error.status<500&&error.status!==408){draftJournal.clear(pending);throw error;}
        if(error.stale)throw error;
        try{created=await readDraft(revisionId);}
        catch(lookup){throw new EngineeringFlowError('编辑版本创建结果待核验，请查询原草稿；不会重复创建。',lookup.status,{revisionId,stale:lookup.stale});}
      }
      requireValid(created.basedOnRevisionId===basedOnRevisionId);draftJournal.clear(pending);return created;
    });
    requireValid(draft.basedOnRevisionId === basedOnRevisionId);
    return draft;
  }
  async function targets(revisionId) {
    requireValid(validId(revisionId));
    const channels = []; const seen = new Set(); let cursor; let revisionRowVersion;
    do {
      const payload = await get('/api/v1/draft-channels/list', {revisionId, limit: '50', ...(cursor ? {afterChannelId: cursor} : {})});
      requireValid(payload.revisionId === revisionId && validVersion(payload.revisionRowVersion)
        && Array.isArray(payload.channels) && payload.channels.length <= 50
        && (payload.nextAfterChannelId === null || validId(payload.nextAfterChannelId)));
      if (revisionRowVersion && revisionRowVersion !== payload.revisionRowVersion) throw new EngineeringFlowError('配置在读取期间变化，请重新检查。', 409);
      revisionRowVersion = payload.revisionRowVersion;
      let previousChannelId = cursor || '';
      for (const channel of payload.channels) {
        requireValid(validId(channel.channelId) && validId(channel.nodeId) && typeof channel.enabled === 'boolean'
          && typeof channel.protocolId === 'string' && !seen.has(channel.channelId) && channel.channelId > previousChannelId);
        previousChannelId = channel.channelId;
        seen.add(channel.channelId); channels.push(channel);
      }
      requireValid(payload.nextAfterChannelId === null || (payload.channels.length > 0 && payload.nextAfterChannelId === previousChannelId));
      cursor = payload.nextAfterChannelId;
      if (channels.length > 256 || (cursor && channels.length >= 256)) throw new EngineeringFlowError('自动发布仅处理至多256个通道，请使用高级发布核验。', 422);
    } while (cursor);
    return {channels, revisionRowVersion, nodes: [...new Set(channels.filter(channel => channel.nodeId !== 'unassigned').map(channel => channel.nodeId))].sort()};
  }
  function taskValid(task, identity) {
    requireValid(task.publicationId === identity.publicationId && task.revisionId === identity.revisionId
      && task.nodeId === identity.nodeId && statuses.has(task.status) && typeof task.updatedAt === 'string');
    return task;
  }
  async function query(task) {
    requireValid(validId(task.publicationId) && validId(task.revisionId) && validId(task.nodeId));
    return taskValid(await get('/api/v1/publication-tasks', {publicationId: task.publicationId},1), task);
  }
  async function queryById(publicationId) {
    requireValid(validId(publicationId));
    const task = await get('/api/v1/publication-tasks', {publicationId});
    requireValid(task.publicationId === publicationId && validId(task.revisionId) && validId(task.nodeId));
    return taskValid(task, {publicationId, revisionId: task.revisionId, nodeId: task.nodeId});
  }
  async function currentTask() {
    let task;
    try {task = await readDirectory('/api/v1/publication-tasks');}
    catch (error) {if (error.status === 404 && error.code === 'PUBLICATION_TASK_NOT_FOUND') return null; throw error;}
    requireValid(validId(task.publicationId) && validId(task.revisionId) && validId(task.nodeId));
    return taskValid(task, task);
  }
  async function restoreTask(cached) {
    const record=journal.read();
    if(record){
      if(record.action!=='create'||record.ref.projectId!==projectId||!validId(record.ref.publicationId)||!validId(record.ref.revisionId)||!validId(record.ref.nodeId))throw Error('原发布任务身份无法核验。');
      const original=await query(record.ref);await journal.lock(()=>journal.clear(record));return original;
    }
    const task = await currentTask();
    if (task || !cached?.publicationId) return task;
    // Reinstallations can reuse the origin, user and project ID. The user may
    // have saved a new first draft before the old browser hint is checked.
    const drafts = await listDrafts();
    requireValid(drafts.activeRevisionId === null);
    const pristine = drafts.projectRowVersion === '1' && drafts.drafts.length === 0
      && drafts.nextBeforeRevisionNumber === null;
    if (!pristine) {
      requireValid(validId(cached.revisionId) && validId(cached.nodeId));
      try {return await query(cached);}
      catch (error) {if (error.status !== 404 || error.code !== 'PUBLICATION_TASK_NOT_FOUND') throw error;}
      let draftMissing = false;
      try {await readDraft(cached.revisionId);}
      catch (error) {
        if (error.status !== 404 || error.code !== 'DRAFT_REVISION_NOT_FOUND') throw error;
        draftMissing = true;
      }
      requireValid(draftMissing);
      const currentDrafts = await listDrafts();
      requireValid(currentDrafts.activeRevisionId === null && currentDrafts.projectRowVersion === drafts.projectRowVersion);
    }
    // Another session may have prepared a task while we checked the old hint.
    return currentTask();
  }
  async function reviewExisting(publicationId, {projectStatus, expectedActiveRevisionId, reviewForwarding = false}) {
    const task = await queryById(publicationId);
    if (task.status !== 'pending_authorization') throw new EngineeringFlowError('原任务状态已变化，请先查询原任务进度。', 409);
    const target = await targets(task.revisionId);
    return prepare({...target, revisionId:task.revisionId, nodeId:task.nodeId, projectStatus,
      expectedActiveRevisionId, reviewForwarding, existingTask:task});
  }
  async function prepare({revisionId, nodeId, channels, revisionRowVersion, projectStatus, expectedActiveRevisionId, runtimeModelBase64, reviewForwarding = false, existingTask = null}) {
    requireValid(validId(revisionId) && validId(nodeId) && Array.isArray(channels) && validVersion(revisionRowVersion)
      && validBase(expectedActiveRevisionId));
    const nodeChannels = channels.filter(channel => channel.nodeId === nodeId);
    if (!nodeChannels.length) throw new EngineeringFlowError('此编辑版本没有属于该节点的通道。', 422);
    if (!existingTask && !runtimeModelBase64 && nodeChannels.some(channel => !['iec104','iec61850'].includes(channel.protocolId)))
      throw new EngineeringFlowError('此节点包含高级协议，请在高级详情中选择完整运行模型后检查。', 422);
    const mappingReview = reviewForwarding ? await readMappingReview({projectId, revisionId, csrfToken}, revisionRowVersion, undefined, fetchImpl) : null;
    current();
    progress('正在检查配置并生成节点配置…');
    const artifact = await get('/api/v1/draft-artifacts', {revisionId, nodeId});
    requireValid(artifact.revisionId === revisionId && artifact.nodeId === nodeId && validVersion(artifact.revisionRowVersion)
      && (artifact.artifactRowVersion === '0' || validVersion(artifact.artifactRowVersion)) && typeof artifact.artifactCurrent === 'boolean');
    if (artifact.revisionRowVersion !== revisionRowVersion) throw new EngineeringFlowError('配置已变化，请重新检查。', 409);
    let artifactRowVersion = artifact.artifactRowVersion;
    if (existingTask && (!artifact.artifactCurrent || runtimeModelBase64
        || existingTask.sourceRowVersion !== revisionRowVersion || existingTask.artifactRowVersion !== artifactRowVersion))
      throw new EngineeringFlowError('原任务的配置来源已变化，请修正当前草稿后重新点击发布；原任务不会下发。', 409, {stalePending:true});
    if (!artifact.artifactCurrent || runtimeModelBase64) {
      const saved = await post('/api/v1/draft-artifacts', {revisionId, nodeId, expectedRevisionRowVersion: revisionRowVersion,
        expectedArtifactRowVersion: artifactRowVersion, ...(runtimeModelBase64 ? {runtimeModelBase64} : {})});
      requireValid(saved.revisionId === revisionId && saved.nodeId === nodeId && saved.sourceRowVersion === revisionRowVersion && validVersion(saved.artifactRowVersion));
      artifactRowVersion = saved.artifactRowVersion;
    }
    progress('正在核对发布版本与授权…');
    const source = await get('/api/v1/publication-sources', {revisionId, nodeId});
    requireValid(source.revisionId === revisionId && source.nodeId === nodeId && source.sourceRowVersion === revisionRowVersion
      && source.artifactRowVersion === artifactRowVersion && typeof source.activationRequired === 'boolean'
      && source.activationRequired === (projectStatus === 'pending_activation')
      && (source.activationRequired ? source.expectedActualRevision === null : validId(source.expectedActualRevision)));
    requireValid(source.nodeOnline === undefined || typeof source.nodeOnline === 'boolean');
    if (source.nodeOnline === false) throw new EngineeringFlowError(
      `执行节点 ${nodeId} 离线，暂不能发布。请启动该节点的采集转发服务，并恢复与平台的连接，再点击“重新检查节点连接”。已保存的配置无需重做。`,
      409, {code:'PUBLICATION_NODE_OFFLINE'});
    if (source.expectedActualRevision !== expectedActiveRevisionId)
      throw new EngineeringFlowError('工程已发布版本已变化，请重新读取工程并检查配置。', 409);
    const publicationId = existingTask?.publicationId || makeId('publish'); requireValid(validId(publicationId));
    const identity = {projectId, publicationId, revisionId, nodeId};
    const fields = {...identity, sourceRowVersion: source.sourceRowVersion, artifactRowVersion, expectedActualRevision: source.expectedActualRevision};
    let task;
    if (existingTask) {
      task = await query(existingTask);
      if (task.status !== 'pending_authorization' || task.rowVersion !== existingTask.rowVersion
          || task.sourceRowVersion !== source.sourceRowVersion || task.artifactRowVersion !== artifactRowVersion)
        throw new EngineeringFlowError('原任务状态或来源已变化，请查询原任务后重新核对。', 409);
    } else task=await journal.lock(async()=>{
      current();const record=journal.begin('create',identity);let created;
      try{created=taskValid(await post(source.activationRequired ? '/api/v1/activation-tasks' : '/api/v1/publication-tasks', fields), identity);}
      catch(error){
        if(!error.stale&&error.status>=400&&error.status<500){journal.clear(record);throw error;}
        if(error.stale)throw error;
        try{created=await recoverPublicationRead(()=>query(identity),{current:isCurrent,missing:true,attempts:readAttempts,wait:recoveryWait,onRetry:()=>progress('正在核验原发布任务的创建回执…')});}
        catch(lookup){throw new EngineeringFlowError('发布任务创建结果待核验，请查询原任务；系统不会重复创建或下发。',lookup.status,{task:identity,stale:lookup.stale});}
      }
      journal.clear(record);return created;
    });
    requireValid(task.status === 'pending_authorization' && task.expectedActualRevision === source.expectedActualRevision);
    const review = Object.freeze({task: Object.freeze(task), source: Object.freeze(source), channels: Object.freeze(structuredClone(nodeChannels)),
      revisionRowVersion, artifactRowVersion, mappingReview, activationRequired: source.activationRequired});
    reviews.add(review); progress('配置检查通过。');
    return review;
  }
  async function dispatch(review) {
    current();
    if (!reviews.has(review) || consumed.has(review)) throw new EngineeringFlowError('配置检查已过期，请重新点击发布。', 409);
    consumed.add(review);
    return dispatchTask(review.task);
  }
  async function dispatchTask(task) {
    requireValid(task.projectId === projectId && validId(task.publicationId) && validId(task.nodeId) && task.status === 'pending_authorization');
    const accepted = await post('/api/v1/publication-tasks/dispatch', {publicationId: task.publicationId, nodeId: task.nodeId});
    requireValid(accepted.accepted === true && accepted.publicationId === task.publicationId);
    return task;
  }
  async function cancel(task) {
    if (task.status !== 'pending_authorization') throw new EngineeringFlowError('任务已开始下发，不能取消。',409);
    try {
      const result=taskValid(await post('/api/v1/publication-tasks/cancel',{publicationId:task.publicationId,nodeId:task.nodeId}),task);
      requireValid(result.status==='expired');return result;
    } catch(error) {
      if(error.stale||![0,502,503].includes(error.status))throw error;
      const result=await query(task);
      if(result.status==='expired')return result;
      throw new EngineeringFlowError('取消结果待核验，请查询原任务；不会自动重试取消。',503,{task});
    }
  }
  async function reconcile(task) {
    if (task.status !== 'actual_unknown') throw new EngineeringFlowError('此状态不能执行节点实际配置核查。', 409);
    const accepted = await post('/api/v1/publication-tasks/reconcile', {publicationId: task.publicationId, nodeId: task.nodeId});
    requireValid(accepted.accepted === true && accepted.publicationId === task.publicationId);
  }
  return {artifactVersions:(revisionId,nodeId)=>get('/api/v1/draft-artifacts',{revisionId,nodeId}), listDrafts, readDraft, createDraft, targets, prepare, reviewExisting, currentTask, restoreTask, dispatch, dispatchTask, cancel, query, queryById, reconcile};
}
