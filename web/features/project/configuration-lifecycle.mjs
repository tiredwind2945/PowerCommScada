// Shared configuration lifecycle orchestration. Adapters own transport,
// authorization and storage; the workflow never retries a write.
export class ConfigurationPublicationError extends Error {
  constructor(message, {code='PUBLICATION_UNKNOWN', draftId='', saved=false, unknown=true}={}) {
    super(message); this.name='ConfigurationPublicationError';
    Object.assign(this,{code,draftId,saved,unknown});
  }
}
// Both storage adapters use this command boundary. Preparation may produce a
// newer draft version (engineering generation), but publication always receives
// the exact prepared reference. Recovery belongs to the adapter and is read-only.
export function createConfigurationWorkflow({saveDraft,prepareDraft=async draft=>({ready:true,draft}),publishDraft,isCurrent=()=>true}) {
  let pending=false;
  const current=()=>{if(!isCurrent())throw new ConfigurationPublicationError('会话或页面已经切换。',{code:'CONTEXT_CHANGED',unknown:false});};
  return {
    async run(input,{publish=true}={}) {
      current();
      if(pending)throw new ConfigurationPublicationError('配置操作正在处理中。',{code:'CONFIGURATION_BUSY',unknown:false});
      pending=true;
      try {
        const saved=await saveDraft(input);current();
        const prepared=await prepareDraft(saved,{publish});current();
        if(!prepared||typeof prepared.ready!=='boolean'||prepared.ready&&(!prepared.draft||typeof prepared.draft!=='object'))throw new ConfigurationPublicationError('草稿准备结果无法核验。',{code:'INVALID_DRAFT_PREPARATION'});
        if(!prepared.ready||!publish)return {saved,prepared,publication:null};
        const publication=await publishDraft(prepared.draft);current();
        return {saved,prepared,publication};
      } finally {pending=false;}
    },
  };
}
export function createConfigurationLifecycle({saveDraft,readDraft,publishDraft,readRuntime,
  isCurrent=()=>true,onRecovery=()=>{},makeId=()=>crypto.randomUUID(),recoveryDelays=[1000,2000,5000]}) {
  const current=()=>{if(!isCurrent())throw new ConfigurationPublicationError('会话或页面已经切换。',{code:'CONTEXT_CHANGED',unknown:false});};
  const temporary=error=>!Number.isInteger(error.status)||error.status===0||error.status===408||error.status>=500;
  function verify(draft,id,base) {
    if(!draft || draft.draftId!==id || draft.baseGeneration!==base || !/^[a-f0-9]{64}$/.test(draft.sha256)
      || !['draft','publishing','published','failed'].includes(draft.state)
      || (draft.state==='published' ? !/^(0|[1-9][0-9]*)$/.test(draft.publishedGeneration)
        || ![BigInt(base),BigInt(base)+1n].includes(BigInt(draft.publishedGeneration)) : draft.publishedGeneration!==null))
      throw new ConfigurationPublicationError('草稿回执无法核验。',{code:'INVALID_DRAFT_RECEIPT',draftId:id});
    return draft;
  }
  async function recover(id,base,untilPublished) {
    onRecovery();
    for(let attempt=0;attempt<=recoveryDelays.length;attempt++) {
      current(); if(attempt)await new Promise(resolve=>setTimeout(resolve,recoveryDelays[attempt-1])); current();
      try {
        const result=await readDraft(id); current(); const draft=verify(result.draft,id,base);
        if(!untilPublished || ['published','failed'].includes(draft.state))return draft;
      } catch(error) {if(error.status===401||error.status===403||error.code==='CONTEXT_CHANGED')throw error;}
    }
    throw new ConfigurationPublicationError('发布结果待核验，请读取原任务状态。',{draftId:id});
  }
  async function inspectPublished(draft) {
    const status=await readRuntime(); current();
    if(status.generation!==draft.publishedGeneration || status.sha256!==draft.sha256)
      throw new ConfigurationPublicationError('配置已发布，实际运行版本待核验。',{draftId:draft.draftId,saved:true});
    return {...status,configurationSaved:true,draft,code:'RECOVERED'};
  }
  async function save(configuration,baseGeneration,{draftId}={}) {
    current();
    if(typeof baseGeneration!=='string'||!/^(0|[1-9][0-9]*)$/.test(baseGeneration)||BigInt(baseGeneration)>9223372036854775807n)
      throw new ConfigurationPublicationError('草稿基础版本无效。',{code:'INVALID_DRAFT_BASELINE',unknown:false});
    const id=draftId||makeId(); let draft;
    try {const saved=await saveDraft(id,configuration,baseGeneration);current();draft=verify(saved.draft,id,baseGeneration);}
    catch(error) {current();if(!temporary(error))throw error;draft=await recover(id,baseGeneration,false);}
    if(draft.state==='failed')throw new ConfigurationPublicationError('草稿已失败，请核对原任务。',{code:'PUBLICATION_FAILED',draftId:id,unknown:false});
    return draft;
  }
  async function publish(draft) {
    current();
    // A caller must carry the saved identity, baseline and digest into Publish.
    // Validate locally before either a read or a write can leave the browser.
    if(!draft||typeof draft.baseGeneration!=='string'||!/^(0|[1-9][0-9]*)$/.test(draft.baseGeneration)||BigInt(draft.baseGeneration)>9223372036854775807n
      ||typeof draft.draftId!=='string'||!/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(draft.draftId))
      throw new ConfigurationPublicationError('草稿身份或版本无效。',{code:'INVALID_DRAFT_RECEIPT',unknown:false});
    verify(draft,draft.draftId,draft.baseGeneration);
    const id=draft.draftId,baseGeneration=draft.baseGeneration;
    if(draft.state==='published')return inspectPublished(draft);
    if(draft.state==='failed')throw new ConfigurationPublicationError('配置发布失败，请核对原任务。',{code:'PUBLICATION_FAILED',draftId:id,unknown:false});
    if(draft.state!=='draft')throw new ConfigurationPublicationError('原发布已开始，请核验原任务。',{draftId:id});
    try {
      current(); const receipt=await publishDraft(id);current();
      const published=verify(receipt.draft,id,baseGeneration);
      if(published.sha256!==draft.sha256 || published.state!=='published' || receipt.generation!==published.publishedGeneration || receipt.sha256!==published.sha256)
        throw new ConfigurationPublicationError('发布回执无法核验。',{draftId:id});
      return receipt;
    } catch(error) {
      current(); if(!temporary(error))throw error;
      const result=await recover(id,baseGeneration,true);
      if(result.sha256!==draft.sha256)throw new ConfigurationPublicationError('原发布摘要不一致。',{draftId:id});
      if(result.state==='failed')throw new ConfigurationPublicationError('配置发布失败，当前运行配置未被本次发布替换。',{code:'PUBLICATION_FAILED',draftId:id,unknown:false});
      return inspectPublished(result);
    }
  }
  const workflow=createConfigurationWorkflow({isCurrent,
    saveDraft:({configuration,baseGeneration})=>save(configuration,baseGeneration),publishDraft:publish});
  return {
    saveDraft:save,publishDraft:publish,
    async saveAndPublish(configuration,baseGeneration) {
      return (await workflow.run({configuration,baseGeneration})).publication;
    },
  };
}
