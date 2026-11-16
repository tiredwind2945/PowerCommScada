const temporary = new Set([0, 408, 429, 500, 502, 503, 504]);
export function temporaryPublicationRead(error) {
  return !error?.stale && !error?.invalidEvidence && (error?.retryable === true || temporary.has(error?.status));
}
// Retry reads of the same evidence only. Callers retain the original write ID;
// this helper never creates or repeats a write.
export async function recoverPublicationRead(read, {current = () => true, onRetry = () => {}, attempts = 8,
  missing = false, wait = ms => new Promise(resolve => setTimeout(resolve, ms))} = {}) {
  for (let attempt = 0; ; ++attempt) {
    if (!current()) throw Object.assign(Error('工程或会话已切换。'), {stale:true});
    try {const value = await read(); if (!current()) throw Object.assign(Error('工程或会话已切换。'), {stale:true}); return value;}
    catch (error) {
      if (!current() || attempt + 1 >= attempts || !(temporaryPublicationRead(error) || missing && error.status === 404)) throw error;
      onRetry(error, attempt + 1);
      await wait([1000, 2000, 5000][Math.min(attempt, 2)]);
    }
  }
}
