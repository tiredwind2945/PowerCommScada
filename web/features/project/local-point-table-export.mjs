import {createLocalForwardClient} from './local-forward-client.mjs';

const types={single_point:'单点遥信',double_point:'双点遥信',analog:'遥测',counter:'累计量',enumeration:'枚举',text:'文本'};
const enabled=value=>value===false?'停用':'启用';
const csv=rows=>'\uFEFF'+rows.map(row=>row.map(value=>{
  const text=String(value??'');
  return '"'+(typeof value==='string'&&/^(?:[\t\r]|\s*[=+@\-])/u.test(text)?"'":'')+text.replaceAll('"','""')+'"';
}).join(',')).join('\r\n');
const order=(a,b)=>(a.sourceSheetOrder??Number.MAX_SAFE_INTEGER)-(b.sourceSheetOrder??Number.MAX_SAFE_INTEGER)||(a.sourceOrder??Number.MAX_SAFE_INTEGER)-(b.sourceOrder??Number.MAX_SAFE_INTEGER)||a.id.localeCompare(b.id);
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
    ...mappings.map(m=>{const p=points.get(m.pointId),c=channels.get(p.channelId);return [p.name,types[p.type]||p.type,p.unit,c.name,c.address,c.commonAddress,p.address,p.typeId,destination.name,destination.protocol,destination.address,destination.port,destination.commonAddress,m.address,m.typeId,m.key,m.monitorIndex,enabled(m.enabled),enabled(p.enabled),enabled(c.enabled),enabled(destination.enabled),m.operation??'direct',m.scale??1,m.offset??0,p.id,m.unitId,m.table,m.valueEncoding,m.registerCount,m.wordOrder,m.byteOrder];})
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
