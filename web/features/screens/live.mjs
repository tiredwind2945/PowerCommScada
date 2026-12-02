import {subscribePointSet} from '../data/live.mjs';
import {collectBindings} from './model.mjs';

export function subscribeScene(scene, revisionId, onUpdate, onError, environment = {}) {
  const references = collectBindings(scene);
  if (references.length > 32) {
    onError(new Error('当前实时画面最多绑定 32 个不同点，请拆分画面。'));
    return () => {};
  }
  // Every frame contains the complete set. Retain point identity when only
  // another binding (or the partition cursor) changed, for the per-point trend.
  const samples = new Map();
  function update(readings) {
    const next = {};
    for (const [key, item] of Object.entries(readings)) {
      let state = item.state;
      if (item.confirmed && state?.point) {
        const signature = JSON.stringify([state.instanceId, state.streamId, state.sessionEpoch, state.configRevision, state.point]);
        const previous = samples.get(key);
        if (previous?.signature === signature) state = {...state, point: previous.point};
        else samples.set(key, {signature, point: state.point});
      } else samples.delete(key);
      next[key] = {...item, state, confirmed: item.confirmed && state !== null};
    }
    onUpdate(next);
  }
  return subscribePointSet({
    projectId: scene.projectId, activeRevisionId: revisionId, references, webSocketFirst: true, requireActiveRevision: true
  }, update, (reason, fatal) => {if (fatal) onError(reason);}, environment);
}
