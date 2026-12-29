import {createControlClient} from '../../control/client.mjs';
import {controlIntentTargets,lightingBatchScenes} from '../../control/intent.mjs';
import {canRequestControl,sceneCommandId,uncertainError,validId} from '../../control/model.mjs';
import {commandStatusLabel,reasonLabels,resultLabel} from '../../control/presentation.mjs';
import {clearPendingCommand,persistPendingCommand,readPendingCommand} from '../../control/pending.mjs';
import {createSceneRun,runScene,sceneExecutable,sceneRunStorageKey,waitForScenePoll} from '../../control/scene-run.mjs';
import {createControlRequest} from '../../control/submission.mjs';
import {subscribeAuthorityInvalidation} from '../../../shared/lifecycle/authority-events.mjs';

const inProgress=command=>['ready','dispatching','sent'].includes(command.status);
const scopeKey=context=>JSON.stringify([context?.projectId,context?.revisionId,context?.actorUserId,context?.csrfToken,context?.refreshVersion]);

export function createHomeControls({getContext,isOnHome,showStatus,document}){
 let active=null;
 const invalidate=subscribeAuthorityInvalidation(()=>active?.abort());
 const visibility=()=>{if(document.hidden)active?.abort();};
 document.addEventListener('visibilitychange',visibility);

 async function run(stationId,label,operation){
  const scope=getContext();
  if(active||!scope?.visible||scope.preview||document.hidden||!isOnHome(stationId))return;
  if(!validId(scope.actorUserId)||!scope.csrfToken){showStatus({message:'当前会话没有设备控制授权。'});return;}
  const controller=new AbortController(),{signal}=controller,client=createControlClient(scope);
  const current=()=>{
   const latest=getContext();
   return !signal.aborted&&!document.hidden&&isOnHome(stationId)&&latest?.visible&&!latest.preview&&scopeKey(latest)===scopeKey(scope);
  };
  const report=(message,{busy=true,commandId=''}={})=>{
   if(current())showStatus({message:label?`${label} · ${message}`:message,busy,commandId});
  };
  active=controller;
  try{
   report('正在读取控制请求…');
   await operation({scope,client,signal,current,report});
  }catch(error){
   if(current()){
    const pending=readPendingCommand(scope);
    report(pending?'原命令受理结果待核查。':error.message||'操作未完成，请查看控制记录。',{busy:false,commandId:pending?.commandId});
    if(error.status===401)scope.onSessionExpired?.();
   }
  }finally{
   if(active===controller){
    active=null;
    if(!current())showStatus({});
   }
  }
 }

 async function published({scope,client,signal,report},equipmentId){
  const pending=readPendingCommand(scope);
  if(pending){report('上一条命令受理结果待核查。',{busy:false,commandId:pending.commandId});return null;}
  const page=await client.published(signal,equipmentId,!equipmentId);
  if(page.targetSet.revisionId!==scope.revisionId)throw new Error('控制目录与当前画面修订不一致，请刷新工程。');
  return page;
 }

 async function submit(scope,id,send){
  if(!persistPendingCommand(scope,id))throw new Error('无法保存原命令 ID，或仍有待核查命令。');
  try{
   const command=await send();
   clearPendingCommand(scope,id);
   return command;
  }catch(error){
   if(!uncertainError(error))clearPendingCommand(scope,id);
   throw error;
  }
 }

 function device(intent){
  return run(intent.stationId,intent.label,async operation=>{
   const {scope,client,signal,current,report}=operation;
   const page=await published(operation,intent.equipmentId);
   if(!page||!current())return;
   const targets=controlIntentTargets(page.targetSet.targets,intent,scope);
   if(targets.length!==1)throw new Error(targets.length?'有多个匹配的已发布目标，请在设备详情中选择。':'此动作尚无获授权的已发布目标。');
   const target=targets[0],runtime=page.runtime.find(item=>item.targetId===target.targetId);
   if(target.parameterType!=='none'||!canRequestControl(page,target,runtime))throw new Error(reasonLabels[runtime?.reasonCode]||'当前控制条件不满足。');
   const request=createControlRequest(scope.projectId,page,target,runtime,{type:'none',value:''});
   report('正在提交命令…');
   let command=await submit(scope,request.commandId,()=>client.create(request,signal));
   try{
    while(current()&&inProgress(command)&&Date.now()<Date.parse(request.deadline)+30000){
     report(commandStatusLabel(command));
     await waitForScenePoll(signal);
     if(!current())return;
     [command]=await client.commands(request.commandId,signal);
    }
    const status=command.status==='protocol_completed'?commandStatusLabel(command):resultLabel(command);
    report(status,{busy:false,commandId:inProgress(command)||command.status==='result_unknown'?command.commandId:''});
   }catch(error){
    report('命令已受理，当前回执暂不可用。',{busy:false,commandId:request.commandId});
    if(current()&&error.status===401)scope.onSessionExpired?.();
   }
  });
 }

 function lightingBatch({stationId,label,sceneId,equipmentIds,action,revisionId}){
  return run(stationId,label,async operation=>{
   const {scope,client,signal,current,report}=operation;
   if(revisionId!==scope.revisionId)throw new Error('运行修订已变化，请重新选择照明操作。');
   const page=await published(operation);
   if(!page||!current())return;
   const choices=lightingBatchScenes(page,equipmentIds,action),scene=choices[0];
   if(choices.length!==1||scene.sceneId!==sceneId||!sceneExecutable(page,scene))throw new Error('匹配的照明场景已变化或当前不可执行。');
   const key=sceneRunStorageKey(scope);
   if(sessionStorage.getItem(key))throw new Error('仍有暂停的场景，请从照明场景入口核查原运行。');
   const result=await runScene({initial:{...createSceneRun(scene.sceneId,revisionId),projectId:scope.projectId},scene,targets:page.targetSet.targets,signal,isCurrent:current,
    client:{...client,sceneStep:(input,signal)=>submit(scope,sceneCommandId(input.sceneId,input.runId,input.stepIndex),()=>client.sceneStep(input,signal))},
    persist:value=>{sessionStorage.setItem(key,JSON.stringify(value));return true;},
    onCommand:command=>report(commandStatusLabel(command)),
   });
   if(result.kind==='completed'){
    sessionStorage.removeItem(key);
    const simulation=scene.steps.every(step=>page.targetSet.targets.find(target=>target.targetId===step.targetId)?.executionMode==='simulation');
    report(simulation?'照明场景模拟执行完成。':'照明场景协议回执及独立反馈已匹配。',{busy:false});
   }else{
    const step=result.run.stepIndex+1;
    report(`第 ${step} 步${result.command?` · ${commandStatusLabel(result.command)}`:''}。场景已暂停，请核查原运行。`,{busy:false,commandId:result.command?.status==='result_unknown'?result.command.commandId:''});
   }
  });
 }

 function lookup(stationId,commandId){
  return run(stationId,'',async ({scope,client,signal,report})=>{
   try{
    const [command]=await client.commands(commandId,signal);
    clearPendingCommand(scope,commandId);
    report(commandStatusLabel(command),{busy:false,commandId:inProgress(command)||command.status==='result_unknown'?commandId:''});
   }catch(error){
    report(error.status===404?'暂未查到原命令的受理记录。':error.message||'原命令暂不可查。',{busy:false,commandId});
    if(!signal.aborted&&error.status===401)scope.onSessionExpired?.();
   }
  });
 }

 return {device,lightingBatch,lookup,destroy(){active?.abort();active=null;invalidate();document.removeEventListener('visibilitychange',visibility);}};
}
