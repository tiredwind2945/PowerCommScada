const required = (condition, message) => {if (!condition) throw new Error(message);};
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const nonempty = value => typeof value === 'string' && value.trim().length > 0;
const integer = (value, min = 1, max = 2147483647) => Number.isInteger(value) && value >= min && value <= max;
const domain = value => typeof value === 'string' && value.length > 0 && value === value.trim() && !/[/$.]/.test(value);
const reference = value => typeof value === 'string' && /^[^\s/$.]+(?:\$[^\s/$.]+){3,}$/.test(value);

export function isEditableIec61850Channel(channel) {
  return channel?.protocol === 1 && ((channel.role === 0 && channel.config?.type === 'iec61850-client')
    || (channel.role === 1 && channel.config?.type === 'iec61850-server'));
}

export function iec61850ConfigDefaults(type) {
  return type === 'iec61850-client' ? {type, remoteAddress: '', port: 102, localAddress: '', expectedIed: '',
    defaultAccessPoint: '', scdResourceId: '', associationTimeoutMs: 10000, requestTimeoutMs: 10000,
    autoReconnect: true, reconnectIntervalMs: 5000, subscriptions: []} : {type: 'iec61850-server',
    listenAddress: '0.0.0.0', port: 102, scdResourceId: '', iedFilter: [], networkBindings: [],
    maximumConnections: 5, requiredCapabilities: 1};
}

export const subscriptionDefaults = () => ({id: '', domain: '', reportControlReference: '', required: true,
  reservation: 0, reservationSeconds: 30, enableOnStart: true, generalInterrogationOnStart: true,
  maximumSegments: 32, maximumBytes: 1048576, assemblyTimeoutMs: 5000});

export function validateIec61850Config(config) {
  required(object(config), 'MMS 通信配置须为对象。');
  required(nonempty(config.scdResourceId), '请选择或填写 SCL 资源 ID。');
  required(integer(config.port, 1, 65535), 'MMS 端口须为 1～65535 的整数。');
  if (config.type === 'iec61850-client') {
    for (const [key, label] of [['remoteAddress', '远端 IP 地址'], ['expectedIed', '预期 IED'], ['defaultAccessPoint', '默认 AccessPoint']])
      required(nonempty(config[key]), `请输入${label}。`);
    required(typeof config.localAddress === 'string', '本地 IP 地址须为字符串（可空）。');
    for (const key of ['associationTimeoutMs', 'requestTimeoutMs', 'reconnectIntervalMs'])
      required(integer(config[key]), `${key} 须为 1～2147483647 毫秒的整数。`);
    required(typeof config.autoReconnect === 'boolean', '自动重连须为布尔值。');
    required(Array.isArray(config.subscriptions), '报告订阅须为数组。');
    const ids = new Set();
    for (const item of config.subscriptions) {
      required(object(item) && nonempty(item.id) && !ids.has(item.id), '报告订阅 ID 须非空且不能重复。'); ids.add(item.id);
      required(domain(item.domain), '报告订阅 domain 须非空，不能含首尾空白、斜线、点号或 $。');
      required(typeof item.reportControlReference === 'string' && /^[^\s/$.]+\$(?:RP|BR)\$[^\s/$.]+$/.test(item.reportControlReference),
        '报告控制块引用须为 LLN0$RP$名称 或 LLN0$BR$名称。');
      for (const key of ['required', 'enableOnStart', 'generalInterrogationOnStart']) required(typeof item[key] === 'boolean', `报告订阅 ${key} 须为布尔值。`);
      required(integer(item.reservation, 0, 2), '请选择支持的报告保留方式。');
      required(integer(item.reservationSeconds, 0, 65535), '报告保留秒数须为 0～65535 的整数。');
      required(integer(item.maximumSegments, 1, 32), '报告最大分段须为 1～32 的整数。');
      required(integer(item.maximumBytes, 1, 1048576), '报告最大字节数须为 1～1048576 的整数。');
      required(integer(item.assemblyTimeoutMs), '报告组装超时须为正整数毫秒。');
    }
  } else {
    required(config.type === 'iec61850-server', '不支持的 MMS 配置类型。');
    required(nonempty(config.listenAddress), '请输入监听 IP 地址。');
    required(Array.isArray(config.iedFilter) && config.iedFilter.length > 0 && config.iedFilter.every(nonempty)
      && new Set(config.iedFilter).size === config.iedFilter.length, '请填写至少一个不重复的 IED 名称。');
    required(integer(config.maximumConnections), '最大连接数须为正整数。');
    required(integer(config.requiredCapabilities, 1, 63) && (config.requiredCapabilities & 1) === 1, '能力掩码须为 1～63 的整数，且包含 BasicMms 位 1。');
    required(Array.isArray(config.networkBindings), '服务网络绑定须为数组。');
    const routes = new Set();
    for (const item of config.networkBindings) {
      required(object(item) && nonempty(item.serviceAddress) && nonempty(item.ied) && nonempty(item.accessPoint)
        && typeof item.networkLeg === 'string', '服务网络绑定须填写 IP、IED、AccessPoint；networkLeg 可空。');
      const route = JSON.stringify([item.serviceAddress, item.ied, item.accessPoint]);
      required(!routes.has(route), '服务网络绑定不能重复。'); routes.add(route);
    }
  }
}

export function iec61850AddressDefaults(mode = 0) {
  return {type: 'iec61850', ied: '', accessPoint: '', domain: '', valueReference: '', qualityReference: '', timestampReference: '', access: mode};
}

export function validateIec61850Address(address, mode, {enabled = true} = {}) {
  required(object(address) && address.type === 'iec61850', '请选择 IEC61850 地址。');
  required(address.access === mode && [0, 1].includes(mode), '输入须 Observe，输出须 Publish；不支持控制用途。');
  required(domain(address.domain), 'MMS domain 须非空，不能含首尾空白、斜线、点号或 $。');
  required(reference(address.valueReference), 'MMS 值引用须为 LN$FC$DO$DA（至少四段）。');
  for (const key of ['qualityReference', 'timestampReference']) required(typeof address[key] === 'string' && (address[key] === '' || reference(address[key])), '品质与时标引用须为空或有效 MMS 引用。');
  if (enabled) for (const key of ['valueReference', 'qualityReference', 'timestampReference'])
    required(!address[key] || ['ST', 'MX'].includes(address[key].split('$')[1]), 'MMS 数据绑定只支持 ST / MX，不支持控制用途。');
  required(typeof address.ied === 'string' && typeof address.accessPoint === 'string', 'IED 与 AccessPoint 须为字符串。');
  if (mode === 1) required(nonempty(address.ied) && nonempty(address.accessPoint), '输出 Publish 地址须显式填写 IED 与 AccessPoint。');
}

export function catalogPointSuggestions(catalog, query = '', {ied, accessPoint} = {}) {
  const needle = query.toLocaleLowerCase();
  const matches = (catalog?.points ?? []).filter(item => (!ied || item.ied === ied) && (!accessPoint || item.accessPoint === accessPoint)
    && (!needle || [item.domain, item.valueReference, item.ied, item.accessPoint].some(value => String(value).toLocaleLowerCase().includes(needle))));
  return {items: matches.slice(0, 20), total: matches.length};
}
