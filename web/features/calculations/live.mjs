import {invalidateAuthorityViews, isLocalResync} from '../../shared/lifecycle/authority-events.mjs';
import {createCalculationClient} from './client.mjs';
import {validId} from './model.mjs';

export function subscribeCalculatedValue({projectId, pointId, activeRevisionId}, update, onSessionExpired, environment = {}) {
  if (![projectId, pointId, activeRevisionId].every(validId)) {
    update(null, '计算点的工程、点位或已发布修订无效。');
    return () => {};
  }
  const currentScope = point => point?.projectId === projectId && point.pointId === pointId && point.configRevision === activeRevisionId;
  const Socket = environment.WebSocket || globalThis.WebSocket, timers = environment.timers || globalThis;
  const client = createCalculationClient({projectId}, environment.fetch || globalThis.fetch);
  const url = new URL('/api/v1/calculations/subscribe', environment.baseUrl || globalThis.location.href);
  url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
  url.search = new URLSearchParams({projectId, pointId});
  const abort = new AbortController();
  let socket = null, timer = null, retries = 0, stopped = false;
  function stop() {
    stopped = true;
    abort.abort();
    if (timer !== null) timers.clearTimeout(timer);
    socket?.close();
  }
  function invalidate(message = '计算订阅的授权已变化，请重新核验。') {
    stop();
    update(null, message);
    invalidateAuthorityViews();
  }
  const scopeChanged = () => invalidate('计算点的范围或已发布修订已变化，请重新读取。');
  function recover() {
    if (stopped) return;
    if (++retries >= 5) {
      stop();
      update(null, '计算订阅连续同步失败，请重新订阅。');
      return;
    }
    update(null, '计算值待同步');
    timer = timers.setTimeout(async () => {
      timer = null;
      if (stopped) return;
      // Abrupt disconnects can also indicate revoked access. Recheck first,
      // and only display a fresh subscription frame after reconnecting.
      try {
        const point = await client.latest(pointId, abort.signal);
        if (stopped) return;
        if (!currentScope(point)) return scopeChanged();
      }
      catch (error) {
        if (stopped) return;
        if (error.status === 401 || error.status === 403) {
          invalidate();
          if (error.status === 401) onSessionExpired?.();
        } else if (error.code === 'CALCULATION_SCOPE_MISMATCH' || error.status === 409) scopeChanged();
        else recover();
        return;
      }
      if (!stopped) connect();
    }, 1000 * 2 ** (retries - 1));
  }
  function connect() {
    let connection;
    try { connection = new Socket(url.href); socket = connection; }
    catch { recover(); return; }
    let accepting = true;
    const disconnect = () => {
      if (stopped || socket !== connection || !accepting) return;
      accepting = false;
      update(null, '计算值待同步');
      connection.close();
    };
    connection.addEventListener('message', event => {
      if (stopped || socket !== connection || !accepting) return;
      try {
        const envelope = JSON.parse(event.data), body = envelope.point;
        if (envelope.schemaVersion !== 1) throw new Error();
        if (envelope.messageType === 'ResyncRequired') {
          disconnect();
          if (!isLocalResync(envelope.reason)) invalidateAuthorityViews();
          return;
        }
        if (envelope.messageType === 'CalculatedPoint' && !currentScope(body)) return scopeChanged();
        if (envelope.messageType !== 'CalculatedPoint' || body?.schemaVersion !== 1 || body.sourceKind !== 'calculated'
            || !Array.isArray(body.dependencies)
            || !Array.isArray(body.evidence) || !body.quality || !body.calculatedAt) throw new Error();
        retries = 0;
        update(body, body.availability === 'current' ? '当前计算结果' : body.errorCode || '计算输入无效');
      } catch {
        stop();
        update(null, '计算响应无法核验，请重新读取');
      }
    });
    connection.addEventListener('close', event => {
      if (stopped || socket !== connection) return;
      socket = null;
      if (event.code === 1008) invalidate();
      else recover();
    });
    connection.addEventListener('error', disconnect);
  }
  connect();
  return stop;
}
