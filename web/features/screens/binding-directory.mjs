export const directoryChoiceKey = (pointId, nodeId) => JSON.stringify([pointId, nodeId]);

export function resolveDirectoryChoice(points, choice) {
  if (!choice || choice === 'clear') return null;
  for (const point of points) for (const nodeId of point.nodes || [])
    if (directoryChoiceKey(point.pointId, nodeId) === choice) return {...point, nodes: [nodeId]};
  return null;
}

/** Keep only a chosen slot's point, never accumulate whole search-result pages. */
export function resolveRetainedChoice(points, retained, choice) {
  return resolveDirectoryChoice(points, choice)
    || (retained?.choice === choice ? resolveDirectoryChoice([retained.point], choice) : null);
}

export function directoryOptions(points, retained, choice) {
  const options = new Map();
  for (const point of points) for (const nodeId of point.nodes || []) {
    const key = directoryChoiceKey(point.pointId, nodeId);
    options.set(key, {key, point, nodeId, retained: false});
  }
  const selected = resolveRetainedChoice(points, retained, choice);
  if (selected) for (const nodeId of selected.nodes) {
    const key = directoryChoiceKey(selected.pointId, nodeId);
    if (!options.has(key)) options.set(key, {key, point: selected, nodeId, retained: true});
  }
  return [...options.values()];
}

export function selectedDirectoryPoints(assignments, retained, points) {
  const selected = new Map();
  for (const [slot, row] of Object.entries(assignments)) {
    if (row.choice === 'clear') continue;
    const point = resolveRetainedChoice(points, retained[slot], row.choice);
    if (!point) throw new Error('有插槽的点位未取得，请重新选择逻辑点。');
    const previous = selected.get(point.pointId);
    selected.set(point.pointId, previous ? {...point, nodes: [...new Set([...previous.nodes, ...point.nodes])]} : point);
  }
  return [...selected.values()];
}
