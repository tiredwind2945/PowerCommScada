import {createMapping, mappingCanRun, sourceEligibility} from './model.mjs';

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
  for (const point of points) {
    if (selected.has(point.id)) continue;
    const eligibility = sourceEligibility(point, destination.nodeId);
    if (!eligibility.eligible || point.sourceKind === 'calculated') throw Error(`${point.name}：${eligibility.reason || '仅支持采集点'}。`);
    const mapping = createMapping(destination, point, existing.length + added.length);
    if (!mappingCanRun(mapping, destination)) throw Error(`${point.name}：当前协议不支持此点类型。`);
    if (destination.protocol === 'iec104Server') {
      const ioa = point.inputs.find(input => input.enabled)?.ioa;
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
