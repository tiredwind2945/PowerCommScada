import {createForwardingClient} from '../../features/forwarding/client.mjs';
import {createDestination, createMapping, mappingCanRun, sourceEligibility, newStableId, validateConfiguration, literalIp} from '../../features/forwarding/model.mjs';
import {readPendingForwardingOperation, persistPendingForwardingOperation, clearPendingForwardingOperation} from '../../features/forwarding/pending.mjs';

// Fail before generating the collection draft; automatic forwarding supports
// only these semantics and must never silently omit the remaining rows.
export function unsupportedQuickCandidates(candidates) {
  if (!Array.isArray(candidates)) throw Error('未取得完整的点表检查结果，请重新检查。');
  return candidates.filter(candidate => !candidate || !['single_point', 'analog'].includes(candidate.type));
}

// The read is version-bound to the draft; the write uses both returned CAS versions.
export function quickForwardingDestination(configuration) {
  if (!configuration.destinations.length && !configuration.mappings.length) return null;
  const destination = configuration.destinations[0];
  if (configuration.destinations.length !== 1 || !['udpSender','iec104Server'].includes(destination?.protocol)
      || destination.protocol === 'udpSender' && destination.udpSender?.payloadProfileId !== 'ev8000.point.v1' || !destination.enabled
      || configuration.mappings.some(mapping => mapping.destinationId !== destination.destinationId
        || !mapping.enabled || mapping.operation !== 'direct' || mapping.scale !== 1 || mapping.offset !== 0
        || mapping.sourceKind === 'calculated' || destination.protocol === 'iec104Server' && !mappingCanRun(mapping,destination)))
    throw Error('现有工程包含多目标、停用或自定义转发规则，请在本页高级设置中核对；快捷配置未覆盖。');
  return destination;
}

export async function prepareQuickForwarding(context, makeClient=createForwardingClient, {updateExisting=false}={}) {
  if (readPendingForwardingOperation(context)) throw Error('上次转发保存结果尚未核实，请在“高级配置与核查”中展开“高级转发映射与操作核查”，查询原操作。');
  const client=makeClient(context), draft=await client.draft();
  const hasExisting = draft.configuration.destinations.length || draft.configuration.mappings.length;
  if (hasExisting && !updateExisting) return {status:'existing'};
  if (hasExisting) quickForwardingDestination(draft.configuration);
  let cursor='', points=[], nodeId='';
  do {
    const page=await client.sources({afterPointId:cursor,limit:128});
    if (page.revisionRowVersion!==draft.revisionRowVersion) throw Error('采集草稿已变化，请重新读取后生成转发草稿。');
    for (const point of page.points) {
      const eligible=sourceEligibility(point);
      if (!eligible.eligible || point.sourceKind==='calculated' || !['single_point','analog'].includes(point.type)) throw Error(`源点 ${point.name} 不支持此快捷转发，请在本页高级设置中核对。`);
      if (nodeId && nodeId!==eligible.nodeId) throw Error('采集点属于多个节点，请分别配置转发目标。');
      nodeId=eligible.nodeId; points.push(point);
      if (points.length>2048) throw Error('快捷转发最多支持 2048 个点，请分开配置。');
    }
    cursor=page.nextAfterPointId;
  } while(cursor);
  if (!points.length) throw Error('没有可转发的采集点，请先生成采集草稿。');
  if (hasExisting && draft.configuration.destinations[0].nodeId !== nodeId)
    throw Error('已有转发目标与采集节点不一致，请在本页高级设置中核对。');
  return {status:'ready', points, nodeId, existing:hasExisting?draft.configuration:null, revisionRowVersion:draft.revisionRowVersion, configurationRowVersion:draft.configurationRowVersion};
}

export async function saveQuickForwarding(context, prepared, settings, indexes, makeClient=createForwardingClient, options={}) {
  if (readPendingForwardingOperation(context)) throw Error('上次转发保存结果尚未核实，请在“高级配置与核查”中展开“高级转发映射与操作核查”，查询原操作。');
  const protocol=settings.protocol||'udpSender';
  if (!['udpSender','iec104Server'].includes(protocol)) throw Error('转发协议无效。');
  if (prepared?.existing && quickForwardingDestination(prepared.existing).protocol!==protocol) throw Error('已有转发目标使用其他协议，请在高级转发映射中核对并调整，快捷配置不会覆盖。');
  if (protocol==='iec104Server') return saveQuick104(context,prepared,settings,makeClient);
  if (!prepared || prepared.status!=='ready' || !literalIp(settings.remoteAddress) || !Number.isInteger(settings.remotePort) || settings.remotePort<1 || settings.remotePort>65535 || !Number.isInteger(settings.stationId) || settings.stationId<0 || settings.stationId>65535) throw Error('请填写有效的接收端 IP、端口与报文站号。');
  if (indexes.length!==prepared.points.length || indexes.some(i=>!Number.isInteger(i)||i<0||i>65535) || new Set(indexes).size!==indexes.length) throw Error('请为每个点填写互不重复的接收端监控索引（0–65535）。');
  const destination=prepared.existing?structuredClone(quickForwardingDestination(prepared.existing)):createDestination('udpSender',prepared.nodeId);
  if(!prepared.existing)destination.name=options.simulation?'巡视模拟接收器（候选索引）':'接收端 UDP 点值';destination.enabled=true;
  if(!prepared.existing){destination.qualityLossPolicy='allowWithDiagnostic';destination.sendPolicy.mode='everyUpdate';
    Object.assign(destination.udpSender,{localAddress:'0.0.0.0',payloadProfileId:'ev8000.point.v1',timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime',ackMode:'none'});}
  Object.assign(destination.udpSender,{remoteAddress:settings.remoteAddress,remotePort:settings.remotePort,stationId:settings.stationId});
  const previous=new Map((prepared.existing?.mappings||[]).map(mapping=>[mapping.sourcePointId,mapping]));
  if(previous.size !== (prepared.existing?.mappings.length||0) || [...previous.keys()].some(id=>!prepared.points.some(point=>point.id===id)))
    throw Error('原转发映射有重复或缺失的源点，请在本页高级设置核对删除差异。');
  const mappings=prepared.points.map((point,i)=>{const old=previous.get(point.id);
    if(old && old.expectedPointType!==point.type)throw Error(`点 ${point.name} 的语义已变化，请在本页高级设置核对。`);
    const mapping=old?structuredClone(old):createMapping(destination,point,i);mapping.udpAddress.monitorIndex=indexes[i];return mapping;});
  const config={schemaVersion:1,projectId:context.projectId,destinations:[destination],mappings};
  const errors=validateConfiguration(config);if(errors.length)throw Error(errors[0]);
  const operationId=newStableId('operation');
  if(context.isCurrent && !context.isCurrent())throw Error('工程或会话已切换，未保存转发配置。');
  if(!persistPendingForwardingOperation(context,operationId))throw Error('无法记录转发保存操作，请检查浏览器会话存储。');
  try {
    const receipt=await makeClient(context).save(config,prepared.configurationRowVersion,prepared.revisionRowVersion,operationId);
    clearPendingForwardingOperation(context,operationId);
    return {count:mappings.length,receipt,monitorIndexes:Object.fromEntries(mappings.map(mapping=>[mapping.sourcePointId,mapping.udpAddress.monitorIndex]))};
  } catch(error) {
    if(error.status!==0 && error.status!==502 && !(error.status>=500))clearPendingForwardingOperation(context,operationId);
    else throw Error('转发草稿保存结果未知，请在“高级配置与核查”中展开“高级转发映射与操作核查”查询原操作，确认前不要重复保存。');
    throw error;
  }
}

async function saveQuick104(context, prepared, settings, makeClient) {
  if (!prepared || prepared.status!=='ready' || !literalIp(settings.listenAddress) || !Number.isInteger(settings.port) || settings.port<1 || settings.port>65535 || !Number.isInteger(settings.commonAddress) || settings.commonAddress<1 || settings.commonAddress>65535) throw Error('请填写有效的 IEC 104 本机监听 IP、端口和公共地址。');
  const destination=prepared.existing?structuredClone(quickForwardingDestination(prepared.existing)):createDestination('iec104Server',prepared.nodeId);
  if(!prepared.existing){destination.name='IEC 104 上级转发';destination.enabled=true;destination.iec104Server.stationTimeZone='Asia/Shanghai';}
  Object.assign(destination.iec104Server,{listenAddress:settings.listenAddress,port:settings.port,commonAddress:settings.commonAddress});
  const previous=new Map((prepared.existing?.mappings||[]).map(mapping=>[mapping.sourcePointId,mapping]));
  if(previous.size!==(prepared.existing?.mappings.length||0)||[...previous.keys()].some(id=>!prepared.points.some(point=>point.id===id))) throw Error('原转发映射有重复或缺失的源点，请在本页高级设置核对删除差异。');
  const mappings=prepared.points.map((point,i)=>{
    const old=previous.get(point.id), input=point.inputs.find(item=>item.enabled);
    if(old && old.expectedPointType!==point.type)throw Error(`点 ${point.name} 的语义已变化，请在本页高级设置核对。`);
    const candidate=createMapping(destination,point,i);
    if(!mappingCanRun(candidate,destination))throw Error(`点 ${point.name} 的类型暂不支持 IEC 104 快捷转发，请在高级设置核对。`);
    const mapping=old?structuredClone(old):candidate;
    if(!old)mapping.iec104Address.ioa=input.ioa;
    return mapping;
  });
  const config={schemaVersion:1,projectId:context.projectId,destinations:[destination],mappings};
  const errors=validateConfiguration(config);if(errors.length)throw Error(errors[0]);
  const operationId=newStableId('operation');
  if(context.isCurrent && !context.isCurrent())throw Error('工程或会话已切换，未保存转发配置。');
  if(!persistPendingForwardingOperation(context,operationId))throw Error('无法记录转发保存操作，请检查浏览器会话存储。');
  try {
    const receipt=await makeClient(context).save(config,prepared.configurationRowVersion,prepared.revisionRowVersion,operationId);
    clearPendingForwardingOperation(context,operationId);
    return {count:mappings.length,receipt};
  } catch(error) {
    if(error.status!==0 && error.status!==502 && !(error.status>=500))clearPendingForwardingOperation(context,operationId);
    else throw Error('转发草稿保存结果未知，请在“高级配置与核查”中展开“高级转发映射与操作核查”查询原操作，确认前不要重复保存。');
    throw error;
  }
}

// Use the planner's original file/row order, not the point-ID-sorted API order.
// Refuse to guess when the saved source set and the planned rows differ.
export async function generateQuickForwarding(context, settings, candidates, makeClient=createForwardingClient) {
  const prepared=await prepareQuickForwarding(context, makeClient, {updateExisting:true});
  if (!Array.isArray(candidates) || candidates.length!==prepared.points.length)
    throw Error('点表与转发源点数量不一致，请展开本页高级设置核对。');
  if (settings.protocol==='iec104Server') {
    const ids=new Set(candidates.map(candidate=>candidate?.pointId));
    if(ids.size!==candidates.length || prepared.points.some(point=>!ids.has(point.id))) throw Error('点表与转发源点不一致，请展开本页高级设置核对。');
    return {status:'saved', ...await saveQuickForwarding(context,prepared,settings,[],makeClient)};
  }
  const indexes=new Map(), used=new Set();
  const existing=new Map((prepared.existing?.mappings||[]).map(mapping=>[mapping.sourcePointId,mapping.udpAddress.monitorIndex]));
  for (const [index, candidate] of candidates.entries()) {
    if (!candidate || typeof candidate.pointId!=='string' || !candidate.pointId || indexes.has(candidate.pointId))
      throw Error('点表顺序无法核验，请展开本页高级设置核对。');
    const previous=existing.get(candidate.pointId), explicit=candidate.monitorIndex;
    if(explicit!==undefined && (!Number.isInteger(explicit)||explicit<0||explicit>65535))throw Error('点表中的接收端监控索引无效。');
    if(previous!==undefined && explicit!==undefined && previous!==explicit)
      throw Error(`点 ${candidate.name||candidate.pointId} 的接收端索引由 ${previous} 变为 ${explicit}，请在本页高级设置核对；未重排原映射。`);
    const value=previous??explicit;
    if(value!==undefined && used.has(value))throw Error('点表索引与已有转发索引冲突，请核对。');
    if(value!==undefined)used.add(value);
    indexes.set(candidate.pointId,value);
  }
  if (prepared.points.some(point=>!indexes.has(point.id)))
    throw Error('点表与转发源点不一致，请展开本页高级设置核对。');
  // Reserve every explicit/previous index before assigning new ones. Reordering
  // file rows never renumbers an existing point, and new points cannot reuse it.
  let next=1;
  for(const candidate of candidates)if(indexes.get(candidate.pointId)===undefined){
    while(used.has(next))next++;
    if(next>65535)throw Error('接收端监控索引已用尽。');
    indexes.set(candidate.pointId,next);used.add(next++);
  }
  return {status:'saved', ...await saveQuickForwarding(context,prepared,settings,
    prepared.points.map(point=>indexes.get(point.id)),makeClient)};
}

// Enabled only by a validated, explicitly scoped local test deployment.
export async function generateSimulationForwarding(context, simulation, makeClient=createForwardingClient) {
  if (!simulation || simulation.projectId !== context.projectId || simulation.remoteAddress !== '127.0.0.1'
      || !Number.isInteger(simulation.remotePort) || simulation.remotePort<1 || simulation.remotePort>65535 || typeof simulation.nodeId !== 'string')
    throw Error('本机模拟设置与当前工程不匹配，未生成转发配置。');
  const prepared=await prepareQuickForwarding(context, makeClient);
  if (prepared.status==='existing') return prepared;
  if (prepared.nodeId!==simulation.nodeId) throw Error('采集点不属于本机模拟节点，未生成转发配置。');
  return {status:'saved', ...await saveQuickForwarding(context, prepared,
    {remoteAddress:'127.0.0.1',remotePort:simulation.remotePort,stationId:0}, prepared.points.map((_,i)=>i), makeClient, {simulation:true})};
}
