// Display helpers preserve the wire model's exact values and time precision.
const statuses = {
  static: '静态图元', current: '当前有效', unknown: '待同步', stale: '陈旧',
  bad: '质量无效', test: '测试数据', substituted: '替代值', suspect: '质量可疑',
  intermediate: '中间态', indeterminate: '不确定态'
};
export function statusLabel(status) { return statuses[status] || '状态未知'; }
export function qualityLabel(quality) {
  if (!quality) return '质量未知';
  const labels = [{good: '良好', suspect: '可疑', bad: '无效'}[quality.validity] || '有效性未知'];
  if (quality.freshness !== 'fresh') labels.push(quality.freshness === 'stale' ? '陈旧' : '新鲜度未知');
  if (quality.test) labels.push('测试');
  if (quality.substituted) labels.push('替代');
  if (quality.raw?.protocol === 'iec104-bcr' && /^(0|[1-9][0-9]*)$/.test(quality.raw.bits) && BigInt(quality.raw.bits) <= 255n) {
    const bits = Number(quality.raw.bits);
    labels.push(`BCR 序号 ${bits & 31}`);
    if (bits & 32) labels.push('进位 CY');
    if (bits & 64) labels.push('调整 CA');
    if (bits & 128) labels.push('无效 IV');
  }
  return labels.join(' · ');
}
export function exactPointTime(time) {
  if (!time) return '缺失';
  if (typeof time.seconds !== 'string' || !/^-?(0|[1-9][0-9]*)$/.test(time.seconds)
      || !Number.isInteger(time.nanos) || time.nanos < 0 || time.nanos > 999999999) return '时间格式无效';
  return `秒 ${time.seconds} · 纳秒 ${String(time.nanos).padStart(9, '0')}`;
}
export function formatPointTime(time) {
  const exact = exactPointTime(time);
  if (exact === '缺失') return '缺失';
  if (exact === '时间格式无效') return exact;
  const seconds = BigInt(time.seconds);
  const milliseconds = seconds * 1000n;
  let text = exact;
  // Date is only used for a bounded readable presentation. Exact seconds and
  // nanoseconds remain separate and never pass through a floating-point value.
  if (milliseconds >= -8640000000000000n && milliseconds <= 8640000000000000n) {
    text = `${new Date(Number(milliseconds)).toISOString().replace(/\.\d{3}Z$/, '').replace('T', ' ')}.${String(time.nanos).padStart(9, '0')} UTC`;
  }
  if ('precision' in time) text += ` · ${{second: '秒精度', millisecond: '毫秒精度', microsecond: '微秒精度', nanosecond: '纳秒精度', unknown: '精度未知'}[time.precision] || '精度未知'}`;
  if ('trust' in time) text += time.trust === 'trusted' ? ' · 可信' : ' · 不可信';
  return text;
}
export function pointKindLabel(kind) {
  return {singlePoint: '单点状态', doublePoint: '双点状态', int64: '有符号 64 位整数',
    uint64: '无符号 64 位整数', float64: '浮点数', decimal: '精确十进制',
    enumeration: '枚举', text: '文本'}[kind] || '未知类型';
}
export function usesValueLegend(scene) {
  return scene.elements.filter(element=>element.binding||Object.keys(element.statusBindings||{}).length)
    .every(element=>['text','value'].includes(element.kind)&&!Object.keys(element.statusBindings||{}).length);
}
