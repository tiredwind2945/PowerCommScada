import {sha256Hex} from '../../shared/crypto/browser-crypto.mjs';
import {createConfigurationWorkflow} from './configuration-lifecycle.mjs';
import {validPointFileCheck,checkedPreviewPage} from './point-file-check.mjs';
import {createLocalForwardClient,LocalForwardError} from './local-forward-client.mjs';
import {localChannelsForEngineering} from './local-forward-projection.mjs';
import {emptySetup} from './setup-client.mjs';
import {reviewLocalPublication} from './local-publication-review.mjs';

const canonicalObject = value => Array.isArray(value)?value.map(canonicalObject):
  value&&typeof value==='object'?Object.fromEntries(Object.keys(value).sort().map(key=>[key,canonicalObject(value[key])])):value;
const same = (a,b) => a===b||JSON.stringify(canonicalObject(a))===JSON.stringify(canonicalObject(b));
const baselineChannelFields=['id','name','enabled','protocol','address','port','commonAddress','timeZone'];

// Bridges the existing acquisition editor to the local configuration contract.
// Server drafts retain source baselines and the common planner owns merging.
export function createLocalForwardSetupClient({csrfToken,fetchImpl,isCurrent=()=>true,onRecovery=()=>{},reviewApply=false}={}) {
  const local=createLocalForwardClient({csrfToken,fetchImpl,isCurrent,onRecovery});
  const originals=configuration=>Object.fromEntries(configuration.channels.filter(c=>c.scl).map(c=>[c.scl.sha256,c.scl]));
  async function uploadScl(file) {
    if(!file||!/\.(scd|cid|icd|scl)$/i.test(file.name)||file.size<16||file.size>2*1024*1024)
      throw Error('请选择 2 MiB 以内的 SCD、CID、ICD 或 SCL 文件。');
    const bytes=new Uint8Array(await file.arrayBuffer()),sha256=await sha256Hex(bytes);
    let binary='';for(let offset=0;offset<bytes.length;offset+=16384)binary+=String.fromCharCode(...bytes.subarray(offset,offset+16384));
    return {name:file.name,bytes:file.size,sha256,contentBase64:btoa(binary)};
  }
  async function sclCatalog(resource,{ied='',accessPoint='',report='',offset=0}={}) {
    const r=(await local.mmsModel({resource,ied,accessPoint,report,offset})).catalog;
    if(!r||r.sha256!==resource.sha256||r.ied!==ied||r.accessPoint!==accessPoint||r.offset!==offset
      ||!Number.isSafeInteger(r.total)||r.total<0||!(ied?Array.isArray(r.reports)&&Array.isArray(r.points):Array.isArray(r.devices)))
      throw Error('SCL 目录范围无法核验。');
    return r;
  }
  let snapshot=null,resumedCandidate=null,resumedDraft=null;
  async function read() {
    const result=await local.directory(undefined,{includeSourceFiles:true});
    const counts=result.configuration.pointCounts;if(!counts||typeof counts!=='object'||Array.isArray(counts)||Object.values(counts).some(count=>!Number.isSafeInteger(count)||count<0))throw Error('采集通道点数无法核验，请刷新。');
    snapshot=result;resumedCandidate=null;resumedDraft=null;
    const setup=emptySetup('local-project','forward');setup.sources=localChannelsForEngineering(result.configuration);setup.sclOriginals=originals(result.configuration);setup.resolutions=Object.assign({},...result.configuration.channels.map(channel=>channel.sourceResolutions||{}));
    return {schemaVersion:'1',projectId:'local-project',projectName:'采集转发',revisionId:'local-config',
      revisionRowVersion:result.generation,setupRowVersion:result.generation,setup,nodeIds:[],generationInputCurrent:false};
  }
  async function previewPointFile({channelId,file,preview,signal}){
    if(!snapshot)throw Error('请先读取当前配置。');
    const configuration={schemaVersion:1,channels:[{id:channelId,protocol:'iec104'}],points:[],destinations:[],mappings:[]};
    const result=await local.parsePoints({configuration,channelId,file,preview},signal);
    return checkedPreviewPage(result.check,{channelId,file,preview});
  }
  async function checkPointFile({channelId,file}) {
    if(!snapshot)throw Error('请先读取当前配置。');
    const configuration={schemaVersion:1,channels:[{id:channelId,protocol:'iec104'}],points:[],destinations:[],mappings:[]};
    try {
      const result=await local.parsePoints({configuration,channelId,file});const points=result.configuration?.points;
      if(!validPointFileCheck(result.check,{channelId,file})||!result.check.valid)throw Error('点表检查结果无法核验，请重新选择文件。');
      if(!Array.isArray(points)||!points.length||points.some(point=>point.channelId!==channelId))throw Error('点表解析结果无法核验。');
      return result.check;
    } catch(error) {
      if(error instanceof LocalForwardError && error.status===422 && error.check){
        if(!validPointFileCheck(error.check,{channelId,file})||error.check.valid)throw Error('点表检查结果无法核验，请重新选择文件。');
        return error.check;
      }
      throw error;
    }
  }
  async function saveDraft(setup) {
    if(!snapshot)throw Error('请先读取当前配置。');
    if(!setup||!Array.isArray(setup.sources))throw Error('采集通道配置无效。');
    const full=await local.read();
    if(full.generation!==snapshot.generation||full.sha256!==snapshot.sha256)
      throw new LocalForwardError('配置已变化，请刷新后重新编辑。',{status:409,code:'GENERATION_CONFLICT'});
    const original=resumedCandidate||full.configuration,previous=new Map(original.channels.map(channel=>[channel.id,channel]));
    const ids=new Set(),channels=[];
    for(const source of setup.sources){
      if(!source.channelId||ids.has(source.channelId))throw Error('采集通道标识无效或重复。');
      ids.add(source.channelId);const old=previous.get(source.channelId)||{};
      const row={...old,id:source.channelId,name:source.name,enabled:old.enabled??true,protocol:source.protocolId,address:source.remoteAddress,port:source.port,commonAddress:source.commonAddress,timeZone:source.stationTimeZone||'UTC'};
      if(source.protocolId==='iec61850'){
        const resource=setup.sclOriginals?.[source.mms?.sha256];
        if(!resource)throw Error('请选择 SCL 模型。');
        row.mms=source.mms;row.scl=resource;
        delete row.commonAddress;delete row.pointTable;delete row.automaticGeneralInterrogation;
      }
      channels.push(row);
    }
    const points=original.points.filter(point=>ids.has(point.channelId)),retained=new Set(points.map(point=>point.id));
    if(original.mappings.some(mapping=>!retained.has(mapping.pointId)))throw Error('操作会移除有关联转发映射的点位，请先处理映射。');
    let candidate={...original,channels,points};
    const channelRows=new Map(channels.map(row=>[row.id,row]));
    const mmsPoints=new Map();
    for(const source of setup.sources){
      if(source.protocolId==='iec61850'){
        const row=channelRows.get(source.channelId),old=previous.get(source.channelId);
        if(JSON.stringify(old?.mms)===JSON.stringify(row.mms)&&old?.scl?.sha256===row.scl.sha256)continue;
        const result=(await local.mmsModel({resource:row.scl,channelId:row.id,mms:row.mms})).catalog?.points;
        if(!Array.isArray(result)||!result.length||result.some(p=>p.channelId!==row.id||!p.id||!p.mmsReference))throw Error('MMS 测点无法核验。');
        mmsPoints.set(row.id,result);
        continue;
      }
      if(!Array.isArray(source.files)||source.files.length!==1)throw Error('每个采集通道须选择一个点表。');
      const file=source.files[0];
      if(file.localNormalized){
        if(file.sheetName||file.headerRow!==1||file.autoRecognize===false||file.ioaStart!==undefined||file.dataEndRow!==undefined||Object.keys(file.mapping||{}).length||Object.keys(file.defaults||{}).length)throw Error('原始点表未保存，修改导入设置请重新选择点表。');
      }else{
        const id=source.channelId,channel=channelRows.get(id),old=previous.get(id),resolutions=setup.resolutions||{};
        if(old?.pointTable&&same(file,old.pointTable.file)&&same(resolutions,old.pointTable.resolutions)
          &&baselineChannelFields.every(key=>same(channel[key],old[key])))continue;
        // The planner only merges one channel. Include its references, not the
        // other channels' data; the final draft still passes full validation.
        const points=candidate.points.filter(point=>point.channelId===id);
        const pointIds=new Set(points.map(point=>point.id));
        const mappings=candidate.mappings.filter(mapping=>pointIds.has(mapping.pointId));
        const destinationIds=new Set(mappings.map(mapping=>mapping.destinationId));
        const scoped={schemaVersion:1,channels:[channel],points,mappings,
          destinations:candidate.destinations.filter(destination=>destinationIds.has(destination.id))};
        const parsed=(await local.parsePoints({configuration:scoped,channelId:id,file,reimport:true,resolutions})).configuration;
        const returnedIds=new Set(Array.isArray(parsed?.points)?parsed.points.map(point=>point?.id):[]);
        if(!Array.isArray(parsed?.channels)||parsed.channels.length!==1||parsed.channels[0]?.id!==id||!Array.isArray(parsed.points)
          ||returnedIds.size!==parsed.points.length||parsed.points.some(point=>point?.channelId!==id||!point.id)
          ||mappings.some(mapping=>!returnedIds.has(mapping.pointId)))throw Error('重新导入结果无法核验。');
        candidate={...candidate,channels:candidate.channels.map(row=>row.id===id?parsed.channels[0]:row),
          points:[...candidate.points.filter(point=>point.channelId!==id),...parsed.points]};
      }
    }
    if(mmsPoints.size){
      const oldPoints=new Map(candidate.points.map(point=>[point.id,point]));
      const replacements=[...mmsPoints.values()].flat();
      const replacementById=new Map(replacements.map(point=>[point.id,point]));
      if(candidate.mappings.some(mapping=>{
        const old=oldPoints.get(mapping.pointId),next=replacementById.get(mapping.pointId);
        return mmsPoints.has(old?.channelId)&&(!next||next.type!==old.type||next.mmsType!==old.mmsType);
      }))throw Error('所选模型会移除或改变已有转发映射的测点，请先处理映射。');
      candidate={...candidate,points:[...candidate.points.filter(p=>!mmsPoints.has(p.channelId)),...replacements]};
    }
    if(reviewApply)await reviewLocalPublication(full.configuration,candidate);
    if(!isCurrent())throw new DOMException('已离开编辑页。','AbortError');
    const saved=await local.saveDraft(candidate,snapshot.generation,{replacesDraft:resumedDraft});resumedDraft=null;resumedCandidate=null;return saved;
  }
  // Compatibility callers still get one action, through the same draft model.
  const workflow=createConfigurationWorkflow({saveDraft,publishDraft:local.publishDraft,isCurrent});
  const saveAndApply=async setup=>(await workflow.run(setup)).publication;
  return {read,uploadScl,sclCatalog,checkPointFile,previewPointFile,saveDraft,publishDraft:local.publishDraft,saveAndApply,status:local.status,retry:local.retry,recoverPending:async()=>{const records=await local.recoverPending();return records.filter(record=>!resumedDraft||record.draftId!==resumedDraft.draftId);},discardDraft:local.discardDraft,
    async resumeDraft(draft){const current=await local.read();if(current.generation!==draft.baseGeneration||current.generation!==snapshot?.generation)throw Error('原草稿基础配置已变化，请先核对当前配置。');const result=await local.readDraft(draft.draftId);if(result.draft?.sha256!==draft.sha256||result.draft?.baseGeneration!==draft.baseGeneration)throw Error('原草稿已变化。');const setup=emptySetup('local-project','forward');setup.sources=localChannelsForEngineering(result.configuration);setup.sclOriginals=originals(result.configuration);setup.resolutions=Object.assign({},...result.configuration.channels.map(c=>c.pointTable?.resolutions||{}));resumedDraft=draft;resumedCandidate=result.configuration;return setup;}};
}
