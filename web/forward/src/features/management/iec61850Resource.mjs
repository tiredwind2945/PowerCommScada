import {importBytesToBase64} from './pointImport.mjs';

export const MAX_SCL_BYTES = 2 * 1024 * 1024;
export const MAX_SCL_TOTAL_BYTES = 4 * 1024 * 1024;
const required = (condition, message) => {if (!condition) throw new Error(message);};
const object = value => value && typeof value === 'object' && !Array.isArray(value);
let session = 0;

export function parseResourceProject(text) {
  const project = JSON.parse(text);
  required(object(project) && project.schemaVersion === 6, 'SCL 资源需要 schema 6 工程。');
  required(project.iec61850Resources === undefined || Array.isArray(project.iec61850Resources), 'iec61850Resources 须为数组。');
  required(project.channels === undefined || Array.isArray(project.channels), 'channels 须为数组。');
  return project;
}

export function createResourceState({text, revision, mode = 'upload', resource}) {
  parseResourceProject(text);
  required(typeof revision === 'string', '请先读取工程草稿修订。');
  return {sessionId: ++session, requestId: 0, baselineText: text, baselineRevision: revision,
    mode, file: resource ? {name: resource.fileName, contentBase64: resource.contentBase64} : null,
    resourceId: resource?.id ?? null, inspection: null, busy: null, error: null, confirmed: false};
}

export function resourceDraftConflict(state, text, revision) {
  return state && (state.baselineText !== text || state.baselineRevision !== revision)
    ? '工程文本或草稿修订已变化，SCL 表单已保留。请关闭表单，核对工程后重新操作。' : '';
}

export async function readSclFile(file) {
  required(file && typeof file.name === 'string' && file.name.length > 0 && file.name.length <= 255, 'SCL 文件名须为 1～255 个字符。');
  required(file.size > 0 && file.size <= MAX_SCL_BYTES, 'SCL 原件须非空且不超过 2 MiB。');
  const bytes = await file.arrayBuffer();
  return {name: file.name, size: bytes.byteLength, contentBase64: importBytesToBase64(bytes)};
}

export function acceptResourceResponse(state, token, patch) {
  return state && state.sessionId === token.sessionId && state.requestId === token.requestId ? {...state, ...patch} : state;
}

function resourceBytes(resource) {
  required(object(resource) && typeof resource.id === 'string' && /^[a-f0-9]{64}$/.test(resource.id) && resource.sha256 === resource.id,
    'SCL 资源缺少有效 SHA256 标识，请重新执行服务器解析。');
  required(typeof resource.fileName === 'string' && resource.fileName.length > 0 && resource.fileName.length <= 255, 'SCL 文件名非法。');
  required(typeof resource.contentBase64 === 'string' && resource.contentBase64.length % 4 === 0
    && /^[A-Za-z0-9+/]*={0,2}$/.test(resource.contentBase64), 'SCL 原件须为有效 Base64。');
  const length = resource.contentBase64.length * 3 / 4 - (resource.contentBase64.endsWith('==') ? 2 : resource.contentBase64.endsWith('=') ? 1 : 0);
  required(length > 0 && length <= MAX_SCL_BYTES, 'SCL 原件须非空且不超过 2 MiB。');
  return length;
}

export function resourceReferences(project, id) {
  if (typeof id !== 'string' || !id) return [];
  return (project?.channels ?? []).filter(channel => channel?.config?.scdResourceId === id);
}

export function writeResourceDraft({text, revision, state}) {
  required(state && !state.busy, '请等待 SCL 请求完成。');
  required(!resourceDraftConflict(state, text, revision), resourceDraftConflict(state, text, revision));
  const project = parseResourceProject(text), resources = project.iec61850Resources ?? [];
  if (state.mode === 'delete') {
    required(state.confirmed, '请先确认删除未引用的 SCL 资源。');
    required(resources.filter(item => item?.id === state.resourceId).length === 1, 'SCL 资源不存在或 ID 重复。');
    required(resourceReferences(project, state.resourceId).length === 0, 'SCL 资源仍被通道引用，请先处理全部引用（包括禁用通道）。');
    return JSON.stringify({...project, iec61850Resources: resources.filter(item => item?.id !== state.resourceId)}, null, 2);
  }
  required(state.mode === 'upload' && state.inspection?.resource, '请先读取原件并执行服务器解析。');
  const resource = state.inspection.resource;
  const length = resourceBytes(resource);
  required(state.file?.contentBase64 === resource.contentBase64, '解析结果与所选原件不一致，请重新解析。');
  const matches = resources.filter(item => item?.id === resource.id);
  required(matches.length <= 1, '工程中 SCL 资源 ID 重复，请先修正 JSON。');
  if (matches.length) {
    required(matches[0].contentBase64 === resource.contentBase64 && matches[0].sha256 === resource.sha256, '已有资源标识与原件不一致，请先修正工程。');
    return text;
  }
  required(resources.length < 4, '最多保留 4 个 SCL 资源；请先删除未引用原件。');
  const total = resources.reduce((sum, item) => sum + resourceBytes(item), length);
  required(total <= MAX_SCL_TOTAL_BYTES, 'SCL 原件合计不能超过 4 MiB。');
  return JSON.stringify({...project, iec61850Resources: [...resources, resource]}, null, 2);
}

export function pageCatalog(catalog, kind, query = '', offset = 0) {
  const needle = query.toLocaleLowerCase();
  const matches = (catalog?.[kind] ?? []).filter(item => !needle || Object.values(item).some(value => String(value).toLocaleLowerCase().includes(needle)));
  const start = Number.isInteger(offset) && offset >= 0 && offset < matches.length ? offset : 0;
  return {items: matches.slice(start, start + 25), total: matches.length, offset: start, limit: 25};
}
