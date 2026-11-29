export function singlePageView(view, business) {
  return ['forward','auxiliary','central'].includes(business) && ['publication', 'forwarding'].includes(view) ? view : 'setup';
}

export function publicationPresentation(flow, {view, showOriginal, showCompleted} = {}) {
  const visible = !['idle','restoring','restore_error'].includes(flow.phase)
    && (flow.phase !== 'pending' || !!showOriginal)
    && (flow.phase !== 'completed' || !!showCompleted);
  return {visible, focused:visible && (view === 'publication' || ['review','preparing','submitting','publishing','waiting','unknown'].includes(flow.phase)),
    title:flow.phase === 'review' ? '配置检查通过' : flow.phase === 'preparing' ? '正在检查配置' : '发布结果与进度',
    description:flow.phase === 'review' ? '配置检查通过，正在发布。'
      : flow.phase === 'preparing' ? '正在检查已保存配置，通过后自动发布。'
      : '这里显示本次发布的结果。未成功时保留当前配置和任务，请按提示继续。'};
}

export function publicationVersions({draftRevisionId, activeRevisionId, hasDrafts, task, batch} = {}) {
  let applied = '未核验';
  if (batch) {
    const confirmed = batch.nodes.filter(node => node.appliedProof?.configRevision);
    if (batch.nodes.length === 1 && confirmed.length === 1)
      applied = `${confirmed[0].nodeId} · ${confirmed[0].appliedProof.configRevision}`;
    else if (confirmed.length) applied = `${confirmed.length} / ${batch.nodes.length} 个节点已有应用回执`;
  } else if (task?.status === 'completed' || task?.status === 'node_applied_pending_commit') {
    applied = `${task.nodeId} · ${task.revisionId}${task.status === 'node_applied_pending_commit' ? '（待中心确认）' : ''}`;
  }
  return {draft:draftRevisionId || (hasDrafts ? '已有保存版本，未选择' : '未选择'),
    published:activeRevisionId || '尚未发布', applied};
}

export function canReviewSavedForwardSetup({loaded, revisionId, dirty, receiverPending, planFields, uncertain, pending, forwardingRequired = true}) {
  return !!loaded && loaded.revisionId === revisionId && !!revisionId
    && (loaded.generationInputCurrent ?? loaded.generationCurrent) === true
    && (!forwardingRequired || loaded.forwardingSaved === true) && !dirty && !receiverPending && !planFields && !uncertain && !pending;
}
