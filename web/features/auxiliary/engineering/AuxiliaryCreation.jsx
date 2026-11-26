import React,{useEffect,useMemo,useRef,useState} from 'react';
import {auxiliaryQuickSetupUnsupported} from './new-project-model.mjs';
import {NewProjectWizard} from './NewProjectWizard.jsx';
import {createSetupClient,readSetupFile} from './../../project/setup-client.mjs';
import {createConfigurationWorkflow} from '../../project/configuration-lifecycle.mjs';
import {createEngineeringSetupCommands} from '../../project/engineering-setup-commands.mjs';
import {convertDwgFile} from '../../screens/cad-conversion-client.mjs';
import {draftFromAuxiliarySetup,prepareAuxiliaryInput} from './auxiliary-creation.mjs';

export function AuxiliaryCreation({context,initialState,onPreview,onBack}){
 const callbacks=useRef(context),alive=useRef(true),snapshot=useRef(initialState),revision=useRef(initialState?.revisionId||context.revisionId||''),working=useRef(false),cache=useRef(new WeakMap());
 const seed=useRef(initialState?.setup?.auxiliaryDraft?.identitySeed||'seed-'+crypto.randomUUID());
 const [info,setInfo]=useState(initialState);callbacks.current=context;
 useEffect(()=>{alive.current=true;return()=>{alive.current=false;};},[]);
 const isCurrent=()=>alive.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.actorUserId===context.actorUserId;
 const client=useMemo(()=>context.setupClient||createSetupClient({actorUserId:context.actorUserId,projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent}),[context.setupClient,context.project.projectId,context.csrfToken,context.epoch,context.actorUserId]);
 const readPending=()=>{try{return client.pendingOperation();}catch(error){return {error:error.message};}};
 const [pending,setPending]=useState(readPending);
 useEffect(()=>{const sync=()=>setPending(readPending());sync();window.addEventListener('storage',sync);return()=>window.removeEventListener('storage',sync);},[client]);
 const service=useMemo(()=>{
  const commands=createEngineeringSetupCommands({client,isCurrent});
  const install=state=>{revision.current=state.revisionId;snapshot.current=state;setInfo(state);};
  const committed=(state,generated)=>callbacks.current.onCommitted?.({revisionId:state.revisionId,projectName:state.projectName,revisionRowVersion:state.revisionRowVersion,generated});
  const readFile=async(file,drawing,fileId)=>{let entries=cache.current.get(file);if(!entries){entries=new Map();cache.current.set(file,entries);}if(!entries.has(fileId)){const read=readSetupFile(file,drawing,{fileId,convertDwg:source=>convertDwgFile({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>alive.current&&callbacks.current.epoch===context.epoch&&callbacks.current.project?.projectId===context.project.projectId},source),uploadPdf:fields=>{const saved=snapshot.current?.setup?.drawings.find(f=>f.fileId===fileId);return saved?.sha256===fields.sha256?{}:client.uploadPdf(fields);}}).catch(error=>{entries.delete(fileId);throw error;});entries.set(fileId,read);}return entries.get(fileId);};
  async function perform(action,draft,rawFiles){
   if(client.pendingOperation())throw Error('上次提交结果仍待核验，请先核查原操作。');
   if(working.current||callbacks.current.locked)throw Error('当前工程正在处理其他操作，请稍后重试。');working.current=true;
   try{
    const workflow=createConfigurationWorkflow({isCurrent,
     saveDraft:async()=>{
      let state=snapshot.current;
      if(revision.current&&!state)state=await client.read(revision.current);
      if(state?.setup?.scheme&&state.setup.scheme!=='auxiliary')throw Error('当前草稿不是辅控工程，不能修改组态资料。');
      // Reject invalid local files before creating an otherwise empty draft.
      const prepare=()=>prepareAuxiliaryInput({projectId:context.project.projectId,draft,rawFiles,summary:state?.setup,identitySeed:seed.current,nodeIds:state?.nodeIds||[],readFile});
      let input=await prepare();
      if(!revision.current||!state?.setup){
       revision.current||='draft-'+crypto.randomUUID();
       ({state}=await commands.initialize({revisionId:revision.current,expectedProjectRowVersion:context.project.rowVersion,name:draft.name.trim(),scheme:'auxiliary'}));
       install(state);input=await prepare();
      }else if(state.projectName!==draft.name.trim())throw Error('工程已初始化，请在工程属性中修改名称，或保留当前已保存名称。');
      const saved=await commands.save(state,input);install(saved.state);return saved.state;
     },
     prepareDraft:state=>action==='generate'?commands.prepare(state):{ready:true,draft:state,generated:false},
    });
    const {prepared}=await workflow.run(undefined,{publish:false});
    const {draft:state,plan,generated}=prepared;install(state);committed(state,generated);
    return {state,plan,generated,message:generated?'辅控结构草稿已保存到服务器。点表原件、PDF原件、设备目录及参考平面已保留；请继续核对采集地址和类型，尚未发布。':plan?'资料已保存，生成前仍有检查项需要处理。':'工程资料已保存到服务器，尚未生成或发布。'};
   }catch(error){if(isCurrent()&&error.status===401)callbacks.current.onSessionExpired?.();throw error;}
   finally{working.current=false;if(isCurrent()){setPending(readPending());callbacks.current.onRecoveryChanged?.();}}
  }
  return {
   checkFile:async(channelId,meta,raw)=>{const parsed=await readFile(raw,false,meta.id);try{return await client.checkPointFile({channelId,file:{...parsed,sheetName:meta.sheetName||'',headerRow:meta.headerRow||1,autoRecognize:meta.autoRecognize??true,mapping:{...(meta.mapping||{})}}});}catch(error){if(error.status===401)callbacks.current.onSessionExpired?.();throw error;}},
   reconcile:async()=>{
    if(working.current)throw Error('当前工程正在处理其他操作，请稍后重试。');working.current=true;
    try{
     const recovered=await commands.recover();
     if(!recovered)return {message:'当前没有待核验提交。'};
     const {state,receipt}=recovered;install(state);cache.current=new WeakMap();committed(state,receipt.action==='generate');
     return {state,draft:draftFromAuxiliarySetup(state.setup,state.projectName),message:'原操作回执和当前草稿已核验，可继续配置。'};
    }catch(error){if(isCurrent()&&error.status===401)callbacks.current.onSessionExpired?.();throw error;}
    finally{working.current=false;if(isCurrent()){setPending(readPending());callbacks.current.onRecoveryChanged?.();}}
   },
   save:(draft,files)=>perform('save',draft,files),generate:(draft,files)=>perform('generate',draft,files),preview:state=>onPreview(state),
  };
 },[client,context.project.projectId,context.project.rowVersion,onPreview]);
 if(auxiliaryQuickSetupUnsupported(initialState?.setup))return <section className="np-wizard"><h1>辅控工程快捷设置</h1><p role="alert">当前草稿包含非 IEC104 采集或转发配置，快捷设置无法修改。原配置已保留，请返回工程配置继续处理。</p><button type="button" className="eg-button eg-button-secondary" onClick={onBack}>返回工程配置</button></section>;
 return <NewProjectWizard stationInitialized={!!initialState?.setup?.stationInfo} service={service} locked={context.locked} recoveryPending={!!pending} recoveryMessage={pending?.error} initialDraft={draftFromAuxiliarySetup(initialState?.setup,initialState?.projectName||(context.project.name==='默认工程'?'':context.project.name))} nodeIds={info?.nodeIds} onPendingChange={context.onPendingChange} onBack={onBack}/>;
}
