// A host-independent lifecycle signal. It carries no user, project or data. The optional publication hint only requests fresh authorization; it grants nothing.
const listeners=new Set();
export function subscribeAuthorityInvalidation(listener){listeners.add(listener);return()=>listeners.delete(listener);}
export function invalidateAuthorityViews(options){for(const listener of [...listeners])listener(options);}
