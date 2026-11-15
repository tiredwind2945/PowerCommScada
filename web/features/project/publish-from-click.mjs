// Only an explicit user action starts this sequence. Restore and polling never dispatch.
export async function publishFromExplicitClick({current, prepare, ready, dispatch}) {
  if (!current()) return false;
  await prepare();
  if (!current() || !ready()) return false;
  await dispatch();
  return true;
}
