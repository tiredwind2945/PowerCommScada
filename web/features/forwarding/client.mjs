import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId, validVersion, validateConfiguration} from './model.mjs';

const exact = (value, fields) => value && typeof value === 'object' && !Array.isArray(value) && Object.keys(value).length === fields.length && fields.every(field => Object.hasOwn(value, field));
const fail = message => { throw new ScadaApiError(502, message); };

export function createForwardingClient(context, fetcher = globalThis.fetch) {
  // Large quick-generation drafts page the full source set and may save a
  // tens-of-megabytes configuration; per-request timeouts need the same headroom.
  const request = createScadaRequester(fetcher, {timeoutMs: 240000});
  const query = fields => new URLSearchParams({projectId: context.projectId, ...fields}).toString();
  const scope = draft => {
    if (!validId(context.projectId) || draft && !validId(context.revisionId)) throw new ScadaApiError(400, '先选择有效工程与草稿修订。');
  };
  function configuration(body, draft) {
    if (!exact(body, ['schemaVersion', 'projectId', 'revisionId', 'revisionRowVersion', 'configurationRowVersion', 'contentSha256', 'configuration']) || body.schemaVersion !== 1 || body.projectId !== context.projectId || !validId(body.revisionId) || draft && body.revisionId !== context.revisionId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion === '0' || !validVersion(body.configurationRowVersion) || typeof body.contentSha256 !== 'string' || !/^[0-9a-f]{64}$(?![\s\S])/.test(body.contentSha256) || body.configuration?.projectId !== context.projectId || validateConfiguration(body.configuration).length) fail('转发配置的范围、版本或内容不匹配。');
    return body;
  }
  function receipt(body, operationId) {
    if (!exact(body, ['schemaVersion', 'projectId', 'revisionId', 'operationId', 'configurationRowVersion', 'revisionRowVersion', 'contentSha256', 'replayed']) || body.schemaVersion !== 1 || body.projectId !== context.projectId || body.revisionId !== context.revisionId || body.operationId !== operationId || !validVersion(body.configurationRowVersion) || body.configurationRowVersion === '0' || !validVersion(body.revisionRowVersion) || body.revisionRowVersion === '0' || typeof body.replayed !== 'boolean' || typeof body.contentSha256 !== 'string' || !/^[0-9a-f]{64}$(?![\s\S])/.test(body.contentSha256)) fail('保存凭证与转发操作范围不匹配，请查询原操作。');
    return body;
  }
  function sourcePage(body, {afterPointId, nodeId, limit}) {
    if (!exact(body, ['schemaVersion', 'projectId', 'revisionId', 'revisionRowVersion', 'nodes', 'points', 'nextAfterPointId']) || body.schemaVersion !== 1 || body.projectId !== context.projectId || body.revisionId !== context.revisionId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion === '0' || !Array.isArray(body.nodes) || body.nodes.length > 256 || !Array.isArray(body.points) || body.points.length > limit || typeof body.nextAfterPointId !== 'string' || body.nextAfterPointId !== '' && !validId(body.nextAfterPointId)) fail('转发源点目录的范围、版本或分页不匹配。');
    const nodeIds = new Set();
    for (const node of body.nodes) {
      if (!exact(node, ['nodeId']) || !validId(node.nodeId) || nodeIds.has(node.nodeId)) fail('转发执行节点候选无效或重复。');
      nodeIds.add(node.nodeId);
    }
    let previous = afterPointId;
    const pointTypes = ['single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text'];
    const statuses = ['active', 'disabled', 'unbound', 'ambiguous', 'unsupported'];
    for (const point of body.points) {
      if (!exact(point, ['pointId', 'name', 'type', 'unit', 'sourceStatus', 'sources',...(point.sourceKind==='calculated'?['sourceKind','valueType']:[])]) || !validId(point.pointId) || point.pointId <= previous || typeof point.name !== 'string' || !point.name.trim() || point.name.length > 200 || typeof point.unit !== 'string' || point.unit.length > 32 || !pointTypes.includes(point.type) || !statuses.includes(point.sourceStatus) || !Array.isArray(point.sources) || point.sources.length > 16) fail('转发源点字段、语义或分页顺序无效。');
      const bindingIds = new Set();
      for (const source of point.sources) {
        if (!exact(source, ['bindingId', 'channelId', 'nodeId', 'enabled', 'ioa', 'typeId']) || !validId(source.bindingId) || !validId(source.channelId) || typeof source.nodeId !== 'string' || source.nodeId !== '' && !validId(source.nodeId) || typeof source.enabled !== 'boolean' || !Number.isInteger(source.ioa) || source.ioa < 0 || source.ioa > 16777215 || !Number.isInteger(source.typeId) || source.typeId < 0 || source.typeId > 255 || bindingIds.has(source.bindingId)) fail('转发源绑定的身份、节点或协议地址无效。');
        bindingIds.add(source.bindingId);
      }
      const calculated=point.sourceKind==='calculated';if(calculated&&(!['boolean','int64','float64'].includes(point.valueType)||point.sources.length||point.sourceStatus!=='active'||(point.valueType==='boolean'?point.type!=='single_point':point.type!=='analog')))fail('计算来源类型或快照无效。');
      const writers = point.sources.filter(source => source.enabled);
      if (!calculated&&point.sourceStatus === 'active' && (writers.length !== 1 || !nodeIds.has(writers[0].nodeId))) fail('启用转发源点没有唯一已核验的节点来源。');
      if (!calculated&&nodeId && !point.sources.some(source => source.nodeId === nodeId)) fail('返回的源点超出所选执行节点。');
      previous = point.pointId;
    }
    if (body.nextAfterPointId !== '' && (!body.points.length || body.nextAfterPointId !== previous)) fail('转发源点分页游标无效。');
    return {...body, points: body.points.map(point => ({id: point.pointId, name: point.name, type: point.type, unit: point.unit, sourceStatus: point.sourceStatus, inputs: point.sources,...(point.sourceKind==='calculated'?{sourceKind:point.sourceKind,valueType:point.valueType}:{})}))};
  }
  return {
    async draft(signal) { scope(true); return configuration(await request(`/api/v1/forwarding/draft?${query({revisionId: context.revisionId})}`, {signal}), true); },
    async published(signal) { scope(false); return configuration(await request(`/api/v1/forwarding/published?${query({})}`, {signal}), false); },
    async inspectRcd(contentBase64, signal) {
      scope(true);
      if (typeof contentBase64 !== 'string' || !contentBase64 || contentBase64.length > 1398104 || !/^[A-Za-z0-9+/]+={0,2}$/.test(contentBase64)) throw new ScadaApiError(400, 'RCD 文件无效或超过 1 MiB。');
      const body=await request('/api/v1/forwarding/inspect-rcd',{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,contentBase64})});
      if(body?.schemaVersion!==1||body.projectId!==context.projectId||body.revisionId!==context.revisionId||!validVersion(body.revisionRowVersion)||body.revisionRowVersion==='0'||!Array.isArray(body.rows)||body.rows.length>12000||body.ignoredCompositeSections!==true||typeof body.compositeClassificationUncertain!=='boolean')fail('RCD 检查结果的工程范围或内容无法核验。');
      for(const row of body.rows){if(!row||!['yx','yc','yk','yt'].includes(row.kind)||!Number.isSafeInteger(row.outputNumber)||typeof row.reference!=='string'||row.reference.length>8192||typeof row.description!=='string'||row.description.length>8192||typeof row.type!=='string'||row.type.length>8192||typeof row.composite!=='boolean'||typeof row.duplicateOutput!=='boolean'||body.compositeClassificationUncertain&&!row.composite)fail('RCD 记录无效，无法核验。');if(row.kind==='yx'&&(typeof row.polarity!=='string'||typeof row.timeTag!=='boolean'))fail('RCD 遥信参数无效。');if(row.kind==='yc'&&(!Number.isFinite(row.factor)||!Number.isFinite(row.offset)||!Number.isFinite(row.threshold)||typeof row.timeTag!=='boolean'))fail('RCD 遥测参数无效。');}
      return body;
    },
    async sources({afterPointId = '', nodeId = '', q = '', limit = 64} = {}, signal) {
      scope(true);
      if (afterPointId !== '' && !validId(afterPointId) || nodeId !== '' && !validId(nodeId) || typeof q !== 'string' || q.length > 128 || /[\u0000-\u001f\u007f]/.test(q) || !Number.isInteger(limit) || limit < 1 || limit > 128) throw new ScadaApiError(400, '源点检索范围或分页参数无效。');
      const search = query({revisionId: context.revisionId, limit: String(limit), ...(afterPointId ? {afterPointId} : {}), ...(nodeId ? {nodeId} : {}), ...(q ? {q} : {})});
      return sourcePage(await request(`/api/v1/forwarding/sources?${search}`, {signal}), {afterPointId, nodeId, limit});
    },
    async save(value, expectedConfigurationRowVersion, expectedRevisionRowVersion, operationId, signal) {
      scope(true);
      const errors = validateConfiguration(value);
      if (errors.length) throw new ScadaApiError(400, errors[0]);
      if (value.projectId !== context.projectId || !validId(operationId) || !validVersion(expectedConfigurationRowVersion) || !validVersion(expectedRevisionRowVersion) || expectedRevisionRowVersion === '0') throw new ScadaApiError(400, '保存范围、操作 ID 或并发版本无效。');
      return receipt(await request('/api/v1/forwarding/draft', {method: 'PUT', signal, headers: {'Content-Type': 'application/json', 'X-CSRF-Token': context.csrfToken}, body: JSON.stringify({schemaVersion: 1, projectId: context.projectId, revisionId: context.revisionId, expectedRevisionRowVersion, expectedConfigurationRowVersion, operationId, configuration: value})}), operationId);
    },
    async operation(operationId, signal) {
      scope(true);
      if (!validId(operationId)) throw new ScadaApiError(400, '操作 ID 无效。');
      return receipt(await request(`/api/v1/forwarding/operations?${query({operationId})}`, {signal}), operationId);
    }
  };
}
