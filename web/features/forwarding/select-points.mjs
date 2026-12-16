import {createMapping, mappingCanRun, sourceEligibility, sourceCanRun} from './model.mjs';

// Suggest a continuation for one point type, including disabled mappings.
export function nextIec104OutputIoa(mappings, destinationId, pointType = '') {
  let last = 0;
  for (const mapping of mappings) {
    const ioa = mapping.iec104Address?.ioa;
    const matchesType = !pointType || (pointType === 'signal' ? ['single_point','double_point'].includes(mapping.expectedPointType) : pointType === 'analog' && mapping.expectedPointType === 'analog');
    if (mapping.destinationId === destinationId && matchesType && Number.isInteger(ioa) && ioa > last) last = ioa;
  }
  return last + 1;
}

export function hasBatchSourceAddress(input) {
  return input?.protocol==='iec61850'?typeof input.reference==='string'&&input.reference.length>0:
    Number.isInteger(input?.ioa)&&input.ioa>=1&&input.ioa<=0xffffff;
}

// Plan only newly selected points; existing mappings and their IOAs never change.
export function planIec104ChannelBatch({destination, mappings, ranges = [], channelIds, points, pointType, startIoa, useSourceOrder = false}) {
  if (destination?.protocol !== 'iec104Server' || !destination.nodeId) throw Error('请先选择 IEC 104 转发目标及执行节点。');
  if (!Array.isArray(channelIds) || !channelIds.length || new Set(channelIds).size !== channelIds.length) throw Error('请先选择采集通道。');
  if (!['', 'signal', 'analog'].includes(pointType)) throw Error('点类型无效。');
  if (!Number.isInteger(startIoa) || startIoa < 1 || startIoa > 0xffffff) throw Error('输出起始 IOA 须为 1–16777215 的整数。');
  const order = new Map(channelIds.map((id, index) => [id, index]));
  const existing = mappings.filter(item => item.destinationId === destination.destinationId);
  const selected = new Set(existing.map(item => item.sourcePointId));
  const occupied = new Set(existing.map(item => item.iec104Address?.ioa));
  const seen = new Set(), sourceNumbers = new Set(), candidates = [];
  let skipped = 0, alreadySelected = 0;
  for (const point of points) {
    if (useSourceOrder) {
      const channelId = point.inputs?.find(item => order.has(item.channelId))?.channelId;
      const key = JSON.stringify([channelId,point.sourceSheetOrder,point.sourceOrder]);
      if (!Number.isSafeInteger(point.sourceOrder) || point.sourceOrder < 1 || !Number.isSafeInteger(point.sourceSheetOrder) || point.sourceSheetOrder < 1 || typeof point.sourceSheet !== 'string' || sourceNumbers.has(key)) throw Error('点表原始顺序不完整，请重新导入并核对原点表。');
      sourceNumbers.add(key);
    }
    if (seen.has(point.id)) throw Error('采集点目录中存在重复点，请刷新后重试。');
    seen.add(point.id);
    if (!point.inputs?.some(item => order.has(item.channelId))) throw Error('采集点不属于所选通道，请刷新后重试。');
    if (pointType === 'signal' && !['single_point', 'double_point'].includes(point.type) || pointType === 'analog' && point.type !== 'analog') throw Error('采集点类型与选择范围不一致，请刷新后重试。');
    if (selected.has(point.id)) { alreadySelected++; continue; }
    const input = point.inputs.find(item => item.enabled);
    if (point.sourceKind === 'calculated' || !sourceEligibility(point, destination.nodeId).eligible || !sourceCanRun(point, destination) || !hasBatchSourceAddress(input)) { skipped++; continue; }
    if (!order.has(input.channelId)) throw Error('采集点的启用来源不属于所选通道，请刷新后重试。');
    candidates.push({point, input});
  }
  candidates.sort((a, b) => order.get(a.input.channelId) - order.get(b.input.channelId) || (useSourceOrder ? a.point.sourceSheetOrder - b.point.sourceSheetOrder || a.point.sourceOrder - b.point.sourceOrder : (a.input.ioa??0) - (b.input.ioa??0)) || (a.point.id < b.point.id ? -1 : a.point.id > b.point.id ? 1 : 0));
  if (mappings.length + candidates.length > 200000 || existing.length + candidates.length > 200000) throw Error('所选点超过转发映射 200000 条上限。');
  if (candidates.length && startIoa + candidates.length - 1 > 0xffffff) throw Error('编号范围超过 IEC 104 地址上限。');
  const intervals = ranges.filter(range => range.destinationId === destination.destinationId).map(range => [range.firstOutputIoa, range.firstOutputIoa + range.lastInputIoa - range.firstInputIoa]).sort((a, b) => a[0] - b[0]);
  let intervalIndex = 0, coveredThrough = -1;
  const rows = candidates.map(({point, input}, index) => {
    const ioa = startIoa + index;
    while (intervalIndex < intervals.length && intervals[intervalIndex][0] <= ioa) coveredThrough = Math.max(coveredThrough, intervals[intervalIndex++][1]);
    if (occupied.has(ioa) || ioa <= coveredThrough) throw Error(`输出 IOA ${ioa} 与当前目标已有地址或区间冲突，请调整起始 IOA。`);
    return {point, channelId: input.channelId, sourceIoa: input.ioa, outputIoa: ioa};
  });
  return {rows, skipped, alreadySelected};
}

export function applyIec104ChannelBatch(configuration, destinationId, options) {
  const destination = configuration.destinations.find(item => item.destinationId === destinationId);
  const plan = planIec104ChannelBatch({destination, mappings: configuration.mappings, ranges: configuration.iec104Ranges, ...options});
  const added = plan.rows.map(({point, outputIoa}, index) => {
    const mapping = createMapping(destination, point, index);
    mapping.iec104Address.ioa = outputIoa;
    return mapping;
  });
  return {configuration: {...configuration, mappings: [...configuration.mappings, ...added]}, plan};
}

export async function readChannelBatchSources(client, {revisionRowVersion, nodeId, channelIds, pointType, signal, allTypesForOrder = false}) {
  const points = [], seen = new Set(), pageSize = client.batchPageSize === 400 ? 400 : 100;
  for (const channelId of channelIds) {
   for (const filter of allTypesForOrder ? [''] : pointType === 'signal' ? ['single_point', 'double_point'] : [pointType]) {
    let pageNumber = 1, totalPages, totalCount, originalOrder;
    do {
      if (signal?.aborted) throw new DOMException('已取消读取', 'AbortError');
      const page = await client.sourcePage({revisionRowVersion, nodeId, channelId, pointType: filter, pageNumber, pageSize, acquiredOnly: true,...(allTypesForOrder&&client.supportsOriginalOrder&&pageNumber===1?{includeOriginalOrder:true}:{})}, signal);
      if (page.revisionRowVersion !== revisionRowVersion || page.pageNumber !== pageNumber || !Number.isSafeInteger(page.totalCount) || !Number.isInteger(page.totalPages) || page.totalPages < pageNumber || page.totalPages !== Math.max(1, Math.ceil(page.totalCount / pageSize)) || page.points.length !== Math.min(pageSize, Math.max(0, page.totalCount - (pageNumber - 1) * pageSize))) throw Object.assign(Error('采集点目录已变化，请刷新后重试。'), {status: 409});
      if (totalPages !== undefined && (page.totalPages !== totalPages || page.totalCount !== totalCount)) throw Object.assign(Error('采集点目录已变化，请刷新后重试。'), {status: 409});
      totalPages = page.totalPages; totalCount = page.totalCount;
      if(allTypesForOrder&&client.supportsOriginalOrder&&pageNumber===1)originalOrder=new Map(page.originalOrder.map(row=>[row.pointId,row]));
      for (const point of page.points) { if (seen.has(point.id)) throw Error('采集点目录中存在重复点，请刷新后重试。'); seen.add(point.id);const order=originalOrder?.get(point.id); points.push(order?{...point,sourceOrder:order.sourceOrder,sourceSheet:order.sourceSheet,sourceSheetOrder:order.sourceSheetOrder,sourceFileName:order.fileName,sourceRow:order.sourceRow}:point); }
      if (points.length > 200000) throw Error('所选采集点超过 200000 点上限。');
      pageNumber++;
    } while (pageNumber <= totalPages);
   }
  }
  return points;
}

export function describeIoaConflicts(configuration, pointNames = new Map()) {
  const targets = new Map(configuration.destinations.filter(item=>item.protocol==='iec104Server').map(item=>[item.destinationId,item.name]));
  const seen = new Map(), issues = [];
  for (const mapping of configuration.mappings) {
    if (!targets.has(mapping.destinationId)) continue;
    const ioa=mapping.iec104Address?.ioa, key=`${mapping.destinationId}/${ioa}`;
    const previous=seen.get(key);
    if (previous) issues.push(`${targets.get(mapping.destinationId)}：${pointNames.get(previous)||previous} 与 ${pointNames.get(mapping.sourcePointId)||mapping.sourcePointId} 的输出 IOA ${ioa} 重复。`);
    else seen.set(key,mapping.sourcePointId);
  }
  return issues;
}

// Select a snapshot of the current points. Later acquisition changes do not
// implicitly change the set sent to the receiver.
export function addSelectedPoints(configuration, destinationId, points) {
  const destination = configuration.destinations.find(item => item.destinationId === destinationId);
  if (!destination || !destination.nodeId) throw Error('请先选择转发执行节点。');
  const existing = configuration.mappings.filter(item => item.destinationId === destinationId);
  const selected = new Set(existing.map(item => item.sourcePointId));
  const addresses = new Map(existing.map(item => [destination.protocol === 'iec104Server' ? item.iec104Address.ioa : item.udpAddress?.monitorIndex, item.sourcePointId]));
  const added = [];
  let nextIndex = 1;
  const sourceIoaMaximum=destination.protocol==='iec104Server'?
    points.reduce((max,p)=>Math.max(max,p.inputs?.find(input=>input.enabled)?.ioa??0),0):0;
  const existingMaximum=destination.protocol==='iec104Server'?
    existing.reduce((max,m)=>Math.max(max,m.iec104Address.ioa),0):0;
  const rangeMaximum=(configuration.iec104Ranges||[]).filter(r=>r.destinationId===destinationId)
    .reduce((max,r)=>Math.max(max,r.firstOutputIoa+r.lastInputIoa-r.firstInputIoa),0);
  let nextMmsIoa=Math.max(sourceIoaMaximum,existingMaximum,rangeMaximum)+1;
  for (const point of points) {
    if (selected.has(point.id)) continue;
    const eligibility = sourceEligibility(point, destination.nodeId);
    if (!eligibility.eligible || point.sourceKind === 'calculated') throw Error(`${point.name}：${eligibility.reason || '仅支持采集点'}。`);
    const mapping = createMapping(destination, point, existing.length + added.length);
    if (!mappingCanRun(mapping, destination)) throw Error(`${point.name}：当前协议不支持此点类型。`);
    if (destination.protocol === 'iec104Server') {
      const input=point.inputs.find(input=>input.enabled);
      const ioa=input?.protocol==='iec61850'?nextMmsIoa++:input?.ioa;
      if(ioa>0xffffff)throw Error('转发点号已用尽。');
      if (!Number.isInteger(ioa) || ioa < 1) throw Error(`${point.name}：采集地址无效。`);
      if (addresses.has(ioa)) throw Error(`${point.name} 与 ${addresses.get(ioa)} 的输出 IOA ${ioa} 重复，请分别选择并调整输出地址。`);
      mapping.iec104Address.ioa = ioa;
      addresses.set(ioa, point.name);
    } else if (destination.protocol === 'udpSender' && destination.udpSender.payloadProfileId === 'ev8000.point.v1') {
      while (addresses.has(nextIndex)) nextIndex++;
      if (nextIndex > 65535) throw Error('接收端监控索引已用尽。');
      mapping.udpAddress.monitorIndex = nextIndex;
      addresses.set(nextIndex++, point.name);
    }
    selected.add(point.id);
    added.push(mapping);
    if (existing.length + added.length > 200000 || configuration.mappings.length + added.length > 200000)
      throw Error('所选点超过单目标 200000 条或全部目标合计 200000 条的上限。');
  }
  return {...configuration, mappings: [...configuration.mappings, ...added]};
}

export async function readAllSelectedSources(client, {revisionRowVersion, nodeId, signal}) {
  let cursor = '';
  const points = [];
  do {
    if(signal?.aborted)throw new DOMException('已取消读取','AbortError');
    const page = await client.sources({afterPointId: cursor, nodeId, limit: 128}, signal);
    if (page.revisionRowVersion !== revisionRowVersion) throw Object.assign(Error('采集草稿已变化，请重新读取后选点。'),{status:409});
    if(page.nextAfterPointId&&(!page.points.length||page.nextAfterPointId<=cursor))throw Error('采集点分页游标未向前推进，请重新读取。');
    points.push(...page.points);
    if (points.length > 200000) throw Error('采集点超过单个转发目标 200000 点上限。');
    cursor = page.nextAfterPointId;
  } while (cursor);
  return points;
}

// Insert after the reference mapping while preserving other targets and point types.
export function insertIec104ForwardPoint(configuration, destinationId, referenceId, point) {
  const destination=configuration.destinations.find(item=>item.destinationId===destinationId);
  const reference=configuration.mappings.find(item=>item.mappingId===referenceId&&item.destinationId===destinationId);
  const group=type=>type==='analog'?'analog':['single_point','double_point'].includes(type)?'signal':'';
  if(!destination||destination.protocol!=='iec104Server'||!reference?.iec104Address||!group(reference.expectedPointType))throw Error('参考转发点已变化或当前协议不支持插入，请刷新后重试。');
  if(!point||point.sourceKind==='calculated'||group(point.type)!==group(reference.expectedPointType)||!sourceEligibility(point,destination.nodeId).eligible||!sourceCanRun(point,destination))throw Error('请选择同类型、来源有效且协议支持的采集点。');
  if(configuration.mappings.some(item=>item.destinationId===destinationId&&item.sourcePointId===point.id))throw Error('该采集点已经加入当前转发目标。');
  if(configuration.mappings.length>=200000)throw Error('转发点已达到数量上限。');
  const ioa=reference.iec104Address.ioa;
  if(!Number.isInteger(ioa)||ioa<1||ioa>=0xffffff)throw Error('参考点输出地址无效或已达到上限。');
  const mappings=configuration.mappings.map(item=>{
    if(item.destinationId!==destinationId||!item.iec104Address||group(item.expectedPointType)!==group(reference.expectedPointType)||item.iec104Address.ioa<=ioa)return item;
    if(!Number.isInteger(item.iec104Address.ioa)||item.iec104Address.ioa>=0xffffff)throw Error('后续输出地址达到上限，无法顺延。');
    return {...item,iec104Address:{...item.iec104Address,ioa:item.iec104Address.ioa+1}};
  });
  const added=createMapping(destination,point);added.iec104Address.ioa=ioa+1;
  const all=[...mappings,added],occupied=new Set();
  const ranges=(configuration.iec104Ranges||[]).filter(range=>range.destinationId===destinationId);
  for(const item of all){if(item.destinationId!==destinationId||!item.iec104Address)continue;
    const address=item.iec104Address.ioa;
    if(!Number.isInteger(address)||address<1||address>0xffffff||occupied.has(address)||ranges.some(range=>address>=range.firstOutputIoa&&address<=range.firstOutputIoa+range.lastInputIoa-range.firstInputIoa))throw Error(`顺延后输出 IOA ${address} 冲突，请核对转发点和地址区间。`);
    occupied.add(address);
  }
  return {configuration:{...configuration,mappings:all},inserted:added,shifted:mappings.filter((item,index)=>item!==configuration.mappings[index]).length};
}

export function verifyInsertedForwardMappings(expected, actual, destinationId) {
  const signature=item=>JSON.stringify([item.mappingId,item.destinationId,item.sourcePointId,item.expectedPointType,item.enabled,item.operation,item.scale,item.offset,item.iec104Address?.ioa,item.iec104Address?.typeId]);
  const expectedRows=expected.mappings.filter(item=>item.destinationId===destinationId);
  const actualRows=actual.mappings.filter(item=>item.destinationId===destinationId);
  if(expectedRows.length!==actualRows.length)return false;
  const byId=new Map(actualRows.map(item=>[item.mappingId,signature(item)]));
  return byId.size===actualRows.length&&expectedRows.every(item=>byId.get(item.mappingId)===signature(item));
}
