// Sequential existing PUTs retain per-point authorization and both CAS versions.
// Any failure stops the batch; never replay a request with an unknown outcome.
export async function savePointUnits({client, revisionId, revisionRowVersion, points, unit, signal, onProgress = () => {}}) {
  if (!Array.isArray(points) || !points.length || points.length > 50 || new Set(points.map(p => p.id)).size !== points.length || typeof unit !== 'string' || unit.length > 32) throw Error('请选择本页 1～50 个不同点位，单位不得超过 32 个字符。');
  let version = revisionRowVersion, saved = 0;
  for (const point of points) {
    if (signal?.aborted) throw Error('批量修改已停止，请重新读取核对。');
    try {
      await client.save(revisionId, version, {...point, unit}, true, signal);
      saved++;onProgress(saved);
      const latest = await client.list(revisionId, {}, signal);
      if (BigInt(latest.revisionRowVersion) !== BigInt(version) + 1n) throw Error('草稿同时发生了其他修改，请重新读取核对。');
      version = latest.revisionRowVersion;
    } catch (cause) {
      const error = Error(`已确认保存 ${saved}/${points.length} 个点位；批量修改已停止。${cause.message} 请重新读取核对，未确认的请求不会自动重试。`);
      error.status = cause.status;error.saved = saved;throw error;
    }
  }
  return {saved, revisionRowVersion: version};
}
