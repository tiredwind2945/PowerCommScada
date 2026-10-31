import {createForwardingClient} from '../../features/forwarding/client.mjs';
import {createDestination, createMapping, sourceEligibility, newStableId, validateConfiguration, literalIp} from '../../features/forwarding/model.mjs';
import {readPendingForwardingOperation, persistPendingForwardingOperation, clearPendingForwardingOperation} from '../../features/forwarding/pending.mjs';

// The read is version-bound to the draft; the write uses both returned CAS versions.
export async function prepareQuickForwarding(context, makeClient=createForwardingClient) {
  if (readPendingForwardingOperation(context)) throw Error('上次转发保存结果尚未核实，请进入转发配置查询原操作。');
  const client=makeClient(context), draft=await client.draft();
  if (draft.configuration.destinations.length || draft.configuration.mappings.length) return {status:'existing'};
  let cursor='', points=[], nodeId='';
  do {
    const page=await client.sources({afterPointId:cursor,limit:128});
    if (page.revisionRowVersion!==draft.revisionRowVersion) throw Error('采集草稿已变化，请重新读取后生成转发草稿。');
    for (const point of page.points) {
      const eligible=sourceEligibility(point);
      if (!eligible.eligible || point.sourceKind==='calculated' || !['single_point','analog'].includes(point.type)) throw Error(`源点 ${point.name} 不支持快捷巡视转发，请在详细配置中核对。`);
      if (nodeId && nodeId!==eligible.nodeId) throw Error('采集点属于多个节点，请分别配置转发目标。');
      nodeId=eligible.nodeId; points.push(point);
      if (points.length>2048) throw Error('快捷转发最多支持 2048 个点，请分开配置。');
    }
    cursor=page.nextAfterPointId;
  } while(cursor);
  if (!points.length) throw Error('没有可转发的采集点，请先生成采集草稿。');
  return {status:'ready', points, nodeId, revisionRowVersion:draft.revisionRowVersion, configurationRowVersion:draft.configurationRowVersion};
}

export async function saveQuickForwarding(context, prepared, settings, indexes, makeClient=createForwardingClient, options={}) {
  if (readPendingForwardingOperation(context)) throw Error('上次转发保存结果尚未核实，请进入转发配置查询原操作。');
  if (!prepared || prepared.status!=='ready' || !literalIp(settings.remoteAddress) || !Number.isInteger(settings.remotePort) || settings.remotePort<1 || settings.remotePort>65535 || !Number.isInteger(settings.stationId) || settings.stationId<0 || settings.stationId>65535) throw Error('请填写有效的巡视主机 IP、端口与站号。');
  if (indexes.length!==prepared.points.length || indexes.some(i=>!Number.isInteger(i)||i<0||i>65535) || new Set(indexes).size!==indexes.length) throw Error('请为每个点填写互不重复的巡视监控索引（0–65535）。');
  const destination=createDestination('udpSender',prepared.nodeId);destination.name=options.simulation?'巡视模拟接收器（候选索引）':'巡视主机 UDP 点值';destination.enabled=true;
  destination.qualityLossPolicy='allowWithDiagnostic';destination.sendPolicy.mode='everyUpdate';
  Object.assign(destination.udpSender,{remoteAddress:settings.remoteAddress,remotePort:settings.remotePort,localAddress:'0.0.0.0',payloadProfileId:'ev8000.point.v1',stationId:settings.stationId,timestampZone:'Asia/Shanghai',missingSourceTime:'sendTime',ackMode:'none'});
  const mappings=prepared.points.map((point,i)=>{const mapping=createMapping(destination,point,i);mapping.udpAddress.monitorIndex=indexes[i];return mapping;});
  const config={schemaVersion:1,projectId:context.projectId,destinations:[destination],mappings};
  const errors=validateConfiguration(config);if(errors.length)throw Error(errors[0]);
  const operationId=newStableId('operation');
  if(!persistPendingForwardingOperation(context,operationId))throw Error('无法记录转发保存操作，请检查浏览器会话存储。');
  try {
    const receipt=await makeClient(context).save(config,prepared.configurationRowVersion,prepared.revisionRowVersion,operationId);
    clearPendingForwardingOperation(context,operationId);
    return {count:mappings.length,receipt};
  } catch(error) {
    if(error.status!==0 && error.status!==502 && !(error.status>=500))clearPendingForwardingOperation(context,operationId);
    else throw Error('转发草稿保存结果未知，请进入转发配置查询原操作，确认前不要重复保存。');
    throw error;
  }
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
