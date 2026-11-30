export function workspaceForPath(context, registry, path) {
  const items = context?.workspaces || [];
  if (registry.hostKind === 'forwardLocal') return registry.documentRoutes.includes(path) && !['/login', '/workspaces'].includes(path) ? items[0] : null;
  if (path === '/system-info' && registry.hostKind === 'scada' && context?.systemInfoReadable === true) return items.find(item => item.entryPath === '/engineering') || items.find(item => item.entryPath === '/diagnostics') || null;
  return items.find(item => item.entryPath === path) || null;
}

// Resolve the requested path within the signed-in shell's authorized workspace selection.
export function resolveRoute({registry, session, context, selectedWorkspaceId, path}) {
  if (!session || !context) return {page: 'login', path: '/login'};
  if (registry.authKind === 'sessionCookie' && path === '/password') return {page: 'password', path: '/password'};
  const items = context.workspaces;
  if (!items.length) return {page: 'workspaces', path: '/workspaces'};
  if (items.length === 1) {
    const target = workspaceForPath(context, registry, path);
    return {page: 'workspace', workspace: items[0].id, path: target ? path : items[0].entryPath};
  }
  const target = workspaceForPath(context, registry, path);
  if (!target || target.id !== selectedWorkspaceId) return {page: 'workspaces', path: '/workspaces'};
  return {page: 'workspace', workspace: target.id, path};
}

export function createNativeRouter({browser = window, canNavigate = () => true, onChange}) {
  let accepted = browser.location.pathname;
  const pop = () => {
    const path = browser.location.pathname;
    if (!canNavigate(path)) { browser.history.pushState({}, '', accepted); return; }
    accepted = path; onChange(path);
  };
  browser.addEventListener('popstate', pop);
  return {
    navigate(path, {replace = false, force = false} = {}) {
      if (typeof path !== 'string' || !path.startsWith('/') || path.startsWith('//') || /[?#]/.test(path)) return false;
      if (!force && !canNavigate(path)) return false;
      browser.history[replace ? 'replaceState' : 'pushState']({}, '', path);
      accepted = path; onChange(path); return true;
    },
    close() { browser.removeEventListener('popstate', pop); },
  };
}
