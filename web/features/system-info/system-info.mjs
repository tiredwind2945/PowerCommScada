export const unavailable = '不可用';
export function number(value, digits = 1) {
  return typeof value === 'number' && Number.isFinite(value) ? value.toLocaleString('zh-CN', {maximumFractionDigits: digits}) : unavailable;
}
export function bytes(value) {
  if (value === null || value === undefined || value === '') return unavailable;
  const n = Number(value);
  if (!Number.isFinite(n) || n < 0) return unavailable;
  const units = ['B', 'KiB', 'MiB', 'GiB', 'TiB', 'PiB'];
  const index = n > 0 ? Math.min(units.length - 1, Math.floor(Math.log(n) / Math.log(1024))) : 0;
  return `${number(n / 1024 ** index)} ${units[index]}`;
}
export const speed = value => value == null ? unavailable : `${bytes(value)}/s`;
export const percent = value => value == null ? unavailable : `${number(value)}%`;
export function duration(value) {
  if (typeof value !== 'number' || !Number.isFinite(value) || value < 0) return unavailable;
  const days = Math.floor(value / 86400), hours = Math.floor(value % 86400 / 3600), minutes = Math.floor(value % 3600 / 60);
  return `${days ? `${days}天 ` : ''}${hours}小时 ${minutes}分`;
}
export function time(value, full = false) {
  const d = new Date(value);
  if (!value || !Number.isFinite(d.getTime())) return unavailable;
  return d.toLocaleString('zh-CN', {timeZone: 'Asia/Shanghai', ...(full ? {year: 'numeric', month: '2-digit', day: '2-digit'} : {}), hour: '2-digit', minute: '2-digit', second: '2-digit', hour12: false});
}
export function validateMetrics(value) {
  if (value?.schemaVersion !== '1' || typeof value.generation !== 'string' || !Array.isArray(value.samples) || value.samples.length > 180
      || value.latest && (!Array.isArray(value.latest.filesystems) || value.latest.filesystems.length > 32
        || !Array.isArray(value.latest.networks) || value.latest.networks.length > 64
        || !Array.isArray(value.latest.blockDevices) || value.latest.blockDevices.length > 64
        || !Array.isArray(value.latest.processes) || value.latest.processes.length > 16)) throw Error('系统采样数据格式无效');
  return value;
}
export function buildSegments(samples, key, maximum, width = 600, height = 108, windowSeconds = 900) {
  const segments = []; let current = [], lastAge;
  for (const row of samples) {
    const value = row[key], age = row.ageSeconds;
    if (age < 0 || age > windowSeconds) continue;
    if (value == null || !Number.isFinite(value) || !Number.isFinite(age) || (lastAge !== undefined && lastAge - age > 15)) {
      if (current.length) segments.push(current); current = [];
    }
    if (value != null && Number.isFinite(value) && Number.isFinite(age)) current.push([width * (1 - age / windowSeconds), height * (1 - value / maximum)]);
    lastAge = age;
  }
  if (current.length) segments.push(current);
  return segments;
}

// One request pair at a time, deadline, generation and visibility cancellation.
// The scheduler is injectable so tests exercise real lifecycle behavior.
export function createSystemInfoPoller({fetcher = globalThis.fetch, onState, onExpired = () => {}, clock = globalThis, now = Date.now}) {
  let active = false, automatic = true, windowMinutes = 15, generation = 0, timer, controller, state = {}, receivedAt = 0;
  const publish = next => { state = {...state, ...next}; onState(state); };
  const cancel = () => {generation++; controller?.abort(); controller = null; clock.clearTimeout(timer);};
  async function refresh() {
    if (!active || controller) return;
    const serial = generation, request = new AbortController(); controller = request;
    const timeout = clock.setTimeout(() => request.abort(), 10000);
    publish({busy: true});
    try {
      const get = async path => {
        const response = await fetcher(path, {credentials: 'same-origin', cache: 'no-store', signal: request.signal, headers: {Accept: 'application/json'}});
        if (!response.ok) { const error = Error(response.status === 403 ? '无权查看系统信息' : response.status === 401 ? '登录已失效' : '系统信息读取失败，请重试'); error.status = response.status; throw error; }
        return response.json();
      };
      const [info, metrics] = await Promise.all([get('/api/v1/system/info'), get(`/api/v1/system/metrics?window=${windowMinutes}m`)]);
      if (serial !== generation || !active) return;
      if (request.signal.aborted) throw Error('读取超时，请重试');
      if (info?.schemaVersion !== '1' || info.generation !== metrics?.generation) throw Error('采集服务已重启，正在重新读取');
      validateMetrics(metrics); receivedAt = now();
      publish({info, metrics, error: '', denied: false, receivedAt});
    } catch (error) {
      if (serial !== generation || !active) return;
      if (error.status === 401 || error.status === 403) {
        request.abort(); automatic = false;
        publish({info: null, metrics: null, error: error.message, denied: true, automatic: false});
        if (error.status === 401) onExpired();
      } else publish({error: request.signal.aborted ? '读取超时，请重试' : error.message});
    } finally {
      clock.clearTimeout(timeout);
      if (serial === generation) {
        controller = null; publish({busy: false});
        if (active && automatic) timer = clock.setTimeout(refresh, 5000);
      }
    }
  }
  return {
    refresh() { clock.clearTimeout(timer); return refresh(); },
    visible(value) { if (active === value) return; active = value; cancel(); if (active) void refresh(); else publish({busy: false}); },
    automatic(value) { automatic = value; publish({automatic}); clock.clearTimeout(timer); if (active && automatic) void refresh(); },
    window(value) { windowMinutes = value === 5 ? 5 : 15; cancel(); if (active) void refresh(); },
    close() {active = false; cancel(); state = {};},
  };
}
