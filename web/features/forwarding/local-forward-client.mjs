import {createLocalForwardClient,LocalForwardError} from '../project/local-forward-client.mjs';
import {createDestination,emptyConfiguration,validateConfiguration} from './model.mjs';

// Projection for the existing editor; the local node and revision labels only
// identify this page's in-memory view and never leave through an old API.
const nodeId='local-node';
const version='local-config';
const abortIfNeeded=signal=>{if(signal?.aborted)throw new DOMException('已取消读取','AbortError');};
function destination(row) {
  const value=createDestination(row.protocol,nodeId),protocol=row.protocol;
  value.destinationId=row.id;value.name=row.name;value.enabled=row.enabled??true;
  value.qualityLossPolicy=row.qualityLossPolicy||'reject';
  value.sendPolicy={mode:row.sendMode||'onChange',deadband:row.deadband??0,intervalMs:row.intervalMs??1000,durable:false};
  const cfg=value[protocol];
  if(!cfg)throw Error('当前转发协议不能在原页面编辑。');
  if(protocol==='iec104Server')Object.assign(cfg,{listenAddress:row.address,port:row.port,commonAddress:row.commonAddress,maximumConnections:row.maximumConnections??4,independentSessions:row.independentSessions??false,interrogationEnabled:row.interrogationEnabled??true,stationTimeZone:row.timeZone||'UTC'});
  if(protocol==='iec104Server'&&Object.hasOwn(row,'allowedClientAddresses'))cfg.allowedClientAddresses=row.allowedClientAddresses;
  if(protocol==='modbusTcpServer')Object.assign(cfg,{listenAddress:row.address,port:row.port,defaultUnitId:row.defaultUnitId??1,maximumConnections:row.maximumConnections??16});
  if(protocol==='udpSender'){
    Object.assign(cfg,{remoteAddress:row.address,remotePort:row.port,localAddress:row.localAddress||'0.0.0.0',localPort:row.localPort??0,payloadProfileId:row.payloadProfileId||'powercomm.point.v1',maximumDatagramBytes:row.maximumDatagramBytes??1400,batchWindowMs:row.batchWindowMs??5,maximumPointsPerBatch:row.maximumPointsPerBatch??64,ackMode:row.ackMode||'none',ackTimeoutMs:row.ackTimeoutMs??1000,maximumRetries:row.maximumRetries??2,maximumPendingBatches:row.maximumPendingBatches??256});
    for(const key of ['stationId','timestampZone','missingSourceTime'])if(Object.hasOwn(row,key))cfg[key]=row[key];
  }
  return value;
}
function mapping(row,protocol,point) {
  if(!point)throw Error('转发映射引用的来源点不存在。');
  const value={mappingId:row.id,destinationId:row.destinationId,sourcePointId:row.pointId,expectedPointType:point.type,enabled:row.enabled??true,operation:row.operation||'direct',scale:row.scale??1,offset:row.offset??0};
  if(protocol==='iec104Server')value.iec104Address={ioa:row.address,typeId:row.typeId};
  else if(protocol==='modbusTcpServer')value.modbusAddress={unitId:row.unitId??1,table:row.table,offset:row.address,valueEncoding:row.valueEncoding,registerCount:row.registerCount??1,wordOrder:row.wordOrder||'mostSignificantFirst',byteOrder:row.byteOrder||'bigEndian'};
  else if(protocol==='udpSender')value.udpAddress={key:row.key,...(row.monitorIndex===undefined?{}:{monitorIndex:row.monitorIndex})};
  else throw Error('转发映射协议不受支持。');
  return value;
}
function serializeDestination(value) {
  if(value.nodeId!==nodeId)throw Error('本机转发目标范围无效。');
  const p=value.protocol,cfg=value[p];
  const row={id:value.destinationId,name:value.name,enabled:value.enabled,protocol:p,address:p==='udpSender'?cfg.remoteAddress:cfg.listenAddress,port:p==='udpSender'?cfg.remotePort:cfg.port,qualityLossPolicy:value.qualityLossPolicy,sendMode:value.sendPolicy.mode,deadband:value.sendPolicy.deadband,intervalMs:value.sendPolicy.intervalMs};
  if(p==='iec104Server'){Object.assign(row,{commonAddress:cfg.commonAddress,maximumConnections:cfg.maximumConnections,independentSessions:cfg.independentSessions,interrogationEnabled:cfg.interrogationEnabled,timeZone:cfg.stationTimeZone});if(Object.hasOwn(cfg,'allowedClientAddresses'))row.allowedClientAddresses=cfg.allowedClientAddresses;}
  else if(p==='modbusTcpServer')Object.assign(row,{defaultUnitId:cfg.defaultUnitId,maximumConnections:cfg.maximumConnections});
  else if(p==='udpSender')for(const key of ['localAddress','localPort','payloadProfileId','maximumDatagramBytes','batchWindowMs','maximumPointsPerBatch','ackMode','ackTimeoutMs','maximumRetries','maximumPendingBatches','stationId','timestampZone','missingSourceTime'])if(Object.hasOwn(cfg,key))row[key]=cfg[key];
  else throw Error('转发协议不受支持。');
  return row;
}
function serializeMapping(value,protocol) {
  const row={id:value.mappingId,pointId:value.sourcePointId,destinationId:value.destinationId,enabled:value.enabled,operation:value.operation,scale:value.scale,offset:value.offset};
  if(protocol==='iec104Server')Object.assign(row,{address:value.iec104Address.ioa,typeId:value.iec104Address.typeId});
  else if(protocol==='modbusTcpServer'){const a=value.modbusAddress;Object.assign(row,{address:a.offset,unitId:a.unitId,table:a.table,valueEncoding:a.valueEncoding,registerCount:a.registerCount,wordOrder:a.wordOrder,byteOrder:a.byteOrder});}
  else if(protocol==='udpSender')Object.assign(row,value.udpAddress);
  else throw Error('转发映射协议不受支持。');
  return row;
}
import {reviewLocalPublication} from '../project/local-publication-review.mjs';

export function createLocalForwardingClient(context,fetchImpl) {
  const local=createLocalForwardClient({csrfToken:context.csrfToken,fetchImpl});let snapshot,projected,snapshotKind;const cachedPoints=new Map();
  const requireSnapshot=()=>{if(!snapshot)throw Error('请先读取当前配置。');};
  async function draft(signal,full=false){
    abortIfNeeded(signal);
    if(full){requireSnapshot();snapshot=await local.selection(snapshot.generation,snapshot.sha256,signal);snapshotKind='selection';}
    else {snapshot=await local.directory(signal);snapshotKind='directory';}
    abortIfNeeded(signal);cachedPoints.clear();
    if(full){const channels=new Map(snapshot.configuration.channels.map(channel=>[channel.id,channel]));for(const p of snapshot.configuration.points){const channel=channels.get(p.channelId);const point=pointFromCatalog({...p,channelEnabled:channel?.enabled??true});cachedPoints.set(point.id,point);}}
    if(!full){const counts=snapshot.configuration.mappingCounts;if(!counts||typeof counts!=='object'||Array.isArray(counts)||Object.values(counts).some(count=>!Number.isSafeInteger(count)||count<0))throw Error('转发点数无法核验，请刷新。');}
    const cfg=emptyConfiguration(context.projectId);const ds=new Map(snapshot.configuration.destinations.map(d=>[d.id,d]));const ps=new Map((snapshot.configuration.points||[]).map(p=>[p.id,p]));
    cfg.destinations=snapshot.configuration.destinations.map(destination);
    cfg.mappings=(snapshot.configuration.mappings||[]).map(m=>mapping(m,ds.get(m.destinationId)?.protocol,ps.get(m.pointId)));
    const issues=validateConfiguration(cfg);if(issues.length)throw Error(`当前配置无法由原页面安全编辑：${issues[0]}`);
    projected=structuredClone(cfg);
    return {schemaVersion:1,projectId:context.projectId,revisionId:version,revisionRowVersion:snapshot.generation,configurationRowVersion:snapshot.generation,contentSha256:snapshot.sha256,configuration:cfg,partial:!full,mappingCounts:full?null:snapshot.configuration.mappingCounts};
  }
  const pointFromCatalog=p=>({id:p.id,name:p.name,type:p.type,unit:p.unit||'',...(Number.isSafeInteger(p.sourceOrder)?{sourceOrder:p.sourceOrder,sourceSheet:p.sourceSheet,sourceSheetOrder:p.sourceSheetOrder}:{}),sourceStatus:(p.enabled??true)&&(p.channelEnabled??true)?'active':'disabled',inputs:[{bindingId:p.id,channelId:p.channelId,nodeId,enabled:(p.enabled??true)&&(p.channelEnabled??true),...(p.mmsReference?{protocol:"iec61850",reference:p.mmsReference,mmsType:p.mmsType}:{ioa:p.address,typeId:p.typeId})}]});
  async function sources({afterPointId='',nodeId:node='',q='',limit=64}={},signal){
    requireSnapshot();abortIfNeeded(signal);if(node&&node!==nodeId)throw Error('采集来源范围无效。');
    const result=await local.catalog({generation:snapshot.generation,sha256:snapshot.sha256,after:afterPointId,q,limit:String(limit)},signal);
    if(result.generation!==snapshot.generation||result.sha256!==snapshot.sha256||!Array.isArray(result.catalog?.points))throw new LocalForwardError('采集点目录已变化或响应无效。',{status:409,code:'GENERATION_CONFLICT'});
    const points=result.catalog.points.map(pointFromCatalog);for(const point of points)cachedPoints.set(point.id,point);
    return {revisionRowVersion:snapshot.generation,nodes:[{nodeId}],points,nextAfterPointId:result.catalog.nextAfterPointId||''};
  }
  async function sourcePage({revisionRowVersion,pageNumber=1,pageSize=50,nodeId:node='',channelId='',pointType='',q='',selectedPointIds,searchSelectionIndexes=[]},signal){
    requireSnapshot();abortIfNeeded(signal);if(revisionRowVersion!==snapshot.generation)throw new LocalForwardError('配置已变化，请重新读取。',{status:409,code:'GENERATION_CONFLICT'});
    if(node&&node!==nodeId)throw Error('采集来源范围无效。');
    if(!selectedPointIds){
      const result=await local.catalog({generation:snapshot.generation,sha256:snapshot.sha256,limit:String(pageSize),pageNumber:String(pageNumber),channelId,pointType,q,searchFields:'nameId'},signal);abortIfNeeded(signal);
      const data=result.catalog,totalPages=Math.max(1,Math.ceil(data?.count/pageSize));
      if(result.generation!==snapshot.generation||result.sha256!==snapshot.sha256||!data||!Number.isSafeInteger(data.count)||data.count<0||!Number.isSafeInteger(data.pageNumber)||data.pageNumber<1||data.pageNumber>totalPages||!Array.isArray(data.points)||data.points.length>pageSize)throw new LocalForwardError('采集点目录已变化或响应无效。',{status:409,code:'GENERATION_CONFLICT'});
      const points=data.points.map(pointFromCatalog);for(const point of points)cachedPoints.set(point.id,point);
      return {revisionRowVersion:snapshot.generation,points,nodes:[{nodeId}],channels:snapshot.configuration.channels.map(c=>({channelId:c.id,nodeId,name:c.name})),totalCount:data.count,pageNumber:data.pageNumber,pageSize,totalPages};
    }
    const byId=cachedPoints;
    if(selectedPointIds.some(id=>!byId.has(id)))throw Error('已选点资料不完整，请刷新后重试。');
    const indexed=selectedPointIds.map((id,index)=>({...byId.get(id),selectionIndex:index}));
    const extra=new Set(searchSelectionIndexes);const filtered=indexed.filter(p=>(!channelId||p.inputs.some(i=>i.channelId===channelId))&&(!pointType||p.type===pointType)&&(!q||p.name.toLowerCase().includes(q.toLowerCase())||p.id.toLowerCase().includes(q.toLowerCase())||extra.has(p.selectionIndex)));
    const totalPages=Math.max(1,Math.ceil(filtered.length/pageSize)),actualPage=pageNumber==='last'?totalPages:Math.min(pageNumber,totalPages);
    return {revisionRowVersion:snapshot.generation,points:filtered.slice((actualPage-1)*pageSize,actualPage*pageSize),nodes:[{nodeId}],channels:snapshot.configuration.channels.map(c=>({channelId:c.id,nodeId,name:c.name})),totalCount:filtered.length,pageNumber:actualPage,pageSize,totalPages};
  }
  async function save(value,expectedGeneration,_revision,_operation,signal){
    requireSnapshot();abortIfNeeded(signal);const issues=validateConfiguration(value);if(issues.length)throw Error(issues[0]);
    if(value.iec104Ranges.length)throw Error('本机配置暂不支持保存地址区间，请先移除区间。');
    if(snapshotKind!=='complete'){
      const old=snapshot,kind=snapshotKind;
      const noMappings=kind==='directory'&&Object.values(old.configuration.mappingCounts).every(count=>count===0);
      if(kind==='directory'&&!noMappings&&value.mappings.length)throw Error('请先读取转发点后再修改映射。');
      const full=await local.read(signal);abortIfNeeded(signal);
      if(full.generation!==old.generation||full.sha256!==old.sha256)throw new LocalForwardError('配置已变化，请刷新后重新编辑。',{status:409,code:'GENERATION_CONFLICT'});
      if(noMappings&&full.configuration.mappings.length)throw new LocalForwardError('配置已变化，请刷新后重新编辑。',{status:409,code:'GENERATION_CONFLICT'});
      if(kind==='directory'&&!noMappings){
        const ids=new Set(value.destinations.map(d=>d.destinationId));
        const ds=new Map(full.configuration.destinations.map(d=>[d.id,d])),ps=new Map(full.configuration.points.map(p=>[p.id,p]));
        const fullMappings=full.configuration.mappings.map(m=>mapping(m,ds.get(m.destinationId)?.protocol,ps.get(m.pointId)));
        value={...value,mappings:fullMappings.filter(m=>ids.has(m.destinationId))};projected={...projected,mappings:fullMappings};
      }
      const completeIssues=validateConfiguration(value);if(completeIssues.length)throw Error(completeIssues[0]);
      snapshot=full;snapshotKind='complete';
    }
    const existingD=new Map(snapshot.configuration.destinations.map(d=>[d.id,d])),oldD=new Map(projected.destinations.map(d=>[d.destinationId,d]));
    const existingM=new Map(snapshot.configuration.mappings.map(m=>[m.id,m])),oldM=new Map(projected.mappings.map(m=>[m.mappingId,m]));
    const destinations=value.destinations.map(d=>JSON.stringify(d)===JSON.stringify(oldD.get(d.destinationId))?existingD.get(d.destinationId):serializeDestination(d));
    const protocols=new Map(value.destinations.map(d=>[d.destinationId,d.protocol]));
    const mappings=value.mappings.map(m=>JSON.stringify(m)===JSON.stringify(oldM.get(m.mappingId))?existingM.get(m.mappingId):serializeMapping(m,protocols.get(m.destinationId)));
    const candidate={...snapshot.configuration,destinations,mappings};
    if(context.reviewLocalApply)await reviewLocalPublication(snapshot.configuration,candidate);
    abortIfNeeded(signal);
    const result=await local.saveAndPublish(candidate,expectedGeneration);abortIfNeeded(signal);return result;
  }
  return {draft,fullDraft:signal=>draft(signal,true),sources,sourcePage,save,batchPageSize:400};
}
