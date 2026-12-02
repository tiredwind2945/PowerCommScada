// Scan the same authorized, revision-pinned directory in bounded batches.
// Only page boundary IDs are kept; no point contents are cached.
export async function scanPointPages({client, fields, revision, fingerprint, signal, onProgress, maxPages = 2000}) {
  if (client.completePointIndex) {
    const result = await client.completePointIndex(fields, revision, fingerprint, signal);
    if (signal.aborted) throw new DOMException('Aborted', 'AbortError');
    onProgress?.(result);return result;
  }
  const cursors = [''];
  const seen = new Set(['']);
  let count = 0, afterPointId = '';
  const batchSize = 400;
  for (let batch = 0; batch < Math.ceil(maxPages / 4); batch++) {
    const body = await client.pointIndex({...fields, limit: batchSize, ...(afterPointId ? {afterPointId} : {}), expectedActiveRevisionId: revision}, signal);
    if (signal.aborted) throw new DOMException('Aborted', 'AbortError');
    if (body.activeRevisionId !== revision || body.indexFingerprint !== fingerprint) throw Object.assign(new Error('点表分页已变化，请重新统计。'),{status:409});
    if (body.nextAfterPointId && body.points.length !== batchSize || seen.has(body.nextAfterPointId)) throw new Error('点表分页已变化，请重新统计。');
    for (let i = 99; i < body.points.length; i += 100) {
      if (i + 1 < body.points.length || body.nextAfterPointId) cursors.push(body.points[i].pointId);
    }
    count += body.points.length;
    if (cursors.length > maxPages) throw new Error('点表超过分页统计预算。');
    if (!body.nextAfterPointId) {
      const result = {cursors, count, complete: true, fingerprint};
      onProgress?.(result);
      return result;
    }
    afterPointId = body.nextAfterPointId;
    seen.add(afterPointId);
    onProgress?.({cursors: [...cursors], count, complete: false, fingerprint});
  }
  throw new Error('点表超过分页统计预算。');
}
