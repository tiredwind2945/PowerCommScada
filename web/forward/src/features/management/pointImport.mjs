export const MAX_IMPORT_BYTES = 2 * 1024 * 1024;
export const MAX_IMPORT_ERRORS = 1000;
export const IMPORT_COLUMNS = [
  {key: 'id', label: '点位 ID', required: true},
  {key: 'name', label: '点位名称', required: true},
  {key: 'type', label: 'IEC104 类型 TI（1 / 13）', required: true},
  {key: 'inputIoa', label: '采集 IOA', required: true},
  {key: 'outputIoa', label: '转发 IOA', required: true},
  {key: 'unit', label: '单位', required: false},
  {key: 'description', label: '描述', required: false},
];
export const IMPORT_STATE_LABELS = {queued: '排队中', parsing: '解析中', validating: '工程预检中', ready: '可提交草稿',
  failed: '任务失败', cancelling: '正在取消', cancelled: '已取消', committed: '已创建草稿'};

const required = (condition, message) => {if (!condition) throw new Error(message);};
const channels = project => project?.channels ?? [];
let importSessionSequence = 0;

export function parseImportProject(text) {
  const project = JSON.parse(text);
  required(project && typeof project === 'object' && !Array.isArray(project) && project.schemaVersion === 6, '追加导入需要 schema 6 工程。');
  required(Array.isArray(project.channels), '工程 channels 必须是数组。');
  return project;
}

export function inferImportFormat(fileName, current = 'csv') {
  const extension = fileName.split('.').at(-1)?.toLowerCase();
  required(!['xls', 'xlsm', 'xlsb', 'ods'].includes(extension), '仅支持 CSV / TSV / XLSX；不支持 XLS、XLSM、XLSB 或 ODS 文件。');
  return ['csv', 'tsv', 'xlsx'].includes(extension) ? extension : current;
}

export function importBytesToBase64(buffer) {
  const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
  required(bytes.byteLength > 0 && bytes.byteLength <= MAX_IMPORT_BYTES, '文件须非空且不超过 2 MiB。');
  let binary = '';
  for (let index = 0; index < bytes.length; index += 16384) binary += String.fromCharCode(...bytes.subarray(index, index + 16384));
  return btoa(binary);
}

export async function readImportFile(file, format = 'csv') {
  required(file && typeof file.name === 'string' && file.name.length > 0 && file.name.length <= 255, '文件名须为 1～255 个字符。');
  required(file.size > 0 && file.size <= MAX_IMPORT_BYTES, '文件须非空且不超过 2 MiB。');
  const inferred = inferImportFormat(file.name, format);
  const buffer = await file.arrayBuffer();
  return {format: inferred, file: {name: file.name, size: buffer.byteLength, contentBase64: importBytesToBase64(buffer)}};
}

export function createPointImportState({text, revision}) {
  parseImportProject(text);
  required(typeof revision === 'string', '请先读取工程草稿修订。');
  return {sessionId: ++importSessionSequence, baselineText: text, baselineRevision: revision, format: 'csv', file: null, inspection: null,
    sheetName: '', headerRow: 1, sheets: [],
    mapping: Object.fromEntries(IMPORT_COLUMNS.map(({key}) => [key, ''])), inputChannelId: '', outputChannelId: '',
    jobId: null, detail: null, preview: null, errors: null, offsets: {preview: 0, errors: 0},
    busy: null, requestId: 0, confirmed: false, error: null, jobMissing: false};
}

export function importChannelOptions(project, direction, query = '') {
  const needle = query.trim().toLocaleLowerCase();
  const matches = channels(project).filter(channel => channel && channel.enabled !== false && channel.protocol === 0
    && channel.role === (direction === 'input' ? 0 : 1)
    && channel.config?.type === (direction === 'input' ? 'iec104-client' : 'iec104-server')
    && typeof channel.id === 'string' && (!needle || `${channel.id} ${channel.name ?? ''}`.toLocaleLowerCase().includes(needle)));
  return {items: matches.slice(0, 20), total: matches.length};
}

export function defaultImportMapping(headers) {
  const aliases = {id: ['id', 'pointid'], name: ['name'], type: ['type'], inputIoa: ['inputioa'], outputIoa: ['outputioa'], unit: ['unit'], description: ['description']};
  return Object.fromEntries(IMPORT_COLUMNS.map(({key}) => {
    const matches = headers.filter(header => aliases[key].includes(String(header.name).trim().toLowerCase()));
    return [key, matches.length === 1 ? matches[0].index : ''];
  }));
}

export function importSelectionPatch(state, values) {
  const fileChanged = Object.hasOwn(values, 'file');
  const formatChanged = Object.hasOwn(values, 'format') && values.format !== state.format;
  const selectionChanged = (Object.hasOwn(values, 'sheetName') && values.sheetName !== state.sheetName)
    || (Object.hasOwn(values, 'headerRow') && values.headerRow !== state.headerRow);
  return {...values, confirmed: false, error: null,
    ...(fileChanged || formatChanged || selectionChanged ? {inspection: null, mapping: defaultImportMapping([])} : {}),
    ...(fileChanged || formatChanged ? {sheetName: '', headerRow: 1, sheets: []} : {})};
}

export function importInspectionPatch(state, inspection) {
  if (state.format !== 'xlsx') return {inspection, mapping: defaultImportMapping(inspection.headers)};
  const sheets = inspection.sheets ?? [];
  if (!inspection.source?.sheetName) {
    const selected = sheets.find(sheet => sheet.name === state.sheetName)
      ?? sheets.find(sheet => sheet.state === 'visible');
    return {inspection: null, sheets, sheetName: selected?.name ?? '', mapping: defaultImportMapping([]), confirmed: false};
  }
  required(inspection.source.sheetName === state.sheetName && inspection.source.headerRow === state.headerRow,
    '服务器返回的工作表或表头行与当前选择不一致，请重新读取。');
  return {inspection, sheets, mapping: defaultImportMapping(inspection.headers), confirmed: false};
}

export function pointImportConflict(state, {text, revision, serverRevision}) {
  return state && (state.baselineText !== text || state.baselineRevision !== revision || state.baselineRevision !== serverRevision)
    ? '工程文本或服务草稿修订已变化。导入字段与任务已保留；请取消或关闭本次导入，再读取最新草稿。' : '';
}

export function importInspectionBody(state) {
  required(state?.file && ['csv', 'tsv', 'xlsx'].includes(state.format), '请先选择 CSV / TSV / XLSX 文件。');
  const body = {format: state.format, fileName: state.file.name, contentBase64: state.file.contentBase64};
  if (state.format === 'xlsx' && state.sheetName !== '' && state.sheetName != null) {
    required(typeof state.sheetName === 'string' && state.sheetName.length > 0 && state.sheetName.length <= 128, '请选择有效工作表名称（最多 128 个字符）。');
    required(Number.isInteger(state.headerRow) && state.headerRow >= 1 && state.headerRow <= 1000, '表头行须为 1～1000 的整数。');
    body.sheetName = state.sheetName;
    body.headerRow = state.headerRow;
  }
  return body;
}

export function importCreationBody(state, context) {
  required(state && !state.jobId, '当前导入已有任务，请先处理或关闭。');
  required(!context.disabled, '当前不可创建导入任务，请先处理其他配置修改或恢复连接。');
  required(!pointImportConflict(state, context), pointImportConflict(state, context));
  const upload = importInspectionBody(state);
  required(state.inspection && state.inspection.source?.format === state.format && state.inspection.source?.fileName === state.file.name,
    '请先由服务器读取当前文件的列与样例。');
  if (state.format === 'xlsx') {
    required(typeof upload.sheetName === 'string' && upload.sheetName.length > 0, '请选择工作表并由服务器读取表头和样例。');
    required(state.inspection.source.sheetName === upload.sheetName && state.inspection.source.headerRow === upload.headerRow,
      '工作表或表头行已变化，请重新读取当前选择的列与样例。');
    required(state.inspection.headers.length > 0, '当前表头行没有可映射列，请调整表头行后重新读取。');
  }
  const indices = new Set(state.inspection.headers.map(header => header.index));
  const mapping = {};
  for (const column of IMPORT_COLUMNS) {
    const value = state.mapping[column.key];
    if (!column.required && (value === '' || value == null)) continue;
    required(Number.isInteger(value) && indices.has(value), `请选择${column.label}对应的文件列。`);
    mapping[column.key] = value;
  }
  const project = parseImportProject(context.text);
  for (const [direction, id] of [['input', state.inputChannelId], ['output', state.outputChannelId]]) {
    const matches = channels(project).filter(channel => channel?.id === id);
    required(matches.length === 1 && importChannelOptions({...project, channels: matches}, direction).total === 1,
      direction === 'input' ? '请选择现有启用的 IEC104 采集 Client。' : '请选择现有启用的 IEC104 转发 Server。');
  }
  return {...upload, expectedRevision: state.baselineRevision, mapping, inputChannelId: state.inputChannelId, outputChannelId: state.outputChannelId};
}

export function pointImportCommitError(state, context) {
  if (context.disabled) return '当前配置操作不可用，请先处理其他修改或恢复连接。';
  const conflict = pointImportConflict(state, context);
  if (conflict) return conflict;
  if (state?.jobMissing) return '任务已失效或服务已重启，请关闭本次导入后重新创建。';
  if (!state?.jobId || state.detail?.state !== 'ready') return '仅可提交服务端已完成预检的 ready 任务。';
  if (state.detail.baseRevision !== state.baselineRevision) return '导入任务基于其他草稿修订，不能覆盖当前草稿。';
  if (state.detail.statistics?.errorCount !== 0 || state.detail.preflight?.state !== 'passed') return '存在导入错误或工程预检未通过，不能提交。';
  if (!state.confirmed) return '请先确认追加范围；提交只创建草稿，不会应用运行配置。';
  return '';
}

export function pointImportAdoptionError(state, {text, revision, serverRevision, disabled}) {
  const configuration = state?.commitResult?.configuration;
  if (!configuration) return '尚未取得提交后的工程草稿。';
  if (state.baselineText !== text || state.baselineRevision !== revision) {
    return '导入提交期间编辑区已变化。当前文本已保留，请先导出需要的修改，再重新读取已提交草稿。';
  }
  if (serverRevision !== state.baselineRevision && serverRevision !== configuration.draftRevision) {
    return '服务草稿在导入提交后再次变化。当前文本已保留，请重新读取最新草稿。';
  }
  if (disabled) return '导入已提交；当前配置操作不可用，恢复后再同步编辑区。';
  return '';
}

export function importJobIsActive(job) {
  return ['queued', 'parsing', 'validating', 'cancelling'].includes(job?.state);
}

export function beginImportOperation(state, busy) {
  required(state && !state.busy, '已有导入请求正在执行。');
  return {...state, busy, requestId: state.requestId + 1, error: null};
}

export function acceptImportResponse(state, token, patch) {
  if (!state || state.sessionId !== token.sessionId || state.requestId !== token.requestId || (token.jobId && state.jobId !== token.jobId)) return state;
  return {...state, ...patch};
}

export function acceptImportPage(state, {sessionId, jobId, kind, offset}, page) {
  if (!state || state.sessionId !== sessionId || state.jobId !== jobId || state.offsets[kind] !== offset) return state;
  return {...state, [kind]: page};
}

export function importProgress(job) {
  const {bytesRead, bytesTotal, rowsRead} = job?.progress ?? {};
  return {bytesRead, bytesTotal, rowsRead,
    percent: Number.isFinite(bytesRead) && bytesRead >= 0 && Number.isFinite(bytesTotal) && bytesTotal > 0
      ? Math.max(0, Math.min(100, bytesRead / bytesTotal * 100)) : null};
}

export async function collectImportErrors(client, job) {
  const collected = [];
  let total = null;
  while (collected.length < MAX_IMPORT_ERRORS && (total == null || collected.length < total)) {
    const page = await client.pointImportErrors(job.id, collected.length, Math.min(100, MAX_IMPORT_ERRORS - collected.length));
    total = page.total;
    if (!page.items.length) break;
    collected.push(...page.items.slice(0, MAX_IMPORT_ERRORS - collected.length));
  }
  return {jobId: job.id, source: job.source, state: job.state, errorCount: job.statistics?.errorCount,
    maximumErrors: MAX_IMPORT_ERRORS, returnedErrors: collected.length,
    truncated: Boolean(job.statistics?.errorsTruncated) || Number(job.statistics?.errorCount) > collected.length,
    items: collected};
}
