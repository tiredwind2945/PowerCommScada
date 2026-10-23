export function configurationResult(stage, {revision, message} = {}) {
  if (!['buffered', 'draftPersisted'].includes(stage)) throw new TypeError('Unknown configuration result stage');
  return {stage, revision: revision ?? null, message: message || (stage === 'buffered'
    ? '已写入编辑区，尚未保存或应用。' : '草稿已保存，尚未发布或应用。')};
}
