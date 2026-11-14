export function singlePageView(view, business) {
  return ['forward','auxiliary','central'].includes(business) && ['publication', 'forwarding'].includes(view) ? view : 'setup';
}

export function publicationPresentation(flow, {view, showOriginal, showCompleted} = {}) {
  const visible = !['idle','restoring','restore_error'].includes(flow.phase)
    && (flow.phase !== 'pending' || !!showOriginal)
    && (flow.phase !== 'completed' || !!showCompleted);
  return {visible, focused:visible && (view === 'publication' || ['review','preparing','submitting','publishing','waiting','unknown'].includes(flow.phase)),
    title:flow.phase === 'review' ? (flow.publishClick ? '正在发布' : '配置检查通过') : flow.phase === 'preparing' ? '正在检查配置' : '发布结果与进度',
    description:flow.phase === 'review' ? (flow.publishClick ? '检查通过，正在发布当前配置。' : '配置已保存，尚未下发。点击“发布”即可运行；需要修改时返回工程配置。')
      : flow.phase === 'preparing' ? '正在检查已保存的配置，通过后自动发布，请稍候。'
      : '这里显示本次发布的结果。未成功时保留当前配置和任务，请按提示继续。'};
}

export function canReviewSavedForwardSetup({loaded, revisionId, dirty, receiverPending, planFields, uncertain, pending, forwardingRequired = true}) {
  return !!loaded && loaded.revisionId === revisionId && !!revisionId
    && (loaded.generationInputCurrent ?? loaded.generationCurrent) === true
    && (!forwardingRequired || loaded.forwardingSaved === true) && !dirty && !receiverPending && !planFields && !uncertain && !pending;
}
