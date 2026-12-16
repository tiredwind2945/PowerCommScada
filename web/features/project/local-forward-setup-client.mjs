import {createConfigurationWorkflow} from './configuration-lifecycle.mjs';
import {validPointFileCheck} from './point-file-check.mjs';
import {createLocalForwardClient,LocalForwardError} from './local-forward-client.mjs';
import {localChannelsForEngineering} from './local-forward-projection.mjs';
import {emptySetup} from './setup-client.mjs';
import {reviewLocalPublication} from './local-publication-review.mjs';

// Bridges the existing acquisition editor to the local configuration contract.
// Server drafts retain source baselines and the common planner owns merging.
export function createLocalForwardSetupClient({csrfToken,fetchImpl,isCurrent=()=>true,onRecovery=()=>{},reviewApply=false}={}) {
  const local=createLocalForwardClient({csrfToken,fetchImpl,isCurrent,onRecovery});
  let snapshot=null,resumedCandidate=null,resumedDraft=null;
  async function read() {
    const result=await local.directory(undefined,{includeSourceFiles:true});
    const counts=result.configuration.pointCounts;if(!counts||typeof counts!=='object'||Array.isArray(counts)||Object.values(counts).some(count=>!Number.isSafeInteger(count)||count<0))throw Error('采集通道点数无法核验，请刷新。');
    snapshot=result;resumedCandidate=null;resumedDraft=null;
    const setup=emptySetup('local-project','forward');setup.sources=localChannelsForEngineering(result.configuration);setup.resolutions=Object.assign({},...result.configuration.channels.map(channel=>channel.sourceResolutions||{}));
    return {schemaVersion:'1',projectId:'local-project',projectName:'采集转发',revisionId:'local-config',
      revisionRowVersion:result.generation,setupRowVersion:result.generation,setup,nodeIds:[],generationInputCurrent:false};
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
      channels.push({...old,id:source.channelId,name:source.name,enabled:old.enabled??true,protocol:source.protocolId,address:source.remoteAddress,port:source.port,commonAddress:source.commonAddress,timeZone:source.stationTimeZone||'UTC'});
    }
    const points=original.points.filter(point=>ids.has(point.channelId)),retained=new Set(points.map(point=>point.id));
    if(original.mappings.some(mapping=>!retained.has(mapping.pointId)))throw Error('操作会移除有关联转发映射的点位，请先处理映射。');
    let candidate={...original,channels,points};
    for(const source of setup.sources){
      if(!Array.isArray(source.files)||source.files.length!==1)throw Error('每个采集通道须选择一个点表。');
      const file=source.files[0];
      if(file.localNormalized){
        if(file.sheetName||file.headerRow!==1||file.autoRecognize===false||file.ioaStart!==undefined||file.dataEndRow!==undefined||Object.keys(file.mapping||{}).length||Object.keys(file.defaults||{}).length)throw Error('原始点表未保存，修改导入设置请重新选择点表。');
      }else{
        const parsed=await local.parsePoints({configuration:candidate,channelId:source.channelId,file,reimport:true,resolutions:setup.resolutions||{}});
        if(!parsed.configuration||!Array.isArray(parsed.configuration.points))throw Error('重新导入结果无法核验。');
        candidate=parsed.configuration;
      }
    }
    if(reviewApply)await reviewLocalPublication(full.configuration,candidate);
    if(!isCurrent())throw new DOMException('已离开编辑页。','AbortError');
    const saved=await local.saveDraft(candidate,snapshot.generation,{replacesDraft:resumedDraft});resumedDraft=null;resumedCandidate=null;return saved;
  }
  // Compatibility callers still get one action, through the same draft model.
  const workflow=createConfigurationWorkflow({saveDraft,publishDraft:local.publishDraft,isCurrent});
  const saveAndApply=async setup=>(await workflow.run(setup)).publication;
  return {read,checkPointFile,saveDraft,publishDraft:local.publishDraft,saveAndApply,status:local.status,retry:local.retry,recoverPending:async()=>{const records=await local.recoverPending();return records.filter(record=>!resumedDraft||record.draftId!==resumedDraft.draftId);},discardDraft:local.discardDraft,
    async resumeDraft(draft){const current=await local.read();if(current.generation!==draft.baseGeneration||current.generation!==snapshot?.generation)throw Error('原草稿基础配置已变化，请先核对当前配置。');const result=await local.readDraft(draft.draftId);if(result.draft?.sha256!==draft.sha256||result.draft?.baseGeneration!==draft.baseGeneration)throw Error('原草稿已变化。');const setup=emptySetup('local-project','forward');setup.sources=localChannelsForEngineering(result.configuration);setup.resolutions=Object.assign({},...result.configuration.channels.map(c=>c.pointTable?.resolutions||{}));resumedDraft=draft;resumedCandidate=result.configuration;return setup;}};
}
