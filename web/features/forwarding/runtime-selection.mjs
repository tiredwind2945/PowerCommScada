// Intersect runtime selection with the current authorized directory; never add points.
export function runtimeSelectedPoints(points, target, revisionId) {
  if (!target) return points;
  if (target.revisionId !== revisionId) return [];
  if (target.destinationId) {
    const ids=new Set(target.pointIds);
    return points.filter(point=>ids.has(point.pointId));
  }
  return points.filter(point=>point.sources.some(source=>source.nodeId===target.nodeId&&source.channelId===target.channelId));
}
