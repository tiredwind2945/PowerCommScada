// A host-independent lifecycle signal. It carries no user, project or data.
const listeners=new Set();
export function subscribeAuthorityInvalidation(listener){listeners.add(listener);return()=>listeners.delete(listener);}
export function invalidateAuthorityViews(){for(const listener of [...listeners])listener();}
