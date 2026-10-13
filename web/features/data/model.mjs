import {formatPointTime, exactPointTime, qualityLabel, pointKindLabel} from '../screens/presentation.mjs';
export {formatPointTime, exactPointTime, qualityLabel};
export const PAGE_SIZES = Object.freeze([8, 16, 32]);
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const validUnsigned = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) <= 18446744073709551615n;
const signed = value => typeof value === 'string' && /^(0|-?[1-9][0-9]{0,18})$/.test(value) && BigInt(value) >= -9223372036854775808n && BigInt(value) <= 9223372036854775807n;
export function validTime(value, source = false) {
  return !!value && signed(value.seconds) && Number.isInteger(value.nanos) && value.nanos >= 0 && value.nanos < 1000000000 && (!source || ['second', 'millisecond', 'microsecond', 'nanosecond', 'unknown'].includes(value.precision) && ['trusted', 'untrusted'].includes(value.trust));
}
export function validQuality(value) {
  return !!value && ['good', 'suspect', 'bad'].includes(value.validity) && ['fresh', 'stale', 'unknown'].includes(value.freshness) && typeof value.test === 'boolean' && typeof value.substituted === 'boolean' && (value.raw === null || !!value.raw && typeof value.raw.protocol === 'string' && validUnsigned(value.raw.bits));
}
export function validValue(value) {
  if (!value || typeof value !== 'object') return false;
  switch (value.kind) {
    case 'singlePoint': return typeof value.value === 'boolean';
    case 'doublePoint': return ['intermediate', 'off', 'on', 'indeterminate'].includes(value.value);
    case 'int64': return signed(value.value);
    case 'uint64': return validUnsigned(value.value);
    case 'float64': return Number.isFinite(value.value);
    case 'decimal': return signed(value.coefficient) && Number.isInteger(value.scale) && value.scale >= 0 && value.scale <= 18;
    case 'enumeration': return typeof value.code === 'string' && value.code.length > 0 && value.code.length <= 128;
    case 'text': return typeof value.value === 'string' && value.value.length <= 4096;
    default: return false;
  }
}
export function validPoint(point, pointId) {
  return !!point && point.pointId === pointId && validId(point.bindingId) && validId(point.channelId) && validUnsigned(point.sourceGeneration) && validValue(point.value) && validQuality(point.quality) && (point.sourceTime === null || validTime(point.sourceTime, true)) && validTime(point.receivedTime);
}
export function valueLabel(value) {
  if (!validValue(value)) return '—';
  if (value.kind === 'singlePoint') return value.value ? 'true' : 'false';
  if (value.kind === 'doublePoint') return ({on: '合位', off: '分位', intermediate: '中间态', indeterminate: '不确定态'})[value.value];
  if (value.kind === 'decimal') {
    const negative = value.coefficient.startsWith('-');
    const digits = value.coefficient.replace(/^-/, '').padStart(value.scale + 1, '0');
    return `${negative ? '-' : ''}${value.scale ? `${digits.slice(0, -value.scale)}.${digits.slice(-value.scale)}` : digits}`;
  }
  return String(value.kind === 'enumeration' ? value.code : value.value);
}
export function kindLabel(kind) {
  return ({single_point: '单点状态', double_point: '双点状态', analog: '模拟量', counter: '累计量', enumeration: '枚举', text: '文本', unknown: '元数据未知'})[kind] || pointKindLabel(kind);
}
export const referenceKey = reference => JSON.stringify([reference.nodeId, reference.pointId]);
export const channelKeyFor = source => globalThis.btoa(JSON.stringify([source.nodeId, source.channelId])).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
export function uniqueSource(point) {
  const sources = point.sources.filter(source => source.enabled);
  return point.sourceStatus === 'active' && sources.length === 1 ? sources[0] : null;
}
export function pageReferences(points) {
  return points.filter(point => point.canReadRealtime && uniqueSource(point)).map(point => ({nodeId: uniqueSource(point).nodeId, pointId: point.pointId}));
}
export function readingStatus(point, reading) {
  if (point.sourceStatus !== 'active') return ({disabled: '已停用', unbound: '未绑定', ambiguous: '来源冲突', archived: '历史点'})[point.sourceStatus] || '待同步';
  if (!reading?.confirmed) return reading?.state ? '陈旧 / 待同步' : '待同步';
  if (!reading.state) return '尚无采集值';
  if (point.metadataRevisionId && reading.state.configRevision !== point.metadataRevisionId) return '旧版本 / 待同步';
  if (reading.state.availability === 'stale' || reading.state.point.quality.freshness === 'stale') return '陈旧';
  const quality = reading.state.point.quality;
  if (quality.validity === 'bad') return '质量无效';
  if (quality.test) return '测试数据';
  if (quality.substituted) return '替代值';
  if (quality.validity !== 'good' || quality.freshness !== 'fresh') return '质量可疑';
  return '当前有效';
}
export const qualityTone = quality => quality?.validity === 'bad' || quality?.freshness === 'stale' ? 'bad' : quality?.validity === 'good' && quality?.freshness === 'fresh' && !quality?.test && !quality?.substituted ? 'good' : 'suspect';
export function inputDate(milliseconds = Date.now()) {
  const date = new Date(milliseconds - new Date(milliseconds).getTimezoneOffset() * 60000);
  return date.toISOString().slice(0, 19);
}
export function historyRange(from, through) {
  const a = new Date(from).getTime(), b = new Date(through).getTime();
  if (!Number.isFinite(a) || !Number.isFinite(b) || a >= b) throw new Error('起始时间必须早于结束时间。');
  const time = millis => ({seconds: String(Math.floor(millis / 1000)), nanos: ((millis % 1000) + 1000) % 1000 * 1000000});
  return {from: time(a), through: time(b)};
}
export function rangeFields(range) {
  return {fromSeconds: range.from.seconds, fromNanos: String(range.from.nanos), throughSeconds: range.through.seconds, throughNanos: String(range.through.nanos)};
}
export function plotSamples(samples, sharedRange) {
  const points = samples.filter(sample => sample.point?.value?.kind === 'float64' && Number.isFinite(sample.point.value.value) && validTime(sample.point.receivedTime));
  if (!points.length) return null;
  const stamp = time => BigInt(time.seconds) * 1000000000n + BigInt(time.nanos);
  const stamps = points.map(sample => stamp(sample.point.receivedTime));
  const minimumTime = sharedRange ? stamp(sharedRange.from) : stamps.reduce((a, b) => a < b ? a : b);
  const maximumTime = sharedRange ? stamp(sharedRange.through) : stamps.reduce((a, b) => a > b ? a : b);
  const minimum = Math.min(...points.map(sample => sample.point.value.value));
  const maximum = Math.max(...points.map(sample => sample.point.value.value));
  const scale = Math.max(Math.abs(minimum), Math.abs(maximum), 1);
  const low = minimum / scale, high = maximum / scale;
  const span = maximumTime - minimumTime;
  return {minimum, maximum, points: points.map((sample, index) => ({
    x: span === 0n ? 320 : 48 + Number(stamps[index] - minimumTime) / Number(span) * 544,
    y: high === low ? 100 : 16 + (high - sample.point.value.value / scale) / (high - low) * 160,
    tone: qualityTone(sample.point.quality), label: `${formatPointTime(sample.point.receivedTime)} · ${valueLabel(sample.point.value)} · ${qualityLabel(sample.point.quality)}`
  }))};
}
