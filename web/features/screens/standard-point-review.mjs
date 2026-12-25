import {loadAuditPoints} from './equipment-audit.mjs';

// Keep the complete authorized source set, not just the selected node.
// A point that gains another source is no longer a unique suggestion.
export function pointSignature(point) {
  return point && JSON.stringify([point.pointId,point.type,point.unit,[...point.nodes].sort()]);
}

export function assertPointReview(review,points) {
  for (const [id,signature] of review || []) {
    if (!signature || signature!==pointSignature(points.get(id)))
      throw Error('已选测点的授权、来源、类型或单位有变化，请重新匹配并确认。');
  }
}

export async function refreshPointReview(review,screens,page,signal) {
  if (!review?.size) return;
  const points=await loadAuditPoints(screens,page,new Set(review.keys()),signal,review.size+64);
  signal.throwIfAborted();
  assertPointReview(review,points);
}
