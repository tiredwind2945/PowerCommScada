import {channelAcceptsBinding, beginMappingDraft, writeMappingDraft} from './mappingDraft.mjs';
import {iec61850AddressDefaults} from './iec61850Draft.mjs';

export const POINT_KINDS = ['状态', '测量'];
export const POINT_VALUE_TYPES = ['Boolean', 'Integer', 'Real'];

const clone = value => JSON.parse(JSON.stringify(value));
const items = (project, kind) => project?.[kind] ?? [];
const required = (condition, message) => { if (!condition) throw new Error(message); };
const enabled = record => record?.enabled !== false;

export function parsePointProject(text) {
  const project = JSON.parse(text);
  required(project && typeof project === 'object' && !Array.isArray(project), '工程必须是 JSON 对象。');
  required(project.schemaVersion === 6, '点定义编辑器仅支持 schemaVersion 6。');
  for (const kind of ['points', 'channels', 'bindings', 'mappings', 'mappingGroups', 'forwardRules']) {
    required(project[kind] === undefined || Array.isArray(project[kind]), `${kind} 必须是数组，请先修正工程 JSON。`);
  }
  return project;
}

export function pointValueTypes(kind) {
  return kind === 0 ? [0, 1] : kind === 1 ? [1, 2] : [];
}

function pointById(project, id) {
  required(typeof id === 'string' && id.trim().length > 0, '请选择点位稳定 ID。');
  const matches = items(project, 'points').filter(point => point?.id === id);
  required(matches.length === 1, '点位不存在或稳定 ID 重复，请先修正工程 JSON。');
  return matches[0];
}

export function pointReferences(project, id) {
  return {
    bindings: items(project, 'bindings').filter(binding => binding?.pointId === id),
    mappings: items(project, 'mappings').filter(mapping => mapping?.sourcePointId === id || mapping?.targetPointId === id),
  };
}

function withoutPoint(project, id) {
  return {...project,
    points: items(project, 'points').filter(point => point?.id !== id),
    bindings: items(project, 'bindings').filter(binding => binding?.pointId !== id),
    mappings: items(project, 'mappings').filter(mapping => mapping?.sourcePointId !== id && mapping?.targetPointId !== id),
  };
}

// This estimates graph reachability for the deletion preview, not protocol or runtime validity.
function routeReachability(project, route) {
  const inputs = new Set(items(project, 'bindings').filter(binding => binding && enabled(binding) && binding.mode === 0 && binding.channelId === route.sourceChannelId).map(binding => binding.pointId));
  const mappings = items(project, 'mappings').filter(mapping => mapping && enabled(mapping) && mapping.groupId === route.mappingGroupId);
  const edges = new Map();
  for (const mapping of mappings) {
    if (!edges.has(mapping.sourcePointId)) edges.set(mapping.sourcePointId, []);
    edges.get(mapping.sourcePointId).push(mapping.targetPointId);
  }
  const reachable = new Set(inputs), queue = [...inputs];
  for (let index = 0; index < queue.length; index += 1) {
    for (const target of edges.get(queue[index]) ?? []) {
      if (!reachable.has(target)) {reachable.add(target); queue.push(target);}
    }
  }
  return {
    inputs, reachable,
    outputs: items(project, 'bindings').filter(binding => binding && enabled(binding) && binding.mode === 1 && binding.channelId === route.targetChannelId && reachable.has(binding.pointId)),
    unreachableMappings: mappings.filter(mapping => !reachable.has(mapping.sourcePointId)),
  };
}

export function pointDeletionImpact(project, id) {
  pointById(project, id);
  const references = pointReferences(project, id);
  const bindingChannels = new Set(references.bindings.map(binding => binding.channelId));
  const mappingGroups = new Set(references.mappings.map(mapping => mapping.groupId));
  const after = withoutPoint(project, id);
  const affectedRoutes = items(project, 'forwardRules').filter(route => route &&
    (bindingChannels.has(route.sourceChannelId) || bindingChannels.has(route.targetChannelId) || mappingGroups.has(route.mappingGroupId)));
  const routes = affectedRoutes.map(route => {
    const beforeState = routeReachability(project, route), afterState = routeReachability(after, route);
    const retainedOutputs = new Set(afterState.outputs), previousUnreachable = new Set(beforeState.unreachableMappings);
    return {record: route,
      beforeInputCount: beforeState.inputs.size, afterInputCount: afterState.inputs.size,
      beforeOutputCount: beforeState.outputs.length, afterOutputCount: afterState.outputs.length,
      lostOutputBindings: beforeState.outputs.filter(binding => !retainedOutputs.has(binding)),
      lostReachablePointIds: [...beforeState.reachable].filter(pointId => !afterState.reachable.has(pointId)),
      newlyUnreachableMappings: afterState.unreachableMappings.filter(mapping => !previousUnreachable.has(mapping)),
    };
  });
  return clone({...references, routes});
}

export function devicePointChannel(project, channelId) {
  const matches = items(project, 'channels').filter(channel => channel?.id === channelId);
  const channel = matches.length === 1 ? matches[0] : null;
  return channel && channel.enabled !== false && channelAcceptsBinding(channel, 0) ? channel : null;
}

export function beginPointDraft({text, revision, mode = 'create', id, channelId}) {
  required(['create', 'copy', 'edit', 'delete'].includes(mode), '不支持的点定义编辑操作。');
  const project = parsePointProject(text);
  const defaults = {id: '', name: '', description: '', kind: 0, valueType: 0, unit: ''};
  const source = mode === 'create' ? null : pointById(project, id);
  const record = source ? {...defaults, ...clone(source)} : defaults;
  const draft = {mode, record, originalId: mode === 'edit' || mode === 'delete' ? id : undefined,
    sourceId: mode === 'copy' ? id : undefined, baselineText: text, baselineRevision: revision};
  if (channelId !== undefined) {
    const channel = devicePointChannel(project, channelId);
    required(mode === 'create' && channel, '设备新增点须选择唯一、启用的 IEC104 或 MMS 采集通道。');
    draft.channelId = channelId;
    draft.inputBinding = {id: '', enabled: true, address: channel.protocol === 0
      ? {type: 'iec104', ioa: '', typeId: 1} : iec61850AddressDefaults(0)};
  }
  if (mode === 'copy') draft.record.id = '';
  if (mode === 'edit') {
    draft.references = clone(pointReferences(project, id));
    draft.originalType = {kind: source.kind, valueType: source.valueType};
  }
  if (mode === 'delete') {draft.impact = pointDeletionImpact(project, id); draft.confirmed = false;}
  return draft;
}

export function pointDraftConflict(draft, text, revision) {
  return draft && (draft.baselineText !== text || draft.baselineRevision !== revision)
    ? '工程文本或草稿修订已变化。请取消本次点定义表单，再读取最新内容，避免覆盖其他修改。' : '';
}

export function writePointDraft({text, revision, draft}) {
  required(draft && ['create', 'copy', 'edit', 'delete'].includes(draft.mode), '未选择有效的点定义表单。');
  required(!pointDraftConflict(draft, text, revision), pointDraftConflict(draft, text, revision));
  const project = parsePointProject(text);
  const {mode, record, originalId} = draft;
  if (mode === 'delete') {
    pointById(project, originalId);
    required(draft.confirmed === true, '请先核对并确认点位、绑定、转换及路由的删除影响。');
    return JSON.stringify(withoutPoint(project, originalId), null, 2);
  }
  required(record && typeof record.id === 'string' && record.id.trim().length > 0, '请输入点位稳定 ID。');
  required(typeof record.name === 'string' && record.name.trim().length > 0, '请输入点位名称。');
  required(pointValueTypes(record.kind).includes(record.valueType), '状态点支持 Boolean 或 Integer；测量点支持 Integer 或 Real。');
  required(typeof record.description === 'string' && typeof record.unit === 'string', '点位描述和单位须为文本，可以留空。');
  if (mode === 'edit') {
    required(record.id === originalId, '已有点位的稳定 ID 不可修改。');
    const original = pointById(project, originalId);
    return JSON.stringify({...project, points: items(project, 'points').map(point => point?.id === originalId ? {...original, ...clone(record)} : point)}, null, 2);
  }
  required(!items(project, 'points').some(point => point?.id === record.id), '已有相同的点位稳定 ID，请使用新的 ID。');
  const nextText = JSON.stringify({...project, points: [...items(project, 'points'), clone(record)]}, null, 2);
  if (draft.channelId !== undefined) {
    required(mode === 'create' && devicePointChannel(project, draft.channelId), '采集通道不可用，请取消表单后核对设备。');
    required(draft.inputBinding && typeof draft.inputBinding === 'object', '请填写采集输入绑定。');
    const binding = beginMappingDraft({text: nextText, revision, kind: 'bindings'});
    binding.record = {...clone(draft.inputBinding), pointId: record.id, channelId: draft.channelId, mode: 0};
    // Only return a complete buffer after both existing writers accept it.
    return writeMappingDraft({text: nextText, revision, draft: binding});
  }
  return nextText;
}

export function pagePointRows(rows, offset = 0, limit = 25) {
  const safeLimit = Math.min(50, Math.max(1, Number.isInteger(limit) ? limit : 25));
  const safeOffset = Math.max(0, Math.min(Number.isInteger(offset) ? offset : 0, Math.max(0, Math.ceil(rows.length / safeLimit) - 1) * safeLimit));
  return {rows: rows.slice(safeOffset, safeOffset + safeLimit), total: rows.length, offset: safeOffset, limit: safeLimit};
}

export function pagePointRecords(project, query, offset = 0, limit = 25, channelId) {
  const bound = channelId === undefined ? null : new Set(items(project, 'bindings').filter(binding => binding?.channelId === channelId).map(binding => binding.pointId));
  const needle = query.trim().toLocaleLowerCase();
  const rows = items(project, 'points').filter(point => point && typeof point === 'object' &&
    (!bound || bound.has(point.id)) &&
    (!needle || ['id', 'name', 'description', 'unit'].some(field => String(point[field] ?? '').toLocaleLowerCase().includes(needle))));
  return pagePointRows(rows, offset, limit);
}
