import inputs from '@powercomm/communication-inputs/v1';
export const defaultClientSettings = () => ({remoteAddress: '', port: 2404, localAddress: '', commonAddress: 1, stationTimeZone: '', autoReconnect: true, reconnectIntervalMs: 5000, automaticGeneralInterrogation: true});
export function validateClient(settings, maximum = 65535, server = false) {
  const address = settings[server ? 'listenAddress' : 'remoteAddress'];
  if (typeof address !== 'string' || !address.trim() || address.length > 128) return '请填写有效的通信地址。';
  if (!inputs.port(settings.port)) return '端口须为 1–65535 的整数。';
  if (!(maximum === 65534 ? inputs.forwardCommonAddress : inputs.scadaCommonAddress)(settings.commonAddress)) return `公共地址须为 1–${maximum} 的整数。`;
  if (!server && (!Number.isInteger(settings.reconnectIntervalMs) || settings.reconnectIntervalMs < 1 || settings.reconnectIntervalMs > 3600000)) return '重连间隔须为 1–3600000 毫秒的整数。';
  if ((settings.localAddress || '').length > 128 || (settings.stationTimeZone || '').length > 128) return '本地地址或时区过长。';
  return '';
}
export const endpointOf = settings => settings ? `${settings.remoteAddress || settings.listenAddress || '—'}:${settings.port ?? '—'}` : '—';
