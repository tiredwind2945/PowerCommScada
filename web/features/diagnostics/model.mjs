import {formatPointTime, exactPointTime, qualityLabel} from '../screens/presentation.mjs';
export {formatPointTime, exactPointTime, qualityLabel};

export const availabilityLabels = Object.freeze({no_observation: '没有可核对的观测', offline: '节点连接离线', awaiting_sync: '待同步', current: '本次观测已同步', stale: '陈旧观测'});
export const sourceStatusLabels = Object.freeze({missing: '没有来源', disabled: '来源均已停用', ambiguous: '多个启用来源冲突', enabled: '唯一启用来源'});
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
export const validUnsigned = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$(?![\s\S])/.test(value) && BigInt(value) <= 18446744073709551615n;
const signed = value => typeof value === 'string' && /^(0|-?[1-9][0-9]{0,18})$(?![\s\S])/.test(value) && BigInt(value) >= -9223372036854775808n && BigInt(value) <= 9223372036854775807n;
const text = value => typeof value === 'string' && value.length <= 131072;
const nullableId = value => value === null || validId(value);
const keys = (value, fields) => !!value && typeof value === 'object' && !Array.isArray(value) && fields.every(field => Object.hasOwn(value, field)) && Object.keys(value).length === fields.length;
const validTime = (value, source = false) => keys(value, source ? ['seconds', 'nanos', 'precision', 'trust'] : ['seconds', 'nanos']) && signed(value.seconds) && Number.isInteger(value.nanos) && value.nanos >= 0 && value.nanos <= 999999999 && (!source || ['second', 'millisecond', 'microsecond', 'nanosecond', 'unknown'].includes(value.precision) && ['trusted', 'untrusted'].includes(value.trust));
const validQuality = value => keys(value, ['validity', 'freshness', 'test', 'substituted', 'raw']) && ['good', 'suspect', 'bad'].includes(value.validity) && ['fresh', 'stale', 'unknown'].includes(value.freshness) && typeof value.test === 'boolean' && typeof value.substituted === 'boolean' && (value.raw === null || keys(value.raw, ['protocol', 'bits']) && text(value.raw.protocol) && validUnsigned(value.raw.bits));
const validPoint = (value, pointId) => keys(value, ['pointId', 'bindingId', 'channelId', 'sourceGeneration', 'quality', 'sourceTime', 'receivedTime']) && value.pointId === pointId && validId(value.bindingId) && validId(value.channelId) && validUnsigned(value.sourceGeneration) && validQuality(value.quality) && (value.sourceTime === null || validTime(value.sourceTime, true)) && validTime(value.receivedTime);
const validSnapshot = (value, pointId) => keys(value, ['configRevision', 'instanceId', 'streamId', 'snapshotId', 'sessionEpoch', 'nextSequence', 'availability', 'expectedSourceGeneration', 'point']) && ['configRevision', 'instanceId', 'streamId', 'snapshotId'].every(field => validId(value[field])) && validUnsigned(value.sessionEpoch) && validUnsigned(value.nextSequence) && ['current', 'stale'].includes(value.availability) && (value.expectedSourceGeneration === null || validUnsigned(value.expectedSourceGeneration)) && (value.point === null || validPoint(value.point, pointId));

export function validateDiagnosticReport(value, projectId, pointId) {
  if (!keys(value, ['schemaVersion', 'projectId', 'pointId', 'published', 'availability', 'issues', 'runtime']) || value.schemaVersion !== 1 || value.projectId !== projectId || value.pointId !== pointId || !validId(projectId) || !validId(pointId) || !Object.hasOwn(availabilityLabels, value.availability) || !Array.isArray(value.issues) || value.issues.length > 64 || value.issues.some(issue => typeof issue !== 'string' || !issue.length || issue.length > 128) || new Set(value.issues).size !== value.issues.length) return false;
  const published = value.published;
  if (!keys(published, ['revisionId', 'name', 'unit', 'valueKind', 'sourceStatus', 'sources']) || !nullableId(published.revisionId) || !['name', 'unit', 'valueKind'].every(field => text(published[field])) || !Object.hasOwn(sourceStatusLabels, published.sourceStatus) || !Array.isArray(published.sources) || published.sources.length > 64 || published.sources.some(source => !keys(source, ['nodeId', 'channelId', 'channelName', 'bindingId', 'enabled']) || !['nodeId', 'channelId', 'bindingId'].every(field => validId(source[field])) || !text(source.channelName) || typeof source.enabled !== 'boolean')) return false;
  if (new Set(published.sources.map(source => JSON.stringify([source.nodeId, source.channelId, source.bindingId]))).size !== published.sources.length) return false;
  const enabled = published.sources.filter(source => source.enabled), status = !published.sources.length ? 'missing' : !enabled.length ? 'disabled' : enabled.length > 1 ? 'ambiguous' : 'enabled';
  if (published.sourceStatus !== status) return false;
  const runtime = value.runtime;
  if (runtime !== null && (!keys(runtime, ['nodeId', 'nodeOnline', 'projectRegistered', 'expectedRevision', 'reportedRevision', 'authenticatedSessionEpoch', 'snapshot']) || enabled.length !== 1 || runtime.nodeId !== enabled[0].nodeId || typeof runtime.nodeOnline !== 'boolean' || typeof runtime.projectRegistered !== 'boolean' || !nullableId(runtime.expectedRevision) || !nullableId(runtime.reportedRevision) || !validUnsigned(runtime.authenticatedSessionEpoch) || runtime.snapshot !== null && !validSnapshot(runtime.snapshot, pointId))) return false;
  if (enabled.length !== 1 && (runtime !== null || value.availability !== 'no_observation')) return false;
  // "Current" is a synchronization claim. Quality and source time remain
  // independent facts, including bad quality or a missing source timestamp.
  if (value.availability === 'current') {
    const source = enabled[0], snapshot = runtime?.snapshot, point = snapshot?.point;
    if (!published.revisionId || !runtime?.nodeOnline || !runtime.projectRegistered || runtime.expectedRevision !== published.revisionId || runtime.reportedRevision !== published.revisionId || runtime.authenticatedSessionEpoch === '0' || !snapshot || snapshot.configRevision !== published.revisionId || snapshot.availability !== 'current' || snapshot.sessionEpoch !== runtime.authenticatedSessionEpoch || !snapshot.expectedSourceGeneration || snapshot.expectedSourceGeneration === '0' || !point || point.bindingId !== source.bindingId || point.channelId !== source.channelId || point.sourceGeneration !== snapshot.expectedSourceGeneration || point.quality.freshness !== 'fresh') return false;
  }
  return true;
}

export const availabilityTone = availability => availability === 'current' ? 'good' : ['offline', 'stale'].includes(availability) ? 'bad' : 'warning';
export function diagnosticErrorMessage(error) {
  if (error?.status === 401) return '会话已失效，请重新登录。';
  if (error?.status === 403) return '当前会话没有此工程或点位的诊断读取权限。';
  if (error?.status === 404) return '当前已发布工程或逻辑点不存在。';
  if (error?.status === 409) return '查询期间已发布版本发生变化，请重新读取点表后诊断。';
  if (error?.status === 0) return '诊断查询未完成，请重新查询。';
  return error?.message || '诊断查询暂不可用，请重新查询。';
}

const issueLabels = Object.freeze({
  missing_source: '没有已发布来源', disabled_source: '已发布来源均已停用', ambiguous_source: '多个启用来源冲突', no_published_revision: '尚无已发布版本',
  node_offline: '节点认证连接离线', project_not_registered: '当前认证连接未登记此工程', expected_revision_mismatch: '连接期望版本与中心已发布版本不一致', reported_revision_mismatch: '本次连接声明版本与中心已发布版本不一致',
  awaiting_sync: '等待可信点快照同步', no_observation: '尚无可信观测', snapshot_revision_mismatch: '点快照版本与中心已发布版本不一致', session_epoch_mismatch: '快照与认证会话代次不一致', stale_observation: '保留的点快照已陈旧',
  point_missing: '快照尚无此逻辑点', binding_mismatch: '观测绑定与已发布来源不一致', channel_mismatch: '观测通道与已发布来源不一致', source_generation_mismatch: '观测来源代次与快照期望不一致', quality_stale: '观测质量标记陈旧', quality_unknown: '观测质量新鲜度未知'
});
export const issueLabel = issue => Object.hasOwn(issueLabels, issue) ? `${issueLabels[issue]}（${issue}）` : issue;

export const issueDescription = issue => Object.hasOwn(issueLabels, issue) ? issueLabels[issue] : issue;
