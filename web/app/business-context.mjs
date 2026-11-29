// The service fixes the runtime business and returns its enabled modules.
// A browser choice cannot enable backend capabilities or grant permissions.
export const businessNames = Object.freeze({forward: '采集转发', auxiliary: '辅控系统', central: '集控系统'});
const forwardModules = new Set(['acquisition', 'points', 'forwarding', 'configuration', 'communication', 'monitoring', 'pointDiagnostics', 'identity']);
export function businessModules(modules, business) {
  return business === 'forward' ? modules.filter(id => forwardModules.has(id))
    : business === 'auxiliary' ? modules.filter(id => id !== 'screens') : [...modules];
}
export function businessAvailable(context, business) {
  return Object.hasOwn(businessNames, business) && !!context?.workspaces?.length
    && businessModules(context.modules || [], business).length > 0;
}
// A business entry can default to engineering only when the server actually
// granted both the workspace and its configuration module.
export function quickSetupWorkspace(registry, context, business) {
  if (registry.hostKind !== 'scada' || !['forward', 'auxiliary', 'central'].includes(business)
      || !businessAvailable(context, business) || !context.modules.includes('configuration')) return null;
  return context.workspaces.find(item => item.id === 'engineering' && item.entryPath === '/engineering') || null;
}
