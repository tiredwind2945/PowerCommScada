// Bounded metadata snapshot; point values remain limited to the visible window.
export async function readContinuousDirectory(client, fields, signal, isActive = () => true) {
  const points = [], ids = new Set(), cursors = new Set();
  let first = null, afterPointId = '';
  do {
    if (signal.aborted || !isActive()) return null;
    const body = await client.points({...fields, limit: 100, afterPointId, ...(first ? {expectedActiveRevisionId: first.activeRevisionId} : {})}, signal);
    if (signal.aborted || !isActive()) return null;
    if (first && body.activeRevisionId !== first.activeRevisionId) throw new Error('工程版本已变化，请重新同步点表。');
    first ||= body;
    for (const point of body.points) {
      if (ids.has(point.pointId)) throw new Error('点表目录发生变化，请重新同步。');
      ids.add(point.pointId);points.push(point);
    }
    if (points.length > 20000 || points.length === 20000 && body.nextAfterPointId) throw new Error('匹配点位超过连续列表的 20000 点预算，请按通道或名称缩小范围。');
    afterPointId = body.nextAfterPointId;
    if (afterPointId && (cursors.has(afterPointId) || !body.points.length)) throw new Error('点表游标未推进，请重新同步。');
    cursors.add(afterPointId);
  } while (afterPointId);
  return {...first, points, nextAfterPointId: null};
}
export const ROW_HEIGHT = 72;
export function virtualWindow(length, scrollTop, viewportHeight = 620, rowHeight = ROW_HEIGHT) {
  const count = Math.min(31, Math.max(24, Math.ceil(viewportHeight / rowHeight) + 6));
  const start = Math.min(Math.max(0, Math.floor(Math.max(0, scrollTop - 40) / rowHeight) - 3), Math.max(0, length - count));
  return {start, end: Math.min(length, start + count)};
}
