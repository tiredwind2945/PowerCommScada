const required = (condition, message) => {if (!condition) throw new Error(message);};
const digest = value => typeof value === 'string' && /^[a-f0-9]{64}$/.test(value);
const revision = value => typeof value === 'string' && /^[1-9][0-9]{0,18}$/.test(value);

export function beginQueueDisposition(action, scope, channelId = '') {
  required(['discardScope', 'quarantineHead'].includes(action), '请选择支持的补发处置动作。');
  required(scope && digest(scope.scope) && digest(scope.contentWatermark), '请重新读取完整的作用域和内容水位。');
  required(action !== 'discardScope' || !scope.active, '当前配置的补发记录不能整体丢弃。');
  required(action !== 'quarantineHead' || typeof channelId === 'string' && channelId.trim(), '请填写损坏队首的目标通道 ID。');
  return {action, scope: scope.scope, channelId, expectedWatermark: scope.contentWatermark,
    count: scope.count, bytes: scope.bytes, reason: '', confirmed: false};
}

export function queueDispositionRequest(form, activeScope, currentScope, pending = false) {
  required(form && !pending, '队列操作正在执行或未选择处置动作。');
  required(currentScope?.scope === form.scope && currentScope.contentWatermark === form.expectedWatermark,
    '队列内容已变化；请关闭处置表单并重新读取。');
  required(form.action !== 'discardScope' || form.scope !== activeScope, '选定配置已成为运行配置，不能丢弃其补发记录。');
  required(form.confirmed === true, '请核对处置范围并明确确认。');
  required(typeof form.reason === 'string' && form.reason.trim().length > 0 && [...form.reason.trim()].length <= 256
    && !/[\x00-\x1f\x7f]/.test(form.reason), '请输入不超过256字符且不含控制字符的处置原因。');
  return {action: form.action, scope: form.scope, expectedWatermark: form.expectedWatermark,
    reason: form.reason.trim(), confirm: true, ...(form.action === 'quarantineHead' ? {channelId: form.channelId} : {})};
}

export function queueRestoreRequest(preview, scope, baselineDraft, draftRevision, confirmed) {
  required(preview && revision(preview.revision) && digest(preview.forwardScope), '请先读取完整历史配置。');
  required(preview.forwardScope === scope, '历史配置与选定补发作用域不匹配，不能恢复。');
  required(revision(baselineDraft) && baselineDraft === draftRevision, '工程草稿已变化；请重新读取历史配置预览。');
  required(confirmed === true, '请明确确认将历史配置恢复为新草稿。');
  return {revision: preview.revision, expectedDraftRevision: baselineDraft, expectedScope: scope};
}
