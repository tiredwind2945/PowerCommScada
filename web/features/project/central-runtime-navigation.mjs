// A navigation entry represents a mounted capability, not configured data or
// a claim that the current user can access every item within that capability.
export const centralRuntimeCapabilities = Object.freeze({
  screen:'screens', realtime:'monitoring', history:'history', alarms:'alarms',
  control:'control', equipment:'equipment', reports:'monitoring'
});

export function centralRuntimeViews(modules) {
  return Object.keys(centralRuntimeCapabilities).filter(view => modules?.has(centralRuntimeCapabilities[view]));
}

export function centralRuntimeDefault(modules) {
  return centralRuntimeViews(modules)[0] || null;
}
