import {createLocalForwardClient} from './local-forward-client.mjs';

const types={single_point:'单点遥信',double_point:'双点遥信',analog:'遥测',counter:'累计量',enumeration:'枚举',text:'文本'};
const enabled=value=>value===null?'未知':value===false?'停用':'启用';
const csv=rows=>'\uFEFF'+rows.map(row=>row.map(value=>{
  const text=String(value??'');
  return '"'+(typeof value==='string'&&/^(?:[\t\r]|\s*[=+@\-])/u.test(text)?"'":'')+text.replaceAll('"','""')+'"';
}).join(',')).join('\r\n');
const order=(a,b)=>(a.sourceSheetOrder??Number.MAX_SAFE_INTEGER)-(b.sourceSheetOrder??Number.MAX_SAFE_INTEGER)||(a.sourceOrder??Number.MAX_SAFE_INTEGER)-(b.sourceOrder??Number.MAX_SAFE_INTEGER)||(a.originalId??a.id).localeCompare(b.originalId??b.id);
const filename=name=>(name||'点表').replace(/[\\/:*?"<>|\x00-\x1f]/g,'_').slice(0,100);
export const pointTableFileName=(kind,name)=>`${kind==='acquisition'?'采集点表':'转发点表'}-${filename(name)}.csv`;

export function acquisitionPointTable(configuration,channelId) {
  const channel=configuration.channels.find(item=>item.id===channelId);
  if(!channel)throw Error('采集通道已变化，请刷新后重试。');
  const points=configuration.points.filter(point=>point.channelId===channelId).sort(order);
  return {name:pointTableFileName('acquisition',channel.name),content:csv([
    ['点名','点类型','采集 IOA','采集类型标识','单位','点位状态','通道名称','装置地址','端口','公共地址','点位 ID'],
    ...points.map(p=>[p.name,types[p.type]||p.type,p.address,p.typeId,p.unit,enabled(p.enabled),channel.name,channel.address,channel.port,channel.commonAddress,p.id])
  ])};
}

export function forwardingPointTable(configuration,destinationId) {
  const destination=configuration.destinations.find(item=>item.id===destinationId);
  if(!destination)throw Error('转发目标已变化，请刷新后重试。');
  const points=new Map(configuration.points.map(point=>[point.id,point]));
  const channels=new Map(configuration.channels.map(channel=>[channel.id,channel]));
  const mappings=configuration.mappings.filter(mapping=>mapping.destinationId===destinationId);
  if(mappings.some(mapping=>!points.has(mapping.pointId)||!channels.has(points.get(mapping.pointId).channelId)))throw Error('转发点来源不完整，请刷新并核对配置。');
  mappings.sort((a,b)=>order(points.get(a.pointId),points.get(b.pointId))||a.id.localeCompare(b.id));
  return {name:pointTableFileName('forwarding',destination.name),content:csv([
    ['点名','点类型','单位','采集通道','装置地址','采集公共地址','采集 IOA','采集类型标识','转发目标','转发协议','目标地址','目标端口','转发公共地址','转发地址 / IOA','转发类型标识','UDP 键','UDP 监控索引','映射状态','点位状态','通道状态','目标状态','转换方式','倍率','偏移','点位 ID','Modbus 单元 ID','Modbus 表','Modbus 编码','Modbus 寄存器数','Modbus 字序','Modbus 字节序'],
    ...mappings.map(m=>{const p=points.get(m.pointId),c=channels.get(p.channelId);return [p.name,types[p.type]||p.type,p.unit,c.name,c.address,c.commonAddress,p.address,p.typeId,destination.name,destination.protocol,destination.address,destination.port,destination.commonAddress,m.address,m.typeId,m.key,m.monitorIndex,enabled(m.enabled),enabled(p.enabled),enabled(c.enabled),enabled(destination.enabled),m.operation??'direct',m.scale??1,m.offset??0,p.originalId??p.id,m.unitId,m.table,m.valueEncoding,m.registerCount,m.wordOrder,m.byteOrder];})
  ])};
}

export async function readLocalPointTable({kind,id,generation,csrfToken,isCurrent,signal,fetchImpl}) {
  const client=createLocalForwardClient({csrfToken,isCurrent,fetchImpl});
  const result=await client.read(signal);
  if(result.generation!==generation)throw Error('配置已变化，请刷新后重试。');
  if(kind==='acquisition')return acquisitionPointTable(result.configuration,id);
  if(kind==='forwarding')return forwardingPointTable(result.configuration,id);
  throw Error('点表类型无效。');
}

// Export a saved platform draft through its authorized, version-pinned point
// pages. Source row order is deliberately not inferred from point IDs or IOAs.
export async function readDraftAcquisitionPointTable({source,revisionId,revisionRowVersion,setupRowVersion,pointClient,setupClient,isCurrent=()=>true,signal}) {
  if(!source?.channelId||!revisionId||!revisionRowVersion||!setupRowVersion)throw Error('采集草稿范围或版本无效，请重新读取。');
  const points=[],ids=new Set();let pageNumber=1,totalCount,totalPages;
  do {
    if(!isCurrent()||signal?.aborted)throw new DOMException('已取消读取','AbortError');
    const page=await pointClient.page(revisionId,{pageNumber,pageSize:100,channelId:source.channelId,expectedRevisionRowVersion:revisionRowVersion},signal);
    if(page.revisionRowVersion!==revisionRowVersion||page.pageNumber!==pageNumber||!Number.isSafeInteger(page.totalCount)||page.totalCount<0||page.totalCount>200000||page.totalPages!==Math.max(1,Math.ceil(page.totalCount/100))||page.points.length!==Math.min(100,Math.max(0,page.totalCount-(pageNumber-1)*100))||(totalCount!==undefined&&(page.totalCount!==totalCount||page.totalPages!==totalPages)))throw Error('采集点表已变化，请刷新后重试。');
    totalCount=page.totalCount;totalPages=page.totalPages;
    for(const point of page.points){
      const inputs=point.inputs.filter(input=>input.channelId===source.channelId);
      if(ids.has(point.id)||inputs.length!==1)throw Error('采集点来源不唯一，请核对后导出。');
      ids.add(point.id);const input=inputs[0];
      points.push({id:point.id,channelId:source.channelId,name:point.name,type:point.type,unit:point.unit,address:input.ioa,typeId:input.typeId,enabled:input.enabled});
    }
    pageNumber++;
  } while(pageNumber<=totalPages);
  if(!isCurrent()||signal?.aborted)throw new DOMException('已取消读取','AbortError');
  const latest=await setupClient.read(revisionId);
  if(!isCurrent()||signal?.aborted)throw new DOMException('已取消读取','AbortError');
  if(latest.revisionRowVersion!==revisionRowVersion||latest.setupRowVersion!==setupRowVersion)throw Error('采集草稿已变化，请刷新后重试。');
  return acquisitionPointTable({channels:[{id:source.channelId,name:source.name,address:source.remoteAddress,port:source.port,commonAddress:source.commonAddress}],points},source.channelId);
}

// The platform has different storage, so project its validated draft and
// version-pinned source pages into the same CSV representation as local mode.
export async function readDraftForwardingPointTable({targetId,revisionId,revisionRowVersion,configurationRowVersion,contentSha256,forwardingClient,setupClient,isCurrent=()=>true,signal}) {
  const checkCurrent=()=>{if(!isCurrent()||signal?.aborted)throw new DOMException('已取消读取','AbortError');};
  const checkDraft=draft=>{if(draft.revisionId!==revisionId||draft.revisionRowVersion!==revisionRowVersion||draft.configurationRowVersion!==configurationRowVersion||draft.contentSha256!==contentSha256)throw Error('转发草稿已变化，请刷新后重试。');};
  checkCurrent();const draft=await forwardingClient.draft(signal);checkCurrent();checkDraft(draft);
  const target=draft.configuration.destinations.find(item=>item.destinationId===targetId);
  if(!target)throw Error('转发目标已变化，请刷新后重试。');
  const mappings=draft.configuration.mappings.filter(item=>item.destinationId===targetId);
  const ranges=draft.configuration.iec104Ranges.filter(item=>item.destinationId===targetId);
  const setup=await setupClient.read(revisionId);checkCurrent();
  if(setup.revisionRowVersion!==revisionRowVersion)throw Error('采集草稿已变化，请刷新后重试。');
  const sourceChannels=new Map();
  for(const source of setup.setup?.sources||[]){if(sourceChannels.has(source.channelId))throw Error('采集通道资料不唯一，请核对后导出。');sourceChannels.set(source.channelId,source);}
  const ids=[...new Set(mappings.map(item=>item.sourcePointId))],points=new Map();
  for(let offset=0;offset<ids.length;offset+=100){
    checkCurrent();const selectedPointIds=ids.slice(offset,offset+100);
    const page=await forwardingClient.sourcePage({revisionRowVersion,pageNumber:1,pageSize:100,acquiredOnly:false,selectedPointIds},signal);checkCurrent();
    if(page.revisionRowVersion!==revisionRowVersion||page.pageNumber!==1||page.totalPages!==1||page.totalCount!==selectedPointIds.length||page.points.length!==selectedPointIds.length)throw Error('部分转发来源不存在或已变化，请核对草稿。');
    for(const point of page.points){if(!selectedPointIds.includes(point.id)||points.has(point.id))throw Error('转发来源身份无法核验，请刷新后重试。');points.set(point.id,point);}
  }
  const projectedPoints=[],channels=new Map(),projectedMappings=[];
  const calculatedChannel='@calculated';
  function project(point,input,mapping) {
    let channel;
    if(point.sourceKind==='calculated')channel={id:calculatedChannel,name:'中心计算',enabled:null};
    else{
      const source=sourceChannels.get(input.channelId);
      if(!source||source.nodeId!==input.nodeId||input.nodeId!==target.nodeId||!(setup.generationInputCurrent??setup.generationCurrent))throw Error('转发采集通道资料不完整或未生成当前点表，请核对后导出。');
      channel={id:source.channelId,name:source.name,address:source.remoteAddress,commonAddress:source.commonAddress,enabled:null};
    }
    channels.set(channel.id,channel);
    const pointKey=`@export-${projectedPoints.length}`;
    projectedPoints.push({id:pointKey,originalId:point.id,channelId:channel.id,name:point.name,type:point.type,unit:point.unit,address:input.ioa,typeId:input.typeId,enabled:input.enabled});
    const address=mapping.iec104Address||mapping.modbusAddress||mapping.udpAddress||{};
    projectedMappings.push({id:mapping.mappingId,destinationId:targetId,pointId:pointKey,enabled:mapping.enabled,operation:mapping.operation,scale:mapping.scale,offset:mapping.offset,address:address.ioa??address.offset,typeId:address.typeId,key:address.key,monitorIndex:address.monitorIndex,unitId:address.unitId,table:address.table,valueEncoding:address.valueEncoding,registerCount:address.registerCount,wordOrder:address.wordOrder,byteOrder:address.byteOrder});
    if(projectedMappings.length>200000)throw Error('转发点超过 200000 点导出上限。');
  }
  for(const mapping of mappings){
    const point=points.get(mapping.sourcePointId);
    if(!point||point.type!==mapping.expectedPointType||((mapping.sourceKind==='calculated')!==(point.sourceKind==='calculated')))throw Error('转发来源类型已变化，请核对草稿。');
    let input;
    if(point.sourceKind==='calculated'){
      input={channelId:calculatedChannel,enabled:true};
    }else{
      const candidates=point.inputs.filter(item=>item.nodeId===target.nodeId),active=candidates.filter(item=>item.enabled);
      if(point.inputs.filter(item=>item.enabled).length>1)throw Error('转发采集来源不唯一或不属于目标节点，请核对草稿。');
      if(active.length===1)input=active[0];else if(!active.length&&candidates.length===1&&!point.inputs.some(item=>item.enabled))input=candidates[0];else throw Error('转发采集来源不唯一或不属于目标节点，请核对草稿。');
    }
    project(point,input,mapping);
  }
  const matched=new Map(ranges.map(range=>[range.rangeId,0]));
  for(const channelId of new Set(ranges.map(range=>range.sourceChannelId))){
    const channelRanges=ranges.filter(range=>range.sourceChannelId===channelId),seen=new Set();let pageNumber=1,totalCount,totalPages;
    do {
      checkCurrent();const page=await forwardingClient.sourcePage({revisionRowVersion,pageNumber,pageSize:100,nodeId:target.nodeId,channelId,acquiredOnly:true},signal);checkCurrent();
      if(page.revisionRowVersion!==revisionRowVersion||page.pageNumber!==pageNumber||!Number.isSafeInteger(page.totalCount)||page.totalCount<0||page.totalCount>200000||page.totalPages!==Math.max(1,Math.ceil(page.totalCount/100))||page.points.length!==Math.min(100,Math.max(0,page.totalCount-(pageNumber-1)*100))||(totalCount!==undefined&&(page.totalCount!==totalCount||page.totalPages!==totalPages)))throw Error('区间来源点表已变化，请刷新后重试。');
      totalCount=page.totalCount;totalPages=page.totalPages;
      for(const point of page.points){
        if(seen.has(point.id)||point.sourceKind==='calculated')throw Error('区间来源身份无法核验，请刷新后重试。');seen.add(point.id);
        for(const range of channelRanges){
          const inputs=point.inputs.filter(input=>input.channelId===channelId&&input.nodeId===target.nodeId&&input.typeId===range.sourceTypeId&&input.ioa>=range.firstInputIoa&&input.ioa<=range.lastInputIoa);
          if(!inputs.length)continue;
          if(inputs.length!==1||(range.enabled&&target.enabled&&(!inputs[0].enabled||point.inputs.filter(input=>input.enabled).length!==1))||point.type!==([1,30].includes(range.sourceTypeId)?'single_point':'analog'))throw Error('区间采集来源不唯一或类型不匹配，请核对草稿。');
          const input=inputs[0];matched.set(range.rangeId,matched.get(range.rangeId)+1);
          project(point,input,{mappingId:`@range-${range.rangeId}-${point.id}`,enabled:range.enabled,operation:'direct',scale:1,offset:0,iec104Address:{ioa:range.firstOutputIoa+input.ioa-range.firstInputIoa,typeId:range.outputTypeId}});
        }
      }
      pageNumber++;
    } while(pageNumber<=totalPages);
  }
  if([...matched.values()].some(count=>count===0))throw Error('转发区间没有匹配采集点，点表无法表达该区间，请先核对配置。');
  const finalDraft=await forwardingClient.draft(signal);checkCurrent();checkDraft(finalDraft);
  const finalSetup=await setupClient.read(revisionId);checkCurrent();
  if(finalSetup.revisionRowVersion!==revisionRowVersion||finalSetup.setupRowVersion!==setup.setupRowVersion)throw Error('采集草稿已变化，请刷新后重试。');
  const protocol=target[target.protocol];
  return forwardingPointTable({channels:[...channels.values()],points:projectedPoints,mappings:projectedMappings,destinations:[{id:targetId,name:target.name,protocol:target.protocol,address:target.protocol==='udpSender'?protocol.remoteAddress:protocol.listenAddress,port:target.protocol==='udpSender'?protocol.remotePort:protocol.port,commonAddress:protocol.commonAddress,enabled:target.enabled}]},targetId);
}

// The picker must open directly from the click, before any asynchronous read.
export function choosePointTableFile(kind,name,picker=globalThis.showSaveFilePicker) {
  if(typeof picker!=='function')throw Error('当前浏览器不支持选择保存位置，请使用支持此功能的浏览器。');
  return picker.call(globalThis,{suggestedName:pointTableFileName(kind,name),types:[{description:'CSV 点表',accept:{'text/csv':['.csv']}}]});
}

export async function writePointTable(handle,table,isCurrent=()=>true) {
  if(!isCurrent())return;
  const stream=await handle.createWritable();
  try {
    if(!isCurrent()){await stream.abort();return;}
    await stream.write(new Blob([table.content],{type:'text/csv;charset=utf-8'}));
    if(!isCurrent()){await stream.abort();return;}
    await stream.close();
  } catch(error) {
    try{await stream.abort();}catch{}
    throw error;
  }
}
