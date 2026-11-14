import {formatBeijingPointTime} from '../data/model.mjs';

export {kindLabel} from '../data/model.mjs';
export {formatBeijingPointTime};

// Compact presentation only: full nanoseconds and source precision/trust remain
// readable in the technical details and the original report is never modified.
export const compactDiagnosticTime = time => formatBeijingPointTime(time).replace(/(\.\d{3})\d{6}( UTC\+8)/, '$1$2');
export function diagnosticQueryTime(value) {
  const milliseconds = Date.parse(value);
  if (!Number.isFinite(milliseconds)) return '时间格式无效';
  const seconds = Math.floor(milliseconds / 1000);
  return compactDiagnosticTime({seconds: String(seconds), nanos: (milliseconds - seconds * 1000) * 1000000});
}
export function diagnosticVersionSummary({published, runtime}) {
  if (!published.revisionId) return {tone: 'warning', label: '尚无已发布版本'};
  const versions = [runtime?.expectedRevision, runtime?.reportedRevision, runtime?.snapshot?.configRevision];
  const mismatches = versions.filter(value => value && value !== published.revisionId).length;
  if (mismatches) return {tone: 'bad', label: `${mismatches} 项与已发布版本不一致`};
  if (versions.some(value => !value)) return {tone: 'warning', label: '版本信息不完整'};
  return {tone: 'good', label: '三项与已发布版本一致'};
}
export function diagnosticQualityTone(quality) {
  if (!quality) return 'warning';
  if (quality.validity === 'bad') return 'bad';
  return quality.validity === 'good' && quality.freshness === 'fresh' && !quality.test && !quality.substituted ? 'good' : 'warning';
}
