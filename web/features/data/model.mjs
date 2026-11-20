import {validStateSemantics,validPointStateSemantics} from '../../shared/point-ui/model.mjs';
export {validStateSemantics,validPointStateSemantics};
import {formatPointTime, exactPointTime, qualityLabel, pointKindLabel} from '../screens/presentation.mjs';
export {formatPointTime, exactPointTime, qualityLabel};
// Display in Beijing time without changing the wire timestamp or its precision.
export function formatBeijingPointTime(time) {
  const original = formatPointTime(time);
  if (!time || ['缺失', '时间格式无效'].includes(original)) return original;
  const seconds = BigInt(time.seconds) + 28800n;
  if (seconds * 1000n < -8640000000000000n || seconds * 1000n > 8640000000000000n) return original;
  return formatPointTime({...time, seconds: String(seconds)}).replace(' UTC', ' UTC+8');
}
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
  return ({single_point: '遥信 · 单点', double_point: '遥信 · 双点', analog: '遥测', counter: '累计量', enumeration: '枚举', text: '文本', unknown: '元数据未知'})[kind] || pointKindLabel(kind);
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
  if (point.sourceStatus === 'calculated') {
    if(!reading?.confirmed||!reading.state)return '计算待同步';
    if(reading.state.sourceKind!=='calculated'||reading.state.configRevision!==point.metadataRevisionId)return '旧计算版本 / 待同步';
    if(reading.state.availability!=='current'||reading.state.point.value===null)return '计算无效';
    const quality=reading.state.point.quality;return quality.validity==='good'&&quality.freshness==='fresh'&&!quality.test&&!quality.substituted?'当前有效':'计算质量异常';
  }
  if (point.sourceStatus !== 'active') return ({disabled: '已停用', unbound: '未绑定', ambiguous: '来源冲突', archived: '历史点'})[point.sourceStatus] || '待同步';
  if (!reading?.confirmed) return reading?.state ? '陈旧 / 待同步' : '待同步';
  if(reading.coverage){
    if(point.metadataRevisionId&&reading.configRevision!==point.metadataRevisionId)return '旧版本 / 待同步';
    if(!reading.coverage.streamTrusted)return '流已失效 / 待同步';
    const reason=({missingFirstValue:'缺少首值',sourceUnavailable:'来源不可用',channelDisconnected:'通道已断线',awaitingBaseline:'等待恢复基线'})[reading.coverage.pointAvailability];
    if(reason)return reading.state?`${reason} / 旧值陈旧`:reason;
  }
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
  const date = new Date(milliseconds + 8 * 3600000);
  return date.toISOString().slice(0, 19);
}
export function historyRange(from, through) {
  const parse = value => new Date(/(?:Z|[+-]\d{2}:\d{2})$/.test(value) ? value : value + '+08:00').getTime();
  const a = parse(from), b = parse(through);
  if (!Number.isFinite(a) || !Number.isFinite(b) || a >= b) throw new Error('起始时间必须早于结束时间。');
  const time = millis => ({seconds: String(Math.floor(millis / 1000)), nanos: ((millis % 1000) + 1000) % 1000 * 1000000});
  return {from: time(a), through: time(b)};
}
export function rangeFields(range) {
  return {fromSeconds: range.from.seconds, fromNanos: String(range.from.nanos), throughSeconds: range.through.seconds, throughNanos: String(range.through.nanos)};
}
export function plotSamples(samples, sharedRange) {
  const points = samples.filter(sample => ['float64', 'int64', 'uint64', 'decimal'].includes(sample.point?.value?.kind) && validValue(sample.point.value) && validTime(sample.point.receivedTime));
  if (!points.length) return null;
  const stamp = time => BigInt(time.seconds) * 1000000000n + BigInt(time.nanos);
  const stamps = points.map(sample => stamp(sample.point.receivedTime));
  const minimumTime = sharedRange ? stamp(sharedRange.from) : stamps.reduce((a, b) => a < b ? a : b);
  const maximumTime = sharedRange ? stamp(sharedRange.through) : stamps.reduce((a, b) => a > b ? a : b);
  // Keep integers exact until subtraction/scaling, including adjacent int64s.
  const decimal = value => {
    if (value.kind === 'decimal') return {coefficient: BigInt(value.coefficient), exponent: -value.scale};
    if (value.kind !== 'float64') return {coefficient: BigInt(value.value), exponent: 0};
    const [, sign, integer, fraction = '', exponent = '0'] = String(value.value).match(/^(-?)(\d+)(?:\.(\d+))?(?:e([+-]?\d+))?$/);
    return {coefficient: BigInt(sign + integer + fraction), exponent: Number(exponent) - fraction.length};
  };
  const values = points.map(sample => decimal(sample.point.value)), exponent = Math.min(...values.map(value => value.exponent));
  const scaled = values.map(value => value.coefficient * 10n ** BigInt(value.exponent - exponent));
  const minimum = scaled.reduce((a, b) => a < b ? a : b), maximum = scaled.reduce((a, b) => a > b ? a : b);
  const ratio = (a, b) => Number(a * 1000000n / b) / 1000000;
  const label = index => points[index].point.value.kind === 'float64' ? points[index].point.value.value : valueLabel(points[index].point.value);
  const span = maximumTime - minimumTime;
  return {minimum: label(scaled.indexOf(minimum)), maximum: label(scaled.indexOf(maximum)), points: points.map((sample, index) => ({
    x: span === 0n ? 320 : 48 + ratio(stamps[index] - minimumTime, span) * 544,
    y: maximum === minimum ? 100 : 16 + ratio(maximum - scaled[index], maximum - minimum) * 160,
    tone: qualityTone(sample.point.quality), label: `${formatPointTime(sample.point.receivedTime)} · ${valueLabel(sample.point.value)} · ${qualityLabel(sample.point.quality)}`
  }))};
}

export function validCalculatedSummary(sample, pointId) {
  const fields = ['schemaVersion','sourceKind','projectId','configRevision','pointId','definitionSha256','executionId','sequence','availability','value','quality','sourceTime','calculatedAt','errorCode'];
  if (!sample || Object.keys(sample).length !== fields.length || fields.some(key => !(key in sample)) || sample.schemaVersion !== 1 || sample.sourceKind !== 'calculated' || sample.pointId !== pointId || !validId(sample.projectId) || !validId(sample.configRevision) || !validId(sample.executionId) || !validUnsigned(sample.sequence) || sample.sequence === '0' || !/^[a-f0-9]{64}$/.test(sample.definitionSha256) || !validQuality(sample.quality) || sample.sourceTime !== null || !validTime(sample.calculatedAt) || typeof sample.errorCode !== 'string' || sample.errorCode.length > 64) return false;
  if (sample.availability === 'current' ? !validValue(sample.value) || sample.errorCode !== '' : sample.availability !== 'unavailable' || sample.value !== null || !sample.errorCode || sample.quality.validity !== 'bad') return false;
  return true;
}
export function validCalculatedHistory(sample, pointId) {
  if (!sample || typeof sample !== 'object') return false;
  const {dependencies, evidence, ...summary} = sample;
  if (!validCalculatedSummary(summary, pointId)) return false;
  if (!Array.isArray(sample.dependencies) || !sample.dependencies.length || sample.dependencies.length > 64 || new Set(sample.dependencies).size !== sample.dependencies.length || sample.dependencies.some(id => !validId(id) || id === pointId) || !Array.isArray(sample.evidence) || sample.evidence.length > 64 || new Set(sample.evidence.map(item => item.pointId)).size !== sample.evidence.length) return false;
  return sample.evidence.every(item => sample.dependencies.includes(item.pointId) && validId(item.nodeId) && validId(item.streamId) && validUnsigned(item.sourceGeneration) && item.sourceGeneration !== '0' && ['snapshotBoundary','increment'].includes(item.evidenceKind) && validUnsigned(item[item.evidenceKind === 'snapshotBoundary' ? 'nextSequence' : 'sequence']) && validValue(item.value) && validQuality(item.quality) && (item.sourceTime === null || validTime(item.sourceTime, true)) && validTime(item.receivedTime));
}
export const historyProjection = sample => sample.sourceKind === 'calculated' ? {pointId: sample.pointId, value: sample.value, quality: sample.quality, sourceTime: null, receivedTime: sample.calculatedAt} : sample.point;
export const normalizeHistorySample = sample => sample.sourceKind === 'calculated' ? {...sample, point: historyProjection(sample), inputSource: 'calculated'} : {...sample, inputSource: 'realtime'};

// Keep the received value intact in the list as well as in point details.
export function compactValueLabel(value) {
  if (!validValue(value)) return '—';
  if (value.kind === 'float64') {
    const number = value.value;
    if (number !== 0 && (Math.abs(number) < 0.01 || Math.abs(number) >= 1e12))
      return number.toExponential(2);
    return Number(number.toFixed(2)).toString();
  }
  if (value.kind === 'decimal' && value.scale > 2) {
    // Round the coefficient as an integer; never lose large decimal digits via Number.
    const coefficient = BigInt(value.coefficient), magnitude = coefficient < 0n ? -coefficient : coefficient;
    const divisor = 10n ** BigInt(value.scale - 2);
    const rounded = (magnitude + divisor / 2n) / divisor;
    if (magnitude !== 0n && magnitude < divisor)
      return Number(valueLabel(value)).toExponential(2);
    const digits = rounded.toString().padStart(3, '0');
    const fraction = digits.slice(-2).replace(/0+$/, '');
    return `${coefficient < 0n && rounded !== 0n ? '-' : ''}${digits.slice(0,-2)}${fraction ? '.' + fraction : ''}`;
  }
  return valueLabel(value);
}
