// Session-scoped page boundaries are never displayed until the current page
// response has independently confirmed the same server authorization stamp.
const storageKey = 'powercomm-runtime-index-v1';
const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validFingerprint = value => typeof value === 'string' && /^[a-f0-9]{64}$/.test(value);
function validIndex(value) {
  return value && validFingerprint(value.fingerprint) && Number.isSafeInteger(value.count) && value.count >= 0 && value.count <= 200000
    && Array.isArray(value.cursors) && value.cursors.length === Math.max(1, Math.ceil(value.count / 100))
    && value.cursors.length <= 2000 && value.cursors[0] === '' && value.cursors.slice(1).every(validId)
    && new Set(value.cursors).size === value.cursors.length;
}
function read(storage, actor) {
  if (!storage || !validId(actor)) return [];
  try {
    const data=JSON.parse(storage.getItem(storageKey) || 'null');
    if (!data || data.actor !== actor || !Array.isArray(data.entries) || data.entries.length > 8) {storage.removeItem(storageKey);return [];}
    return data.entries.filter(item=>Array.isArray(item) && item.length===2 && typeof item[0]==='string' && item[0].length<=1024 && validIndex(item[1]));
  } catch {return [];}
}
export function getCachedIndex(storage, actor, key, fingerprint) {
  if (!validFingerprint(fingerprint)) return null;
  const found=read(storage,actor).find(entry=>entry[0]===key && entry[1].fingerprint===fingerprint);
  return found ? {...found[1],cursors:[...found[1].cursors],complete:true} : null;
}
export function saveCachedIndex(storage, actor, key, index) {
  if (!storage || !validId(actor) || typeof key!=='string' || key.length>1024 || !index?.complete || !validIndex(index)) return;
  const entries=read(storage,actor).filter(entry=>entry[0]!==key);
  entries.push([key,{fingerprint:index.fingerprint,count:index.count,cursors:index.cursors}]);
  try {storage.setItem(storageKey,JSON.stringify({actor,entries:entries.slice(-8)}));} catch { /* Storage is optional. */ }
}
