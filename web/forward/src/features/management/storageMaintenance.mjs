export const STORAGE_POLICY_FIELDS = {
  revisionCount: {label: '配置历史保留数量', minimum: 2, maximum: 1000},
  operationsDays: {label: '已完成操作保留天数', minimum: 1, maximum: 3650},
  operationsCount: {label: '已完成操作保留数量', minimum: 1, maximum: 100000},
  auditDays: {label: '审计保留天数', minimum: 1, maximum: 3650},
  auditCount: {label: '审计保留数量', minimum: 1, maximum: 1000000},
  importHistoryDays: {label: '导入来源保留天数', minimum: 1, maximum: 3650},
  importHistoryCount: {label: '导入来源保留数量', minimum: 1, maximum: 100000},
  logsDays: {label: '运行日志保留天数', minimum: 1, maximum: 3650},
  logsCount: {label: '运行日志保留数量', minimum: 1, maximum: 2000},
  autoMaintenanceEnabled: {label: '启用自动历史维护（按留存策略不可撤销清理历史；不清理事件和补发队列）', type: 'boolean'},
  autoMaintenanceIntervalMinutes: {label: '自动维护间隔（分钟）', minimum: 5, maximum: 1440},
  autoMaintenanceBatchRows: {label: '每轮自动维护最多清理行数', minimum: 10, maximum: 1000},
  lowSpaceWarningMiB: {label: '磁盘空间预警阈值（MiB）', minimum: 64, maximum: 8192},
};
export const STORAGE_RECORD_KINDS = {revisions: '配置历史', operations: '配置操作', audit: '操作审计', importHistory: '导入来源', logs: '运行日志'};
const required = (condition, message) => {if (!condition) throw new Error(message);};
const clone = value => JSON.parse(JSON.stringify(value));

export function validateStoragePolicy(policy) {
  required(policy && typeof policy === 'object' && !Array.isArray(policy)
    && Object.keys(policy).length === Object.keys(STORAGE_POLICY_FIELDS).length
    && Object.keys(policy).every(key => Object.hasOwn(STORAGE_POLICY_FIELDS, key)), '存储策略须提供全部保留及自动维护字段，且不能包含未知字段。');
  for (const [key, {label, minimum, maximum, type}] of Object.entries(STORAGE_POLICY_FIELDS)) {
    if (type === 'boolean') {required(typeof policy[key] === 'boolean', `${label}须为布尔值。`); continue;}
    required(Number.isInteger(policy[key]) && policy[key] >= minimum && policy[key] <= maximum, `${label}须为 ${minimum}～${maximum} 的整数。`);
  }
  return policy;
}

export function beginStorageDraft({snapshot, draftRevision, mode}) {
  required(snapshot && typeof snapshot.policyRevision === 'string' && /^\d+$/.test(snapshot.policyRevision), '请先读取服务器存储状态。');
  required(typeof draftRevision === 'string' && draftRevision.length > 0, '请先读取工程草稿版本。');
  required(['policy', 'maintenance'].includes(mode), '不支持的存储操作。');
  required(snapshot.preview && typeof snapshot.preview === 'object' && !Array.isArray(snapshot.preview), '请先读取服务器维护预览。');
  validateStoragePolicy(snapshot.policy);
  return {mode, policy: clone(snapshot.policy), preview: clone(snapshot.preview), baselineDraftRevision: draftRevision,
    baselinePolicyRevision: snapshot.policyRevision, confirmed: false, pending: false};
}

export function storageDraftConflict(state, snapshot, draftRevision) {
  if (!state) return '';
  if (state.baselineDraftRevision !== draftRevision) return '工程草稿已变化，存储表单已保留。请取消本次操作并重新读取预览。';
  if (state.baselinePolicyRevision !== snapshot?.policyRevision) return '存储策略已变化，存储表单已保留。请取消本次操作并重新读取策略和预览。';
  return '';
}

export function storageWriteRequest({state, snapshot, draftRevision}) {
  required(state && ['policy', 'maintenance'].includes(state.mode), '请先选择存储操作。');
  required(!state.pending, '存储请求正在执行。');
  const conflict = storageDraftConflict(state, snapshot, draftRevision);
  required(!conflict, conflict);
  const revisions = {expectedDraftRevision: state.baselineDraftRevision, expectedPolicyRevision: state.baselinePolicyRevision};
  if (state.mode === 'policy') return {...revisions, policy: clone(validateStoragePolicy(state.policy))};
  required(state.preview && typeof state.preview === 'object', '请先读取维护预览。');
  required(state.confirmed === true, '请先核对维护预览并明确确认。');
  return {...revisions, confirm: true};
}

export function storageBytes(value) {
  if (value === null || value === undefined || !/^\d+$/.test(String(value))) return '不可用';
  const bytes = BigInt(value);
  const unit = 1048576n;
  return `${bytes / unit}.${String((bytes % unit) * 100n / unit).padStart(2, '0')} MiB（${String(value)} 字节）`;
}
