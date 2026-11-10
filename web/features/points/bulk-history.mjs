import {defaultHistoryPolicy} from '../../shared/point-ui/model.mjs';

const policyFields = ['schemaVersion', 'onValueChange', 'onQualityChange', 'periodicMillis', 'maximumGapMillis', 'floatDeadband', 'inputSource'];
const samePolicy = (actual, expected) => expected === null ? actual === null : !!actual &&
  policyFields.every(key => (actual[key] ?? (key === 'inputSource' ? 'realtime' : null)) === expected[key]);

// Existing point writes retain their point-level authorization and CAS checks.
// A failed or unknown write is never retried, and later points are not sent.
export async function savePointHistory({client, revisionId, revisionRowVersion, points, enabled, signal, onProgress = () => {}}) {
  if (!Array.isArray(points) || !points.length || points.length > 50 ||
      new Set(points.map(point => point.id)).size !== points.length || typeof enabled !== 'boolean')
    throw Error('请选择当前页 1～50 个不同点位并指定历史记录状态。');
  let version = revisionRowVersion, saved = 0, unchanged = 0;
  for (const point of points) {
    if (signal?.aborted) {
      const error = Error(`已确认保存 ${saved}/${points.length} 个点位；批量设置已停止，请重新读取核对。`);
      error.saved = saved; throw error;
    }
    if (!!point.historyPolicy === enabled) { unchanged++; onProgress({saved, unchanged}); continue; }
    let historyPolicy = null;
    if (enabled) {
      historyPolicy = defaultHistoryPolicy();
      if (point.type === 'analog' || point.type === 'counter') {
        historyPolicy.onValueChange = false;
        historyPolicy.periodicMillis = 60000;
      }
    }
    try {
      const stored = await client.save(revisionId, version, {...point, historyPolicy}, true, signal);
      if (!stored || stored.id !== point.id || !samePolicy(stored.historyPolicy, historyPolicy)) {
        const mismatch = Error('保存回执与请求的历史策略不一致，结果需要核对。');
        mismatch.status = 502; throw mismatch;
      }
      saved++; onProgress({saved, unchanged});
      const latest = await client.list(revisionId, {}, signal);
      if (BigInt(latest.revisionRowVersion) !== BigInt(version) + 1n)
        throw Error('草稿同时发生了其他修改，请重新读取核对。');
      version = latest.revisionRowVersion;
    } catch (cause) {
      const error = Error(`已确认保存 ${saved}/${points.length} 个点位；批量设置已停止。${cause.message} 请重新读取核对，未确认的请求不会自动重试。`);
      error.status = cause.status; error.saved = saved; throw error;
    }
  }
  return {saved, unchanged, revisionRowVersion: version};
}
