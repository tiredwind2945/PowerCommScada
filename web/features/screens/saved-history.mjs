import {commit} from './model.mjs';
import {semanticEqual} from './common-selection-value.mjs';

/** Saving changes the persisted baseline, not the user's local undo timeline. */
export function reconcileSavedHistory(history, submitted, saved) {
  if (!history) return history;
  // An edit arriving during an asynchronous save must stay visible. Its dirty state
  // is calculated against the caller's updated saved baseline.
  if (!semanticEqual(saved, submitted) && semanticEqual(history.present, submitted))
    return commit({...history, mergeKey: '', mergeAt: 0}, saved, '服务端保存校准');
  return {...history, mergeKey: '', mergeAt: 0};
}
