export function singlePageView(view, business) {
  return business === 'forward' && view === 'publication' ? 'publication' : 'setup';
}

export function publicationPresentation(flow, {view, showOriginal, showCompleted} = {}) {
  const visible = !['idle','restoring','restore_error'].includes(flow.phase)
    && (flow.phase !== 'pending' || !!showOriginal)
    && (flow.phase !== 'completed' || !!showCompleted);
  return {visible, focused:visible && (view === 'publication' || ['review','preparing','submitting','publishing','waiting','unknown'].includes(flow.phase)),
    title:flow.phase === 'review' ? '第 2 步：确认发布' : flow.phase === 'preparing' ? '正在检查配置' : '发布结果与进度',
    description:flow.phase === 'review' ? '配置已保存，尚未下发。核对下面的内容后，点击“确认发布”；需要修改时点击“返回修改配置”。'
      : flow.phase === 'preparing' ? '正在检查已保存的配置，请稍候。检查完成后仍需单独确认发布。'
      : '这里显示本次发布的结果。未成功时保留当前配置和任务，请按提示继续。'};
}

export function canReviewSavedForwardSetup({loaded, revisionId, dirty, receiverPending, planFields, uncertain, pending}) {
  return !!loaded && loaded.revisionId === revisionId && !!revisionId
    && (loaded.generationInputCurrent ?? loaded.generationCurrent) === true
    && loaded.forwardingSaved === true && !dirty && !receiverPending && !planFields && !uncertain && !pending;
}
