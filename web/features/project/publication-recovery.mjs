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
