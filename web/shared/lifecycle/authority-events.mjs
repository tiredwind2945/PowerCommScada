// A host-independent lifecycle signal. It carries no user, project or data. The optional publication hint only requests fresh authorization; it grants nothing.
const listeners=new Set();
export function subscribeAuthorityInvalidation(listener){listeners.add(listener);return()=>listeners.delete(listener);}
export function invalidateAuthorityViews(options){for(const listener of [...listeners])listener(options);}
// Only explicit delivery limits are local to a subscription. Unknown reasons
// may indicate lost authorization and require the usual directory refresh.
export const isLocalResync = reason => reason === 'slowClient' || reason === 'responseLimit';
export function invalidateChangedAuthority(code, options){
  if(!['SCOPE_CHANGED','SCOPE_RESULT_UNKNOWN','EQUIPMENT_SCOPE_CLOSED','EQUIPMENT_SCOPE_CURSOR_CHANGED'].includes(code))return false;
  invalidateAuthorityViews(options);return true;
}
