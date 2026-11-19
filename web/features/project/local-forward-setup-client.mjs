import {createLocalForwardClient,LocalForwardError} from './local-forward-client.mjs';
import {localChannelsForEngineering} from './local-forward-projection.mjs';
import {emptySetup} from './setup-client.mjs';

// Bridges the existing acquisition editor to the local configuration contract.
// All source files, parser evidence and edits remain in this page's memory.
export function createLocalForwardSetupClient({csrfToken,fetchImpl,isCurrent=()=>true,onRecovery=()=>{}}={}) {
  const local=createLocalForwardClient({csrfToken,fetchImpl,isCurrent,onRecovery});
  const staged=new Map();let snapshot=null;
  const signature=file=>JSON.stringify([file.sha256,file.format,file.sheetName||'',file.headerRow||1,file.autoRecognize!==false,file.mapping||{},file.defaults||{},file.ioaStart??1,file.dataEndRow??null]);
  async function read() {
    const result=await local.directory();
    const counts=result.configuration.pointCounts;if(!counts||typeof counts!=='object'||Array.isArray(counts)||Object.values(counts).some(count=>!Number.isSafeInteger(count)||count<0))throw Error('采集通道点数无法核验，请刷新。');
    snapshot=result;staged.clear();
    const setup=emptySetup('local-project','forward');setup.sources=localChannelsForEngineering(result.configuration);
    return {schemaVersion:'1',projectId:'local-project',projectName:'采集转发',revisionId:'local-config',
      revisionRowVersion:result.generation,setupRowVersion:result.generation,setup,nodeIds:[],generationInputCurrent:false};
  }
  async function checkPointFile({channelId,file}) {
    if(!snapshot)throw Error('请先读取当前配置。');
    const auto=file.autoRecognize!==false,columns={};
    const mappings=Object.keys(file.mapping||{}),defaults=Object.keys(file.defaults||{});
    if(auto&&(mappings.length||defaults.length))throw Error('自动识别模式暂不支持手工列映射或默认值，请先清除这些设置。');
    if(!auto) {
      if(mappings.some(key=>!['name','ioa','typeId','unit'].includes(key))||defaults.some(key=>key!=='typeId'))
        throw Error('本机点表解析暂不支持所选字段映射或默认值，请清除后重试。');
      for(const [original,localName] of [['name','name'],['ioa','address'],['typeId','typeId'],['unit','unit']])
        if(Number.isInteger(file.mapping?.[original])&&file.mapping[original]>=0)columns[localName]=file.mapping[original];
        else if(Object.hasOwn(file.mapping||{},original))throw Error('本机点表解析不支持忽略所选列，请调整字段映射。');
    }
    const configuration={schemaVersion:1,channels:[{id:channelId,protocol:'iec104'}],points:[],destinations:[],mappings:[]};
    const fields={configuration,channelId,format:file.format,contentBase64:file.contentBase64,
      columns,sheetName:file.sheetName||'',headerRow:file.headerRow||1};
    if(auto) {fields.autoRecognize=true;fields.ioaStart=file.ioaStart??1;if(file.dataEndRow!==undefined)fields.dataEndRow=file.dataEndRow;}
    else if((file.ioaStart??1)!==1||file.dataEndRow!==undefined)throw Error('明确列映射模式暂不支持顺序地址或结束行。');
    else {
      fields.generateIds=true;
      const type=Number(file.defaults?.typeId||0);
      if(type){fields.defaultTypeId=type;delete columns.typeId;}
    }
    try {
      const result=await local.parsePoints(fields);const points=result.configuration?.points;
      if(!Array.isArray(points)||!points.length||points.some(point=>point.channelId!==channelId))throw Error('点表解析结果无法核验。');
      staged.set(file.fileId,{channelId,signature:signature(file),points});
      return {valid:true,issueCount:0,issues:[],warnings:[],files:[{fileId:file.fileId,channelId}]};
    } catch(error) {
      staged.delete(file.fileId);
      if(error instanceof LocalForwardError && error.status===422)
        return {valid:false,issueCount:1,issues:[{code:error.code||'IMPORT_INVALID',message:error.message,row:0,fileId:file.fileId,channelId}],warnings:[],files:[{fileId:file.fileId,channelId}]};
      throw error;
    }
  }
  async function saveAndApply(setup) {
    if(!snapshot)throw Error('请先读取当前配置。');
    if(!setup||!Array.isArray(setup.sources))throw Error('采集通道配置无效。');
    const full=await local.read();
    if(full.generation!==snapshot.generation||full.sha256!==snapshot.sha256)
      throw new LocalForwardError('配置已变化，请刷新后重新编辑。',{status:409,code:'GENERATION_CONFLICT'});
    const original=full.configuration,previous=new Map(original.channels.map(channel=>[channel.id,channel]));
    const ids=new Set(),channels=[],points=[];
    const byChannel=new Map();for(const point of original.points){const list=byChannel.get(point.channelId)||[];list.push(point);byChannel.set(point.channelId,list);}
    const oldPoints=new Map(original.points.map(point=>[point.id,point]));
    for(const source of setup.sources) {
      if(!source.channelId||ids.has(source.channelId))throw Error('采集通道标识无效或重复。');
      ids.add(source.channelId);const old=previous.get(source.channelId)||{};
      channels.push({...old,id:source.channelId,name:source.name,enabled:old.enabled??true,protocol:source.protocolId,
        address:source.remoteAddress,port:source.port,commonAddress:source.commonAddress,timeZone:source.stationTimeZone||'UTC'});
      if(!Array.isArray(source.files)||source.files.length!==1)throw Error('每个采集通道须选择一个点表。');
      const file=source.files[0];
      if(file.localNormalized){
        // The original upload is deliberately not retained. Do not pretend a
        // changed import setting was applied to its already-normalized points.
        if(file.sheetName||file.headerRow!==1||file.autoRecognize===false||file.ioaStart!==undefined||file.dataEndRow!==undefined||Object.keys(file.mapping||{}).length||Object.keys(file.defaults||{}).length)
          throw Error('原始点表未保存，修改导入设置请重新选择点表。');
        points.push(...(byChannel.get(source.channelId)||[]));
      }
      else {
        const parsed=staged.get(file.fileId);
        if(!parsed||parsed.channelId!==source.channelId||parsed.signature!==signature(file))throw Error('点表内容或设置已变化，请重新检查点表。');
        for(const point of parsed.points) {
          const oldPoint=oldPoints.get(point.id);
          if(oldPoint && (oldPoint.name!==point.name || (oldPoint.unit||'')!==(point.unit||'')))
            throw Error('替换点表会改变已有点名或单位，请先核对并通过点表维护处理。');
          points.push(oldPoint?{...point,...oldPoint,...(point.sourceOrder===undefined?{}:{sourceOrder:point.sourceOrder,sourceSheet:point.sourceSheet,sourceSheetOrder:point.sourceSheetOrder})}:point);
        }
      }
    }
    const retained=new Set(points.map(point=>point.id));
    if(original.mappings.some(mapping=>!retained.has(mapping.pointId)))
      throw Error('操作会移除有关联转发映射的点位，请先处理映射。');
    const candidate={...original,channels,points};
    return local.saveAndPublish(candidate,snapshot.generation);
  }
  return {read,checkPointFile,saveAndApply,status:local.status,retry:local.retry};
}
