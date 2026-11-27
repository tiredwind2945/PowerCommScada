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
  function sourcePage(body, {afterPointId, nodeId, limit, numbered = false, selectedPointIds, includeOriginalOrder = false}) {
    if (!exact(body, ['schemaVersion', 'projectId', 'revisionId', 'revisionRowVersion', 'nodes', 'points', 'nextAfterPointId', ...(numbered ? ['channels','totalCount','pageNumber','pageSize','totalPages'] : []),...(includeOriginalOrder?['originalOrder']:[])]) || body.schemaVersion !== 1 || body.projectId !== context.projectId || body.revisionId !== context.revisionId || !validVersion(body.revisionRowVersion) || body.revisionRowVersion === '0' || !Array.isArray(body.nodes) || body.nodes.length > 256 || !Array.isArray(body.points) || body.points.length > limit || typeof body.nextAfterPointId !== 'string' || body.nextAfterPointId !== '' && !validId(body.nextAfterPointId)) fail('转发源点目录的范围、版本或分页不匹配。');
    if (numbered) {
      if (!Number.isSafeInteger(body.totalCount) || body.totalCount < 0 || body.totalCount > 200000 || body.pageSize !== limit || !Number.isInteger(body.pageNumber) || !Number.isInteger(body.totalPages) || body.totalPages !== Math.max(1, Math.ceil(body.totalCount / limit)) || body.pageNumber < 1 || body.pageNumber > body.totalPages || body.points.length !== Math.min(limit, Math.max(0, body.totalCount - (body.pageNumber - 1) * limit)) || !Array.isArray(body.channels) || body.channels.length > 256) fail('转发点表总数或页码不匹配。');
      const ids = new Set();
      for (const channel of body.channels) {if (!exact(channel, ['channelId','nodeId','name']) || !validId(channel.channelId) || !validId(channel.nodeId) || typeof channel.name !== 'string' || channel.name.length > 200 || ids.has(channel.channelId) || nodeId && channel.nodeId !== nodeId) fail('采集通道范围或名称无效。');ids.add(channel.channelId);}
    }
    if(includeOriginalOrder){
      if(!Array.isArray(body.originalOrder)||body.originalOrder.length>200000)fail('原点表顺序索引无效。');
      const ids=new Set(),positions=new Set();
      for(const row of body.originalOrder){const position=JSON.stringify([row.sourceSheetOrder,row.sourceOrder]);
        if(!exact(row,['pointId','fileId','fileName','sourceSheet','sourceSheetOrder','sourceOrder','sourceRow'])||!validId(row.pointId)||!validId(row.fileId)||typeof row.fileName!=='string'||row.fileName.length>256||typeof row.sourceSheet!=='string'||row.sourceSheet.length>128||!Number.isInteger(row.sourceSheetOrder)||row.sourceSheetOrder<1||row.sourceSheetOrder>200000||!Number.isInteger(row.sourceOrder)||row.sourceOrder<1||row.sourceOrder>10000||!Number.isInteger(row.sourceRow)||row.sourceRow<1||row.sourceRow>11000||ids.has(row.pointId)||positions.has(position))fail('原点表顺序索引缺失或重复。');
        ids.add(row.pointId);positions.add(position);
      }
    }
    const nodeIds = new Set();
    for (const node of body.nodes) {
      if (!exact(node, ['nodeId']) || !validId(node.nodeId) || nodeIds.has(node.nodeId)) fail('转发执行节点候选无效或重复。');
      nodeIds.add(node.nodeId);
    }
    let previous = afterPointId;const selectionIndexes=new Set();
    const pointTypes = ['single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text'];
    const statuses = ['active', 'disabled', 'unbound', 'ambiguous', 'unsupported'];
    for (const point of body.points) {
      if (!exact(point, ['pointId', 'name', 'type', 'unit', 'sourceStatus', 'sources',...(point.sourceKind==='calculated'?['sourceKind','valueType']:[]),...(selectedPointIds?['selectionIndex']:[])]) || !validId(point.pointId) || (point.pointId < previous || !selectedPointIds && point.pointId === previous) || typeof point.name !== 'string' || !point.name.trim() || point.name.length > 200 || typeof point.unit !== 'string' || point.unit.length > 32 || !pointTypes.includes(point.type) || !statuses.includes(point.sourceStatus) || !Array.isArray(point.sources) || point.sources.length > 16) fail('转发源点字段、语义或分页顺序无效。');
      if(selectedPointIds){if(!Number.isInteger(point.selectionIndex)||point.selectionIndex<0||point.selectionIndex>=selectedPointIds.length||selectedPointIds[point.selectionIndex]!==point.pointId||selectionIndexes.has(point.selectionIndex))fail('已选映射身份或分页位置不匹配。');selectionIndexes.add(point.selectionIndex);}
      const bindingIds = new Set();
      for (const source of point.sources) {
        const mms=source.protocol==='iec61850';
        const addressValid=mms
          ? exact(source,['bindingId','channelId','nodeId','enabled','protocol','reference','mmsType']) && typeof source.reference==='string' && source.reference.length>0 && ['single_point','double_point','integer','analog'].includes(source.mmsType)
          : exact(source,['bindingId','channelId','nodeId','enabled','ioa','typeId']) && Number.isInteger(source.ioa) && source.ioa>=0 && source.ioa<=16777215 && Number.isInteger(source.typeId) && source.typeId>=0 && source.typeId<=255;
        if (!addressValid || !validId(source.bindingId) || !validId(source.channelId) || typeof source.nodeId!=='string' || source.nodeId!==''&&!validId(source.nodeId) || typeof source.enabled!=='boolean' || bindingIds.has(source.bindingId)) fail('转发源绑定的身份、节点或协议地址无效。');
        bindingIds.add(source.bindingId);
      }
      const calculated=point.sourceKind==='calculated';if(calculated&&(!['boolean','int64','float64'].includes(point.valueType)||point.sources.length||point.sourceStatus!=='active'||(point.valueType==='boolean'?point.type!=='single_point':point.type!=='analog')))fail('计算来源类型或快照无效。');
      const writers = point.sources.filter(source => source.enabled);
      if (!calculated&&point.sourceStatus === 'active' && (writers.length !== 1 || !nodeIds.has(writers[0].nodeId))) fail('启用转发源点没有唯一已核验的节点来源。');
      if (!calculated&&nodeId && !point.sources.some(source => source.nodeId === nodeId)) fail('返回的源点超出所选执行节点。');
      previous = point.pointId;
    }
    if (body.nextAfterPointId !== '' && (!body.points.length || body.nextAfterPointId !== previous)) fail('转发源点分页游标无效。');
    return {...body, points: body.points.map(point => ({id: point.pointId, name: point.name, type: point.type, unit: point.unit, sourceStatus: point.sourceStatus, inputs: point.sources,...(selectedPointIds?{selectionIndex:point.selectionIndex}:{}),...(point.sourceKind==='calculated'?{sourceKind:point.sourceKind,valueType:point.valueType}:{})}))};
  }
  return {
    supportsOriginalOrder:true,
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
    async sourcePage({revisionRowVersion, pageNumber = 1, pageSize = 50, nodeId = '', channelId = '', pointType = '', q = '', acquiredOnly = true, selectedPointIds, searchSelectionIndexes = [], includeOriginalOrder = false}, signal) {
      scope(true);
      if (!validVersion(revisionRowVersion) || revisionRowVersion === '0' || pageNumber !== 'last' && (!Number.isSafeInteger(pageNumber) || pageNumber < 1) || ![10,20,50,100].includes(pageSize) || nodeId && !validId(nodeId) || channelId && !validId(channelId) || pointType && !['single_point','double_point','analog','counter','enumeration','text'].includes(pointType) || typeof q !== 'string' || q.length > 128 || /[\u0000-\u001f\u007f]/.test(q) || typeof acquiredOnly !== 'boolean') throw new ScadaApiError(400, '转发点表筛选或页码无效。');
      if (selectedPointIds !== undefined && (!Array.isArray(selectedPointIds) || selectedPointIds.length > 200000 || selectedPointIds.some(id => !validId(id)))) throw new ScadaApiError(400, '已选点范围无效。');
      if (!Array.isArray(searchSelectionIndexes) || searchSelectionIndexes.length > 200000 || new Set(searchSelectionIndexes).size !== searchSelectionIndexes.length || searchSelectionIndexes.some(index => !Number.isInteger(index) || index < 0 || index >= (selectedPointIds?.length || 0))) throw new ScadaApiError(400, '已选映射搜索范围无效。');
      if(includeOriginalOrder&&(pageNumber!==1||!nodeId||!channelId||pointType||q||!acquiredOnly||selectedPointIds!==undefined))throw new ScadaApiError(400,'原点表顺序查询范围无效。');
      const body = sourcePage(await request('/api/v1/forwarding/sources/page', {method:'POST', signal, headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken}, body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion:revisionRowVersion,pageNumber,pageSize,nodeId,channelId,pointType,q,acquiredOnly,...(includeOriginalOrder?{includeOriginalOrder:true}:{}),...(selectedPointIds === undefined ? {} : {selectedPointIds,searchSelectionIndexes})})}), {afterPointId:'',nodeId,limit:pageSize,numbered:true,selectedPointIds,includeOriginalOrder});
      if (body.revisionRowVersion !== revisionRowVersion || pageNumber !== 'last' && body.pageNumber !== Math.min(pageNumber, body.totalPages) || pageNumber === 'last' && body.pageNumber !== body.totalPages) throw new ScadaApiError(409, '采集草稿已变化，请重新读取后继续。');
      const selected = selectedPointIds && new Set(selectedPointIds);
      if (body.points.some(point => selected && !selected.has(point.id) || channelId && !point.inputs.some(input => input.channelId === channelId) || pointType && point.type !== pointType || acquiredOnly && point.sourceKind === 'calculated')) fail('转发点表返回了筛选范围外的点。');
      return body;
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
