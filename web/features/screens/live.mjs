import {validCoverageReading} from '../data/coverage.mjs';
import { collectBindings } from './model.mjs';
// At most 32 visible bindings. Each subscription retains the server's per-point
// authorization and ResyncRequired semantics; no device address enters the UI.
export function subscribeScene(scene, revisionId, onUpdate, onError, environment = {}) {
  const fetcher = environment.fetch || globalThis.fetch;
  const Socket = environment.WebSocket || globalThis.WebSocket;
  const base = environment.baseUrl || globalThis.location.href;
  const timers = environment.timers || globalThis;
  const bindings = collectBindings(scene);
  if (bindings.length > 32) {
    onError(new Error('当前实时画面最多绑定 32 个不同点，请拆分画面。'));
    return () => {};
  }
  let stopped = false;
  const entries = new Map();
  const emit = () => {
    if (!stopped) onUpdate(Object.fromEntries([...entries].map(([key, item]) => [key, {
      state: item.state,
      confirmed: item.confirmed
    }])));
  };
  const valid = (data, binding) => (data?.schemaVersion === 1 || validCoverageReading(data,binding.pointId)) && data.projectId === scene.projectId && data.nodeId === binding.nodeId && data.configRevision === revisionId && (data.schemaVersion===2&&data.point===null || data.point?.pointId === binding.pointId && ['current', 'stale'].includes(data.availability) && data.point?.quality);
  const deny = error => {
    for (const item of entries.values()) {
      item.state = null;
      item.confirmed = false;
      item.socket?.close();
      timers.clearTimeout(item.timer);
    }
    emit();
    onError(error);
    stop();
  };
  async function sync(binding, item) {
    if (stopped) return;
    item.confirmed = false;
    emit();
    const query = new URLSearchParams({
      projectId: scene.projectId,
      nodeId: binding.nodeId,
      pointId: binding.pointId
    });
    try {
      const response = await fetcher(`/api/v1/realtime/points/latest?${query}`, {
        credentials: 'same-origin',
        cache: 'no-store',
        signal: item.abort.signal
      });
      if (stopped) return;
      if ([401, 403].includes(response.status)) {
        deny(Object.assign(new Error('当前授权已失效，画面已停止。'), {
          status: response.status
        }));
        return;
      }
      if (response.ok) {
        const data = await response.json();
        if (!valid(data, binding)) {
          deny(new Error('点位运行版本已变化，请重新读取已发布画面。'));
          return;
        }
        item.state = data;
      } else if (response.status !== 404) throw new Error('实时接口暂不可用');
      if (stopped) return;
      const url = new URL(`/api/v1/realtime/points/subscribe?${query}`, base);
      url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
      const socket = new Socket(url.href);
      item.socket = socket;
      socket.addEventListener('message', event => {
        if (stopped || item.socket !== socket) return;
        try {
          const message = JSON.parse(event.data);
          if (message.schemaVersion !== 1) throw new Error('未知实时版本');
          if (message.messageType === 'PointState') {
            if (!valid(message.state, binding)) {
              deny(new Error('点位运行版本已变化，请重新读取画面。'));
              return;
            }
            item.state = message.state;
            item.confirmed = true;
            item.retries = 0;
            emit();
          } else if (message.messageType === 'PointUnavailable') {
            item.state = null;
            item.confirmed = false;
            emit();
          } else {
            item.confirmed = false;
            emit();
            socket.close();
          }
        } catch (_) {
          item.confirmed = false;
          emit();
          socket.close();
        }
      });
      socket.addEventListener('close', () => {
        if (item.socket === socket) {
          item.socket = null;
          retry(binding, item);
        }
      });
      socket.addEventListener('error', () => socket.close());
    } catch (error) {
      if (!stopped && error.name !== 'AbortError') retry(binding, item);
    }
  }
  function retry(binding, item) {
    if (stopped || item.timer) return;
    item.confirmed = false;
    emit();
    item.timer = timers.setTimeout(() => {
      item.timer = null;
      void sync(binding, item);
    }, Math.min(30000, 1000 * 2 ** Math.min(item.retries++, 5)));
  }
  function stop() {
    stopped = true;
    for (const item of entries.values()) {
      item.abort.abort();
      timers.clearTimeout(item.timer);
      item.socket?.close();
    }
  }
  for (const binding of bindings) {
    const item = {
      state: null,
      confirmed: false,
      retries: 0,
      timer: null,
      socket: null,
      abort: new AbortController()
    };
    entries.set(JSON.stringify([binding.nodeId, binding.pointId]), item);
  }
  emit();
  // A small concurrency bound keeps initial HTTP synchronization off the UI hot path.
  const pending = [...bindings];
  for (let n = 0; n < Math.min(4, pending.length); n++) void (async () => {
    while (!stopped && pending.length) {
      const binding = pending.shift();
      await sync(binding, entries.get(JSON.stringify([binding.nodeId, binding.pointId])));
    }
  })();
  return stop;
}
