// Shared configuration lifecycle orchestration. Adapters own transport,
// authorization and storage; the workflow never retries a write.
export class ConfigurationPublicationError extends Error {
  constructor(message, {code='PUBLICATION_UNKNOWN', draftId='', saved=false, unknown=true}={}) {
    super(message); this.name='ConfigurationPublicationError';
    Object.assign(this,{code,draftId,saved,unknown});
  }
}
export function createConfigurationLifecycle({saveDraft,readDraft,publishDraft,readRuntime,
  isCurrent=()=>true,onRecovery=()=>{},makeId=()=>crypto.randomUUID(),recoveryDelays=[1000,2000,5000]}) {
  const current=()=>{if(!isCurrent())throw new ConfigurationPublicationError('会话或页面已经切换。',{code:'CONTEXT_CHANGED',unknown:false});};
  const temporary=error=>!error.status||[502,503,504].includes(error.status);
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
  return {
    async saveAndPublish(configuration,baseGeneration) {
      current(); const id=makeId(); let draft;
      try {const saved=await saveDraft(id,configuration,baseGeneration);current();draft=verify(saved.draft,id,baseGeneration);}
      catch(error) {current();if(!temporary(error))throw error;draft=await recover(id,baseGeneration,false);}
      if(draft.state==='published')return inspectPublished(draft);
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
    },
  };
}
