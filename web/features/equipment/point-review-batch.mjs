import {ScadaApiError} from '../../shared/http/scada-http.mjs';

// The draft points cursor returns up to 50 points per page. Keep the
// automatic read within the previous 2,000-point budget per batch.
const pagesPerBatch = 40;
const batchReadBudgetMs = 8_000;

export function equipmentReviewPointIds(directory) {
  return new Set(directory?.equipment.flatMap(device => device.pointBindings.map(binding => binding.pointId)));
}

export async function readEquipmentPointReviewBatch({list, revisionRowVersion, pointIds, previous, signal}) {
  const boundPoints = [...(previous?.boundPoints ?? [])];
  let readCount = previous?.readCount ?? 0;
  let cursor = previous?.cursor ?? '';
  const firstBatch = previous ? null : [];
  let bindingPoints;
  let bindingCursor;
  const startedAt = performance.now();

  for (let page = 0; page < pagesPerBatch; page++) {
    signal.throwIfAborted();
    const body = await list(cursor, signal);
    signal.throwIfAborted();
    if (body.revisionRowVersion !== revisionRowVersion) {
      throw new ScadaApiError(409, '点表草稿版本已变化，请重新读取设备目录后核对。');
    }
    if (firstBatch) {
      firstBatch.push(...body.points);
      bindingPoints ??= body.points;
      bindingCursor ??= body.nextAfterPointId ?? '';
    }
    for (const point of body.points) {
      if (pointIds.has(point.id)) boundPoints.push(point);
    }
    readCount += body.points.length;
    cursor = body.nextAfterPointId ?? '';
    if (!cursor || performance.now() - startedAt >= batchReadBudgetMs) break;
  }

  return {boundPoints, readCount, cursor, bindingPage: firstBatch && {
    points: cursor ? bindingPoints : firstBatch,
    cursor: cursor ? bindingCursor : '',
  }};
}
