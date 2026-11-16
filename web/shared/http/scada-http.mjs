import {invalidateChangedAuthority} from '../lifecycle/authority-events.mjs';
export class ScadaApiError extends Error {
  constructor(status, message, code) { super(message); this.status = status; this.code = code; }
}
export function createScadaRequester(fetcher = globalThis.fetch, {timeoutMs = 15000, publicationRecovery = false} = {}) {
  async function request(url, options = {}) {
    const controller = new AbortController();
    const abort = () => controller.abort();
    const parentSignal = options.signal;
    if (parentSignal?.aborted) abort();
    else parentSignal?.addEventListener('abort', abort, {once: true});
    const timeout = setTimeout(abort, Math.min(240000, Math.max(1000, timeoutMs)));
    try {
      const response = await fetcher(url, {credentials: 'same-origin', cache: 'no-store', ...options, signal: controller.signal});
      let body;
      try {body = await response.json();} catch {throw Object.assign(new ScadaApiError(response.ok ? 502 : response.status, '服务返回格式异常，请重新读取核验。'),{invalidEvidence:response.ok});}
      if (!response.ok) {
        invalidateChangedAuthority(body.code,publicationRecovery?{publicationRecovery:true}:undefined);
        throw new ScadaApiError(response.status, body.message || '草稿请求失败，请重新读取核验。', body.code);
      }
      return body;
    } catch (error) {
      if (error instanceof ScadaApiError) throw error;
      throw new ScadaApiError(0, '网络请求未完成，请重新读取核验；保存结果可能尚未确认。');
    } finally {
      clearTimeout(timeout);
      parentSignal?.removeEventListener('abort', abort);
    }
  }

  return request;
}
