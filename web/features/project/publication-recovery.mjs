import {clearPublicationCache, publicationCacheKey, readPublicationCache, rememberPublicationCache} from './publication-cache.mjs';
import {withPendingWriteLock} from './pending-write.mjs';

// UI recovery never grants a server permission or retries a write.
export const publicationDeniedMessage = '当前账号没有查询或执行发布任务的权限。仍可按已有权限编辑配置；保存并生效请联系有权限的人员。';
export function publicationRestoreDenied(error, {dispatchAttempted = false} = {}) {
  return !dispatchAttempted && error?.status === 403 && error.code === 'PUBLICATION_ACCESS_DENIED';
}

export function publicationEditingLocked(flow) {
  return ['cancelling', 'restoring', 'restore_error', 'preparing', 'review', 'submitting', 'publishing', 'waiting', 'unknown'].includes(flow.phase);
}

// These responses are emitted before this request can start a coordinator.
// Busy/conflict, generic 5xx and transport failures are deliberately excluded.
export function publicationDispatchRejected(error) {
  return error?.status === 409 && ['PUBLICATION_NODE_OFFLINE','PUBLICATION_NODE_RECOVERING'].includes(error.code)
    || error?.status === 400 && error.code === 'PUBLICATION_DISPATCH_INVALID'
    || error?.status === 403 && ['AUTH_ORIGIN_REJECTED','AUTH_CSRF_REJECTED','PUBLICATION_ACCESS_DENIED'].includes(error.code);
}

// Call only after a fresh, identity-validated task query returns pending.
export function pendingPublicationState({dispatchAttempted, dispatchRejection, dispatchFailure}) {
  if (publicationDispatchRejected(dispatchRejection)) return {
    phase:'pending', dispatchAttempted:false,
    message:dispatchRejection.code === 'PUBLICATION_NODE_OFFLINE'
      ? '执行节点离线，本次发布未受理。请启动该节点的采集转发服务，并恢复与平台的连接，再点击“重新检查节点状态”。已保存的配置无需重做。'
      : dispatchRejection.code === 'PUBLICATION_NODE_RECOVERING'
        ? '节点正在恢复当前采集数据，尚未满足发布条件，本次未下发。请检查采集通道连接及点位首值，恢复后重新检查节点状态；已保存的配置无需重做。'
        : `${dispatchFailure || '本次发布未受理。'} 原任务已核实尚未下发，可继续编辑；排除原因后点击发布。`,
  };
  if (dispatchAttempted && dispatchFailure) return {
    phase:'waiting', dispatchAttempted:true,
    message:`${dispatchFailure} 原任务仍为待授权，但此前下发结果尚未查明；请查询原任务，不会自动重发。`,
  };
  return {phase:dispatchAttempted ? 'publishing' : 'pending', dispatchAttempted:!!dispatchAttempted,
    message:dispatchAttempted ? '发布请求已受理，正在查询任务进度；系统不会重复下发。'
      : '原任务尚未下发。点击“保存并生效”即可继续，完成后自动进入实时数据。'};
}

function configurationFailure(error) {
  if (error?.stale || /^(SCOPE_|EQUIPMENT_SCOPE_)/.test(error?.code || '')) return false;
  return error?.configurationIssue === true || error?.stalePending === true || [400, 404, 409, 422].includes(error?.status);
}

export async function resolvePublicationReviewFailure({error, task, dispatchAttempted, query}) {
  if (dispatchAttempted || !configurationFailure(error)) return {kind:'waiting', error};
  try {
    // The task may have been dispatched by another session while we read the
    // draft. Never release the edit lock based on an old pending snapshot.
    const verified = await query(task);
    if (['projectId','publicationId','revisionId','nodeId'].some(key => !task?.[key] || verified?.[key] !== task[key]))
      return {kind:'waiting', error};
    return {kind:verified.status === 'pending_authorization' ? 'editable' : 'task', task:verified, error};
  } catch (lookup) {return {kind:'waiting', error:lookup};}
}

export const publicationStatusNames = Object.freeze({
  pending_authorization: '待授权', preparing: '准备中', prepared: '已准备',
  activating: '激活中', node_applied_pending_commit: '节点已应用，待确认',
  completed: '已完成', rejected: '已拒绝', failed: '失败',
  actual_unknown: '节点实际状态未知', expired: '已过期',
});

export function createPublicationState(generation = 0) {
  return {phase:'idle', inline:false, inputProgress:null, runtimeTarget:null, startedAt:0, generation,
    message:'', nodes:[], nodeId:'', review:null, task:null, client:null, relatedPublicationId:'',
    dispatchAttempted:false, pollTimer:null, polls:0, pollFailures:0, querying:false};
}

export function publicationRecoveryStatus(flow) {
  if ((!flow.task || flow.phase === 'completed') && !flow.publishDenied && !['restoring','restore_error'].includes(flow.phase)) return null;
  const task = flow.task;
  return {publicationId:task?.publicationId, revisionId:task?.revisionId, nodeId:task?.nodeId,
    message:flow.publishDenied ? publicationDeniedMessage : flow.message, phase:flow.publishDenied ? 'read_denied' : flow.phase,
    nodeOffline:!!flow.nodeOffline, status:publicationStatusNames[task?.status] || '待核验',
    canCancel:task?.status === 'pending_authorization' && !flow.dispatchAttempted && !flow.publishDenied
      && (flow.phase === 'review' || !publicationEditingLocked(flow))};
}

const taskIdentity = ['publicationId', 'revisionId', 'nodeId'];
const sameTask = (left, right) => !!left && !!right && taskIdentity.every(key => left[key] === right[key]);
const finishedTask = status => ['completed', 'failed', 'rejected', 'expired'].includes(status);
const readTask = (client, reference) => typeof reference === 'string' ? client.queryById(reference) : client.query(reference);

/** Owns single-node task reads, explicit actions and recovery for the current engineering scope. */
export function createPublicationRecovery({scope, createClient, hasPartitionTask, onChange, onTask, onError, onSessionExpired}) {
  function stop(flow = scope().flow) {
    clearTimeout(flow.pollTimer);
    flow.pollTimer = null;
  }

  function remember(task, flow = scope().flow, replaceAttempted = false) {
    const {actor} = scope();
    if (!actor) return;
    const cached = readPublicationCache(actor, task.projectId);
    const tracked = sameTask(flow.task, task);
    const dispatchAttempted = tracked && flow.dispatchAttempted === true;
    if (cached?.dispatchAttempted && !replaceAttempted
        && (!sameTask(cached, task) || (!dispatchAttempted && !publicationDispatchRejected(flow.dispatchRejection)))) return;
    rememberPublicationCache(actor, task.projectId, {publicationId:task.publicationId, revisionId:task.revisionId, nodeId:task.nodeId,
      dispatchAttempted, autoRuntime:tracked && flow.enterRuntimeOnComplete === true,
      runtimeTarget:flow.runtimeTarget, inline:flow.inline === true, dispatchFailure:flow.dispatchFailure || '', dispatchRejection:flow.dispatchRejection || null});
  }

  function restoreHint(flow, task, cached) {
    flow.dispatchAttempted = sameTask(flow.task, task) && !!flow.dispatchAttempted
      || sameTask(cached, task) && cached.dispatchAttempted === true;
    if (!sameTask(cached, task)) return;
    flow.enterRuntimeOnComplete = flow.dispatchAttempted && cached.autoRuntime === true;
    flow.inline = cached.inline === true;
    flow.runtimeTarget = null;
    if (/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(cached.runtimeTarget?.channelId || '')
        && (!cached.runtimeTarget.nodeId || cached.runtimeTarget.nodeId === task.nodeId))
      flow.runtimeTarget = {channelId:cached.runtimeTarget.channelId, nodeId:task.nodeId};
    flow.dispatchFailure = typeof cached.dispatchFailure === 'string' ? cached.dispatchFailure : '';
    flow.dispatchRejection = publicationDispatchRejected(cached.dispatchRejection) ? cached.dispatchRejection : null;
  }

  function apply(task) {
    const {actor, projectId, flow, activeRevisionId} = scope();
    if (task.projectId !== projectId) return;
    flow.task = task;
    flow.nodeId = task.nodeId;
    flow.nodes = [task.nodeId];
    const status = publicationStatusNames[task.status] || task.status;
    flow.message = `发布状态：${status}`;
    if (task.status === 'expired') {
      Object.assign(flow, {task:null, review:null, phase:'idle', dispatchAttempted:false, enterRuntimeOnComplete:false,
        message:'未发布任务已取消，已保存配置保持不变。'});
      const cached = readPublicationCache(actor, projectId);
      if (sameTask(cached, task)) clearPublicationCache(actor, projectId);
    } else if (task.status === 'completed') {
      flow.phase = 'completed';
      flow.message = '发布完成，节点已确认此版本；设备连接和实时数据请在运行监控查看。';
    } else if (task.status === 'actual_unknown') {
      flow.phase = 'unknown';
      flow.message = '节点实际配置待核验。请确认节点与平台连接正常，再点击“核查节点状态”。核查只查询原任务，核验前保持配置锁定。';
    } else if (['failed','rejected'].includes(task.status)) {
      flow.enterRuntimeOnComplete = false;
      remember(task);
      flow.phase = 'error';
      const published = activeRevisionId ? '中心仍保留原已发布版本；节点实际状态请在运行监控核验。' : '工程尚未首次启用。';
      flow.message = `原任务 ${task.publicationId} 已结束：${status}。请检查采集地址、接收地址与节点连接，修正后点击发布。${published}`;
    } else if (task.status === 'pending_authorization') {
      Object.assign(flow, pendingPublicationState(flow));
      if (!flow.dispatchAttempted) flow.enterRuntimeOnComplete = false;
      flow.nodeOffline = ['PUBLICATION_NODE_OFFLINE','PUBLICATION_NODE_RECOVERING'].includes(flow.dispatchRejection?.code);
      remember(task);
    } else flow.phase = 'publishing';
    onTask(task, flow);
    onChange();
  }

  async function restore() {
    const {flow, actor, projectId, current} = scope();
    const retry = flow.phase === 'restore_error' || flow.publishDenied;
    if ((!retry && (flow.task || flow.restored)) || !['idle','restore_error'].includes(flow.phase) || !projectId || !actor || !current()) return;
    if (hasPartitionTask({actorUserId:actor, projectId})) {flow.restored = true; return;}
    const client = createClient();
    if (!client) return;
    let cached;
    flow.phase = 'restoring'; flow.message = '正在读取原发布任务状态…'; onChange();
    try {
      cached = readPublicationCache(actor, projectId);
      const original = retry && (cached?.dispatchAttempted ? cached : flow.task);
      const task = original ? await readTask(client, original) : await client.restoreTask(cached);
      if (!current()) return;
      if (!task && cached) {
        await withPendingWriteLock(publicationCacheKey(actor, projectId), () => {
          if (!current()) return;
          const latest = readPublicationCache(actor, projectId);
          if (!latest) return;
          if (JSON.stringify(latest) !== JSON.stringify(cached)) throw Error('原发布记录已变化，请重新读取。');
          clearPublicationCache(actor, projectId);
        });
        if (!current()) return;
      }
      Object.assign(flow, {client, publishDenied:false});
      if (!task) {Object.assign(flow, {restored:true, phase:'idle', message:''}); onChange(); return;}
      restoreHint(flow, task, cached);
      apply(task);
      flow.restored = true;
      if (flow.phase === 'publishing') void poll();
    } catch (error) {
      if (!current()) return;
      if (error.status === 401) {onSessionExpired(); return;}
      flow.publishDenied = publicationRestoreDenied(error, {dispatchAttempted:flow.dispatchAttempted || cached?.dispatchAttempted === true});
      flow.phase = flow.publishDenied ? 'idle' : 'restore_error';
      flow.message = flow.publishDenied ? publicationDeniedMessage : error.message || '原发布任务读取失败，请重新核验。';
      onChange();
    }
  }

  async function lookup(publicationId) {
    const {flow, current} = scope();
    const original = flow.task?.publicationId === publicationId ? flow.task : null;
    if (!current() || (original && flow.querying)) return;
    const client = createClient();
    if (!client) throw Error('发布组件暂时不可用。');
    if (original) {
      stop(flow);
      flow.querying = true;
    }
    try {
      const task = await readTask(client, original || publicationId);
      if (!current()) return;
      if (original && sameTask(flow.task, original)) {
        Object.assign(flow, {client, polls:0, pollFailures:0, startedAt:Date.now()});
        apply(task);
      }
      return task;
    } finally {
      if (original) {
        flow.querying = false;
        if (current() && flow.phase === 'publishing') void poll();
      }
    }
  }

  async function related() {
    const {flow, current} = scope();
    const publicationId = flow.relatedPublicationId;
    if (!publicationId || !flow.client || flow.querying || !current()) return;
    Object.assign(flow, {querying:true, phase:'waiting', message:'已有发布任务尚未结束，正在读取原任务状态。'});
    onChange();
    try {
      const task = await readTask(flow.client, publicationId);
      if (!current()) return;
      Object.assign(flow, {relatedPublicationId:'', review:null});
      remember(task);
      apply(task);
    } catch (error) {
      if (current() && onError(error, '原发布任务读取失败。'))
        flow.message = `原任务 ${publicationId} 尚未结束，但当前无法读取状态，请查询进度。`;
    } finally {
      flow.querying = false;
      if (current()) {
        onChange();
        if (flow.phase === 'publishing') void poll();
      }
    }
  }

  async function poll({restart = false} = {}) {
    const {flow, current} = scope();
    if (!flow.task || flow.querying || !current()) return;
    if (restart) {
      stop(flow);
      Object.assign(flow, {client:createClient() || flow.client, polls:0, pollFailures:0, startedAt:Date.now()});
    }
    if (!flow.client) return;
    if (flow.pollTimer !== null) return;
    flow.querying = true;
    ++flow.polls;
    const withinBudget = () => flow.polls < 900 && (!flow.startedAt || Date.now() - flow.startedAt < 30 * 60 * 1000);
    const schedule = delay => {flow.pollTimer = setTimeout(() => {flow.pollTimer = null; if (current()) void poll();}, delay);};
    try {
      const updated = await readTask(flow.client, flow.task);
      if (!current()) return;
      flow.pollFailures = 0;
      apply(updated);
      if (flow.phase === 'publishing') {
        if (withinBudget()) schedule(1000);
        else Object.assign(flow, {phase:'waiting', message:'任务仍在处理中，可在此继续查询原任务。'});
      }
    } catch (error) {
      if (!current() || error.stale) return;
      if (error.retryable === true && ++flow.pollFailures < 180 && withinBudget()) {
        Object.assign(flow, {phase:'publishing', message:'发布结果暂时无法读取，正在自动重新查询…'});
        schedule([1000, 2000, 5000][Math.min(flow.pollFailures - 1, 2)]);
      } else if (onError(error, '发布状态读取失败。')) {
        const reason = error.retryable ? '发布状态待核验，点击查询进度继续；不会重复下发。' : error.message || '发布状态读取失败，请查询原任务。';
        Object.assign(flow, {phase:'waiting', message:[flow.dispatchFailure, reason].filter(Boolean).join(' ')});
      }
    } finally {
      flow.querying = false;
      if (current()) onChange();
    }
  }

  async function submit({task, review, reconcile = false, manual = false, eligible = () => true}) {
    const {flow, actor, projectId, current} = scope();
    if (!actor || task?.projectId !== projectId || !current()
        || task?.status !== (reconcile ? 'actual_unknown' : 'pending_authorization')) return;
    const client = review ? flow.client : createClient();
    if (!client) return;
    const active = () => current() && eligible() && !flow.publishDenied && !flow.querying && flow.phase !== 'submitting';
    let pollAfter = false;
    try {
      await withPendingWriteLock(publicationCacheKey(actor, projectId), async () => {
        if (!active()) return;
        const cached = readPublicationCache(actor, projectId);
        const matching = sameTask(cached, task);
        if (cached?.publicationId === task.publicationId && !matching)
          throw Error('原任务的草稿或节点与当前记录不一致，请查询原任务。');
        let previous;
        if (cached?.dispatchAttempted && !matching) {
          previous = await readTask(client, cached);
          if (!active()) return;
        }
        if ((previous && !finishedTask(previous.status)) || (cached?.dispatchAttempted && matching && !reconcile
            && !publicationDispatchRejected(cached.dispatchRejection))) {
          const original = previous || task;
          restoreHint(flow, original, cached);
          Object.assign(flow, {task:original, client, manual, review:null, phase:'waiting',
            message:'原任务已经提交过下发，请查询原任务。'});
          if (previous) apply(previous);
          else onChange();
          pollAfter = !manual && flow.phase !== 'unknown';
          return;
        }
        stop(flow);
        if (manual) Object.assign(flow, {manual:true, inline:false, runtimeTarget:null, enterRuntimeOnComplete:false});
        else if (!reconcile) Object.assign(flow, {manual:false, enterRuntimeOnComplete:true});
        Object.assign(flow, {task, client, dispatchAttempted:true, dispatchFailure:'', dispatchRejection:null,
          nodeOffline:false, phase:'submitting', message:reconcile ? '正在核查节点实际配置…' : '正在受理发布…'});
        remember(task, flow, !!previous);
        onChange();
        try {
          if (reconcile) await client.reconcile(task);
          else if (review) await client.dispatch(review);
          else await client.dispatchTask(task);
          if (!current()) return;
          flow.phase = manual ? 'waiting' : 'publishing';
          flow.message = manual ? (reconcile ? '已受理核查，请查询原任务确认结果。' : '已受理派发，请查询原任务确认结果。')
            : '发布已受理，正在等待节点回执…';
          pollAfter = !manual;
        } catch (error) {
          if (!current() || !onError(error, '下发结果待核验。')) return;
          flow.dispatchFailure = error.message || '请求结果待核验。';
          flow.dispatchRejection = !reconcile && publicationDispatchRejected(error) ? {status:error.status, code:error.code} : null;
          flow.phase = manual ? 'waiting' : reconcile ? 'unknown' : 'publishing';
          flow.message = manual ? `${flow.dispatchFailure} 请查询原任务。`
            : reconcile ? flow.dispatchFailure : `${flow.dispatchFailure} 正在查询原任务；不会重复下发。`;
          remember(task);
          pollAfter = !manual && !reconcile;
        } finally {
          if (current()) {flow.review = null; onChange();}
        }
      });
    } catch (error) {
      if (current()) {
        if (error.status === 401) {onSessionExpired(); return;}
        if (error.stale) return;
        Object.assign(flow, {phase:'restore_error', message:error.message || '原任务需要核查，尚未发送新的下发请求。'});
        onChange();
      }
    }
    if (pollAfter && current()) await poll({restart:true});
  }

  function reconcile() {
    const {flow} = scope();
    return submit({task:flow.task, reconcile:true,
      eligible:() => flow.phase === 'unknown' && flow.task?.status === 'actual_unknown'});
  }

  return {apply, lookup, remember, restore, related, poll, submit, reconcile, stop};
}
