// This orchestration is invoked only by an explicit Publish click, never restore/poll.
// Preparation may stop on missing inputs, conflicts or an unsettled original task.
export async function publishFromExplicitClick({current, prepare, ready, dispatch}) {
  if (!current()) return false;
  await prepare();
  if (!current() || !ready()) return false;
  await dispatch();
  return true;
}
