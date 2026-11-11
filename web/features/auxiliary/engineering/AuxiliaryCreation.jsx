import React,{useEffect,useMemo,useRef,useState} from 'react';
import {auxiliaryQuickSetupUnsupported} from './new-project-model.mjs';
import {NewProjectWizard} from './NewProjectWizard.jsx';
import {createSetupClient,readSetupFile} from './../../project/setup-client.mjs';
import {convertDwgFile} from '../../screens/cad-conversion-client.mjs';
import {draftFromAuxiliarySetup,prepareAuxiliaryInput} from './auxiliary-creation.mjs';

export function AuxiliaryCreation({context,initialState,onPreview,onBack}){
 const callbacks=useRef(context),alive=useRef(true),snapshot=useRef(initialState),revision=useRef(initialState?.revisionId||context.revisionId||''),working=useRef(false),uncertain=useRef(null),cache=useRef(new WeakMap());
 const seed=useRef(initialState?.setup?.auxiliaryDraft?.identitySeed||'seed-'+crypto.randomUUID());
 const [info,setInfo]=useState(initialState);callbacks.current=context;
 useEffect(()=>()=>{alive.current=false;},[]);
 const client=useMemo(()=>createSetupClient({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>alive.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId}),[context.project.projectId,context.csrfToken,context.epoch]);
 const service=useMemo(()=>{
  const readFile=async(file,drawing,fileId)=>{let entries=cache.current.get(file);if(!entries){entries=new Map();cache.current.set(file,entries);}if(!entries.has(fileId)){const read=readSetupFile(file,drawing,{fileId,convertDwg:source=>convertDwgFile({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>alive.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId},source),uploadPdf:fields=>{const saved=snapshot.current?.setup?.drawings.find(f=>f.fileId===fileId);return saved?.sha256===fields.sha256?{}:client.uploadPdf(fields);}}).catch(error=>{entries.delete(fileId);throw error;});entries.set(fileId,read);}return entries.get(fileId);};
  async function perform(action,draft,rawFiles){
   if(uncertain.current)throw Error('上次提交结果仍待核验，请先重新读取。');
   if(working.current||callbacks.current.locked)throw Error('当前工程正在处理其他操作，请稍后重试。');working.current=true;
   try{
    let state=snapshot.current;
    if(revision.current&&!state)state=await client.read(revision.current);
    if(state?.setup&&!state.setup.auxiliaryDraft&&(state.setup.sources.length||state.setup.drawings.length||state.generationCurrent))throw Error('当前草稿已使用其他组态流程，请从工程资料继续处理，不能覆盖原配置。');
    // Read and hash before the first write. Invalid local files do not initialize
    // an otherwise empty authorized project.
    let input=await prepareAuxiliaryInput({projectId:context.project.projectId,draft,rawFiles,summary:state?.setup,identitySeed:seed.current,nodeIds:state?.nodeIds||[],readFile});
    if(!revision.current||!state?.setup){
     revision.current||='draft-'+crypto.randomUUID();
     await client.initialize({revisionId:revision.current,expectedProjectRowVersion:context.project.rowVersion,name:draft.name.trim(),scheme:'auxiliary'});
     state=await client.read(revision.current);
     input=await prepareAuxiliaryInput({projectId:context.project.projectId,draft,rawFiles,summary:state.setup,identitySeed:seed.current,nodeIds:state.nodeIds,readFile});
    }else if(state.projectName!==draft.name.trim())throw Error('工程已初始化，请在工程属性中修改名称，或保留当前已保存名称。');
    await client.save({revisionId:revision.current,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion,setup:input});
    state=await client.read(revision.current);snapshot.current=state;setInfo(state);
    const fields={revisionId:revision.current,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion};
    let plan,generated=false;
    if(action==='generate'){
     plan=await client.plan(fields);
     if(plan.ready){
      await client.generate({...fields,planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
      state=await client.read(revision.current);
      if(!state.generationInputCurrent)throw Error('生成结果未能按当前输入核验，请重新读取工程。');
      snapshot.current=state;setInfo(state);generated=true;
     }
    }
    callbacks.current.onCommitted?.({revisionId:state.revisionId,projectName:state.projectName,revisionRowVersion:state.revisionRowVersion,generated});
    return {state,plan,generated,message:generated?'辅控结构草稿已保存到服务器。点表原件、PDF原件、设备目录及参考平面已保留；请继续核对采集地址和类型，尚未发布。':plan?'资料已保存，生成前仍有检查项需要处理。':'工程资料已保存到服务器，尚未生成或发布。'};
   }catch(error){if(error.operationId)uncertain.current=error;if(error.status===401)callbacks.current.onSessionExpired?.();throw error;}
   finally{working.current=false;}
  }
  return {checkFile:async(channelId,meta,raw)=>{const parsed=await readFile(raw,false,meta.id);try{return await client.checkPointFile({channelId,file:{...parsed,sheetName:meta.sheetName||'',headerRow:meta.headerRow||1,autoRecognize:meta.autoRecognize??true,mapping:{...(meta.mapping||{})}}});}catch(error){if(error.status===401)callbacks.current.onSessionExpired?.();throw error;}},reconcile:async()=>{const pending=uncertain.current;if(!pending)return {message:'当前没有待核验提交。'};try{await client.operation(pending.operationId);}catch(error){if(error.status!==404)throw error;}const state=await client.read(revision.current);snapshot.current=state;setInfo(state);uncertain.current=null;cache.current=new WeakMap();return {state,message:'已重新读取工程与操作记录，可继续保存当前资料。'};},save:(draft,files)=>perform('save',draft,files),generate:(draft,files)=>perform('generate',draft,files),preview:state=>onPreview(state)};
 },[client,context.project.projectId,context.project.rowVersion,onPreview]);
 if(auxiliaryQuickSetupUnsupported(initialState?.setup))return <section className="np-wizard"><h1>辅控工程快捷设置</h1><p role="alert">当前草稿包含非 IEC104 采集或转发配置，快捷设置无法修改。原配置已保留，请返回工程配置继续处理。</p><button type="button" className="eg-button eg-button-secondary" onClick={onBack}>返回工程配置</button></section>;
 return <NewProjectWizard service={service} initialDraft={draftFromAuxiliarySetup(initialState?.setup,initialState?.projectName||(context.project.name==='默认工程'?'':context.project.name))} nodeIds={info?.nodeIds} onPendingChange={context.onPendingChange} onBack={onBack}/>;
}
