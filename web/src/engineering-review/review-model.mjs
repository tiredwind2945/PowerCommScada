import inputs from '../../shared/communication-inputs/index.mjs';

export const POINT_TYPES = Object.freeze([
  {id: 'measurement', name: '遥测数值', kind: 'float64', typeId: 13},
  {id: 'single', name: '开关状态（单点）', kind: 'singlePoint', typeId: 1},
  {id: 'double', name: '开关状态（双点）', kind: 'doublePoint', typeId: 3},
  {id: 'counter', name: '累计量', kind: 'uint64', typeId: 15}
]);
export const reviewNumber = value => (typeof value !== 'number' && typeof value !== 'string') || (typeof value === 'string' && !value.trim()) ? NaN : Number(value);
const ipv4Valid = value => /^\d{1,3}(?:\.\d{1,3}){3}$/.test(value)
  && value.split('.').every(part => (part.length === 1 || !part.startsWith('0')) && Number(part) <= 255);
function ipv6Valid(value) {
  let address = value;
  if (address.includes('%')) {
    const scoped = address.split('%');
    if (scoped.length !== 2 || !/^[A-Za-z0-9_.-]{1,64}$/.test(scoped[1])) return false;
    [address] = scoped;
  }
  if (address.includes('.')) {
    const separator = address.lastIndexOf(':');
    if (separator < 0 || !ipv4Valid(address.slice(separator + 1))) return false;
    // An embedded IPv4 tail occupies exactly two IPv6 groups.
    address = `${address.slice(0, separator)}:0:0`;
  }
  const compressed = address.split('::');
  if (compressed.length > 2) return false;
  const groups = compressed.flatMap(part => part ? part.split(':') : []);
  if (!groups.every(part => /^[A-Fa-f0-9]{1,4}$/.test(part))) return false;
  return compressed.length === 2 ? groups.length < 8 : groups.length === 8;
}
export function reviewHostValid(value) {
  if (typeof value !== 'string' || !value || value.length > 254 || /[\s/\\\[\]]/.test(value)) return false;
  // IPv6 literals are unbracketed. A single colon therefore cannot hide host:port.
  if (value.includes(':')) return ipv6Valid(value);
  if (value.includes('.') && /^[\d.]+$/.test(value)) return ipv4Valid(value);
  const hostname = value.endsWith('.') ? value.slice(0, -1) : value;
  return hostname.length > 0 && hostname.length <= 253 && hostname.split('.').every(label =>
    label.length <= 63 && /^[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?$/.test(label));
}
function exampleValueValid(point) {
  const semantic = POINT_TYPES.find(type => type.id === point.type);
  if (!semantic || point.valueKind !== semantic.kind || point.typeId !== semantic.typeId) return false;
  const value = point.exampleValue;
  switch (point.type) {
    case 'measurement': return typeof value === 'number' && Number.isFinite(value);
    case 'single': return value === 0 || value === 1 || ['正常', '告警'].includes(value);
    case 'double': return (typeof value === 'number' && Number.isInteger(value) && value >= 0 && value <= 3)
      || ['中间态', '分位', '合位', '不确定'].includes(value);
    case 'counter': return typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value)
      && BigInt(value) <= 18446744073709551615n;
    default: return false;
  }
}
export const cloneProject = project => structuredClone(project);
export const createId = prefix => `${prefix}-${crypto.randomUUID()}`;
export function createDevice(name = '') {
  return {id: createId('device'), name, protocol: 'IEC104', host: '', port: 2404,
    commonAddress: 1, nodeId: 'review-node', enabled: false,
    t0: 30, t1: 15, t2: 10, t3: 20, reconnectSeconds: 10, note: ''};
}
export function createPoint(deviceId = '') {
  return {id: createId('point'), name: '', deviceId, address: 1,
    type: 'measurement', unit: '', enabled: true, exampleValue: 0,
    valueKind: 'float64', typeId: 13, historyEnabled: false, note: ''};
}
export function createTarget() {
  return {id: createId('target'), name: '', protocol: 'IEC104 Server',
    listenHost: '0.0.0.0', port: 24040, commonAddress: 1,
    enabled: false, mappings: [], policy: 'change', periodSeconds: 10};
}
export function createReviewProject() {
  const devices = [
    {...createDevice('1号保护装置'), id: 'device-1', host: '192.168.10.21', enabled: true},
    {...createDevice('2号测控装置'), id: 'device-2', host: '192.168.10.22', enabled: true},
    {...createDevice('公用测控装置'), id: 'device-3', host: '192.168.10.23'}
  ];
  const sample = (id, name, deviceId, address, type, unit, exampleValue) => {
    const semantic = POINT_TYPES.find(item => item.id === type);
    return {...createPoint(deviceId), id, name, address, type, unit, exampleValue,
      valueKind: semantic.kind, typeId: semantic.typeId};
  };
  return {id: 'engineering-review', name: '示例变电站', devices,
    points: [
      sample('point-1', '母线电压', 'device-1', 1001, 'measurement', 'V', 220.4),
      sample('point-2', '母线电流', 'device-1', 1002, 'measurement', 'A', 52.8),
      sample('point-3', '断路器位置', 'device-1', 2001, 'double', '', '合位'),
      sample('point-4', '有功功率', 'device-2', 1001, 'measurement', 'kW', 125.6),
      sample('point-5', '装置告警', 'device-2', 2001, 'single', '', '正常'),
      sample('point-6', '环境温度', 'device-3', 1001, 'measurement', '℃', 25.6)
    ], targets: [
      {...createTarget(), id: 'target-1', name: '上级调度', enabled: true, mappings: [
        {id: 'mapping-1', pointId: 'point-1', targetAddress: 101, scale: 1, offset: 0},
        {id: 'mapping-2', pointId: 'point-2', targetAddress: 102, scale: 1, offset: 0},
        {id: 'mapping-3', pointId: 'point-3', targetAddress: 201, scale: 1, offset: 0}
      ]},
      {...createTarget(), id: 'target-2', name: '集控平台', port: 24041, mappings: [
        {id: 'mapping-4', pointId: 'point-4', targetAddress: 101, scale: 1, offset: 0}
      ]}
    ]};
}
export const devicePointCount = (project, deviceId) => project.points.filter(point => point.deviceId === deviceId).length;
export function pointTargets(project, pointId) {
  return project.targets.filter(target => target.mappings.some(mapping => mapping.pointId === pointId));
}
export function deviceTargets(project, deviceId) {
  const ids = new Set(project.points.filter(point => point.deviceId === deviceId).map(point => point.id));
  return project.targets.filter(target => target.mappings.some(mapping => ids.has(mapping.pointId)));
}
export function mappingPreview(project, mapping) {
  const point = project.points.find(item => item.id === mapping.pointId);
  if (!point) return {text: '来源点已不存在', valid: false};
  if (!exampleValueValid(point)) return {text: '示例值与点类型不匹配', valid: false};
  if (point.valueKind !== 'float64') return {text: String(point.exampleValue), valid: reviewNumber(mapping.scale) === 1 && reviewNumber(mapping.offset) === 0};
  const value = point.exampleValue * reviewNumber(mapping.scale) + reviewNumber(mapping.offset);
  return {text: Number.isFinite(value) ? String(Number(value.toFixed(6))) : '参数无效', valid: Number.isFinite(value)};
}

// These checks only validate the UI review draft, never claim Framework/protocol preflight.
export function validateReviewProject(project) {
  const issues = [];
  const enabledSources = new Map();
  const pointSources = new Map();
  const listeners = new Map();
  for (const device of project.devices) {
    const name = device.name?.trim() || '未命名设备';
    if (!device.name?.trim()) issues.push({view: 'devices', id: device.id, message: '请填写设备名称。'});
    if (!reviewHostValid(device.host)) issues.push({view: 'devices', id: device.id, message: `${name}：请填写合法 IPv4、主机名或不带方括号的 IPv6 地址，端口请单独填写，不要带路径。`});
    if (!inputs.port(reviewNumber(device.port))) issues.push({view: 'devices', id: device.id, message: `${name}：端口应为 1～65535。`});
    if (!inputs.scadaCommonAddress(reviewNumber(device.commonAddress))) issues.push({view: 'devices', id: device.id, message: `${name}：公共地址应为 1～65535。`});
    if (!(reviewNumber(device.t2) < reviewNumber(device.t1)) || [device.t0, device.t1, device.t2, device.t3, device.reconnectSeconds].some(value => !Number.isInteger(reviewNumber(value)) || reviewNumber(value) < 1))
      issues.push({view: 'devices', id: device.id, advanced: true, message: `${name}：高级设置中的计时器必须为正整数，t2 应小于 t1。`});
    if (device.enabled && reviewHostValid(device.host)) {
      const source = `${device.protocol}:${device.host.toLowerCase()}:${device.port}:${device.commonAddress}`;
      if (enabledSources.has(source)) issues.push({view: 'devices', id: device.id, message: `${name}与${enabledSources.get(source)}重复采集同一地址，请保留一个启用设备。`});
      enabledSources.set(source, name);
    }
  }
  for (const point of project.points) {
    const name = point.name?.trim() || '未命名点';
    if (!point.name?.trim()) issues.push({view: 'points', id: point.id, message: '请填写点名称。'});
    if (!project.devices.some(device => device.id === point.deviceId)) issues.push({view: 'points', id: point.id, message: `${name}：请选择采集设备。`});
    if (!inputs.informationObjectAddress(reviewNumber(point.address))) issues.push({view: 'points', id: point.id, message: `${name}：采集地址应为 0～16777215。`});
    const key = `${point.deviceId}:${reviewNumber(point.address)}`;
    if (pointSources.has(key)) issues.push({view: 'points', id: point.id, message: `${name}与${pointSources.get(key)}使用同一采集地址。`});
    pointSources.set(key, name);
    if (!POINT_TYPES.some(type => type.id === point.type)) issues.push({view: 'points', id: point.id, message: `${name}：点类型无效。`});
    else if (!exampleValueValid(point)) issues.push({view: 'points', id: point.id, message: `${name}：示例值与点类型不匹配；累计量必须使用 uint64 十进制字符串，不能使用浮点数。`});
  }
  for (const target of project.targets) {
    const name = target.name?.trim() || '未命名转发';
    if (!target.name?.trim()) issues.push({view: 'forwarding', id: target.id, message: '请填写转发名称。'});
    if (!reviewHostValid(target.listenHost)) issues.push({view: 'forwarding', id: target.id, message: `${name}：请填写合法本机监听地址（IPv4、主机名或不带方括号的 IPv6），端口请单独填写。`});
    if (!['change', 'periodic', 'changeOrPeriodic'].includes(target.policy)) issues.push({view: 'forwarding', id: target.id, advanced: true, message: `${name}：请选择有效的发送策略。`});
    else if (target.policy !== 'change' && (!Number.isInteger(reviewNumber(target.periodSeconds)) || reviewNumber(target.periodSeconds) < 1 || reviewNumber(target.periodSeconds) > 86400))
      issues.push({view: 'forwarding', id: target.id, advanced: true, message: `${name}：发送周期应为 1～86400 秒。`});
    if (!inputs.port(reviewNumber(target.port)) || !inputs.scadaCommonAddress(reviewNumber(target.commonAddress))) issues.push({view: 'forwarding', id: target.id, message: `${name}：端口或公共地址超出范围。`});
    if (target.enabled) {
      const listener = `${target.listenHost}:${target.port}`;
      if (listeners.has(listener)) issues.push({view: 'forwarding', id: target.id, message: `${name}与${listeners.get(listener)}的本机监听地址重复。`});
      listeners.set(listener, name);
    }
    const addresses = new Set();
    for (const mapping of target.mappings) {
      const point = project.points.find(item => item.id === mapping.pointId);
      if (!point) issues.push({view: 'forwarding', id: target.id, message: `${name}引用了已不存在的来源点。`});
      if (!inputs.informationObjectAddress(reviewNumber(mapping.targetAddress))) issues.push({view: 'forwarding', id: target.id, message: `${name}：转发点地址应为 0～16777215。`});
      if (addresses.has(reviewNumber(mapping.targetAddress))) issues.push({view: 'forwarding', id: target.id, message: `${name}内存在重复的转发点地址 ${mapping.targetAddress}。`});
      addresses.add(reviewNumber(mapping.targetAddress));
      if (!Number.isFinite(reviewNumber(mapping.scale)) || !Number.isFinite(reviewNumber(mapping.offset))) issues.push({view: 'forwarding', id: target.id, advanced: true, message: `${name}：比例或偏移无效。`});
      else if (point && point.valueKind !== 'float64' && (reviewNumber(mapping.scale) !== 1 || reviewNumber(mapping.offset) !== 0)) issues.push({view: 'forwarding', id: target.id, advanced: true, message: `${point.name}是状态或累计量，不能按普通数值缩放。`});
    }
  }
  return issues;
}
