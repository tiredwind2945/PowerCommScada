// Adapt the original acquisition-channel view to normalized local data.  File
// names and uploaded bytes come from the server source baseline when available.
import {newSource} from './setup-client.mjs';

export function localChannelsForEngineering(configuration) {
  const counts=new Map();
  for(const point of configuration.points||[]) counts.set(point.channelId,(counts.get(point.channelId)||0)+1);
  for(const [id,count] of Object.entries(configuration.pointCounts||{})) counts.set(id,count);
  return configuration.channels.map(channel=>{
    const count=counts.get(channel.id)||0;
    return {...newSource(),channelId:channel.id,name:channel.name,protocolId:channel.protocol,
      remoteAddress:channel.address||'',port:channel.port||0,commonAddress:channel.commonAddress||0,
      stationTimeZone:channel.timeZone||'UTC',...(channel.protocol==='iec61850'?{mms:channel.mms}:{}),
      // This is only a presentation marker, never an uploaded file or stored configuration.
      files:channel.protocol==='iec61850'?[]:channel.sourceFile?[channel.sourceFile]:channel.pointTable?.file?[channel.pointTable.file]:count?[{fileId:`local-${channel.id}`,name:`已保存点表（${count} 点）`,format:'normalized',
        sha256:'',sheetName:'',headerRow:1,mapping:{},defaults:{},localNormalized:true}]:[]};
  });
}

// Only channel settings are projected here. Point-table replacement and
// removal require explicit, separately checked operations.
export function applyLocalChannelEdits(configuration,sources) {
  const previous=new Map(configuration.channels.map(channel=>[channel.id,channel]));
  const channelsWithPoints=new Set(configuration.points.map(point=>point.channelId));
  const ids=new Set();
  const channels=sources.map(source=>{
    if(!source.channelId||ids.has(source.channelId))throw Error('采集通道标识无效或重复。');
    ids.add(source.channelId);
    const saved=previous.get(source.channelId)||{};
    if(channelsWithPoints.has(source.channelId)&&!source.files?.some(file=>file.localNormalized===true))
      throw Error('点表已移除或替换，请先完成点表解析和引用核验。');
    return {...saved,id:source.channelId,name:source.name,enabled:saved.enabled??true,
      protocol:source.protocolId,address:source.remoteAddress,port:source.port,
      commonAddress:source.commonAddress,timeZone:source.stationTimeZone||'UTC'};
  });
  const removed=new Set(configuration.channels.filter(channel=>!ids.has(channel.id)).map(channel=>channel.id));
  const removedPoints=new Set(configuration.points.filter(point=>removed.has(point.channelId)).map(point=>point.id));
  if(configuration.mappings.some(mapping=>removedPoints.has(mapping.pointId)))
    throw Error('采集通道仍有关联的转发映射，请先处理映射。');
  return {...configuration,channels,points:configuration.points.filter(point=>!removed.has(point.channelId))};
}
