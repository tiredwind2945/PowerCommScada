import {canRequestControl,sceneCommandId} from './model.mjs';

export const sceneRunStorageKey=context=>`powercomm.control.scene.${context.actorUserId}.${context.projectId}`;

export function createSceneRun(sceneId,configRevision){
 return {schemaVersion:1,sceneId,runId:globalThis.crypto.randomUUID().replaceAll('-',''),stepIndex:0,configRevision,deadline:new Date(Date.now()+120000).toISOString(),submitted:false};
}

export function sceneExecutable(page,scene){
 if(!scene?.enabled||scene.trigger||!page?.enabled)return false;
 const targets=scene.steps.map(step=>page.targetSet.targets.find(target=>target.targetId===step.targetId));
 if(targets.some(target=>!target?.equipmentId||target.operation||target.protocolControl?.selectBeforeExecute===false||!canRequestControl(page,target,page.runtime.find(state=>state.targetId===target.targetId))))return false;
 if(targets.every(target=>target.executionMode==='simulation'))return true;
 return page.schemaVersion===4&&page.capabilities?.protocolScenes===true&&scene.steps.length<=2
   &&targets.every(target=>target.executionMode==='protocol'&&target.feedback&&target.protocolControl&&target.nodeId===targets[0].nodeId);
}
export function sceneStepComplete(command,target){
 if(!command||command.archived||command.status!=='protocol_completed'||!target
   ||['targetId','nodeId','targetBindingId','configRevision','sourceGeneration'].some(key=>command.target[key]!==target[key]))return false;
 if(!target.feedback)return target.executionMode==='simulation';
 const reason=target.executionMode==='protocol'?'CONTROL_PROTOCOL_FEEDBACK_MATCHED':'CONTROL_SIMULATION_FEEDBACK_MATCHED';
 return command.reasonCode===reason&&command.feedbackEvidence?.sample?.value===target.feedback.expectedValue;
}
export const waitForScenePoll=(signal,milliseconds=1000)=>new Promise((resolve,reject)=>{
 if(signal.aborted){reject(new DOMException('已暂停','AbortError'));return;}
 const abort=()=>{clearTimeout(timer);reject(new DOMException('已暂停','AbortError'));};
 const timer=setTimeout(()=>{signal.removeEventListener('abort',abort);resolve();},milliseconds);
 signal.addEventListener('abort',abort,{once:true});
});
// Only an explicitly started, still visible run owns this loop. Resuming a
// submitted step always reads its original command; uncertain POSTs never retry.
export async function runScene({initial,scene,targets,client,signal,isCurrent,persist,onCommand=()=>{},wait=waitForScenePoll,now=Date.now}){
 let current={...initial};
 const active=()=>!signal.aborted&&isCurrent();
 while(current.stepIndex<scene.steps.length&&active()){
  if(Date.parse(current.deadline)<=now())return {kind:'expired',run:current};
  const step=scene.steps[current.stepIndex],target=targets.find(item=>item.targetId===step.targetId),id=sceneCommandId(current.sceneId,current.runId,current.stepIndex);
  let command;
  if(current.submitted)[command]=await client.commands(id,signal);
  else{
   current={...current,submitted:true};if(!persist(current))return {kind:'storage',run:current};
   command=await client.sceneStep({schemaVersion:1,projectId:initial.projectId,sceneId:current.sceneId,runId:current.runId,stepIndex:current.stepIndex,configRevision:current.configRevision,deadline:current.deadline},signal);
  }
  if(!active())return {kind:'paused',run:current};
  onCommand(command);
  while(!sceneStepComplete(command,target)){
   if(!['ready','dispatching','sent'].includes(command.status))return {kind:'paused',run:current,command};
   if(Date.parse(current.deadline)<=now())return {kind:'expired',run:current,command};
   await wait(signal);
   if(!active())return {kind:'paused',run:current,command};
   [command]=await client.commands(id,signal);
   if(!active())return {kind:'paused',run:current,command};
   onCommand(command);
  }
  if(current.stepIndex+1===scene.steps.length)return {kind:'completed',run:current};
  current={...current,stepIndex:current.stepIndex+1,submitted:false};
  if(!persist(current))return {kind:'storage',run:current};
 }
 return {kind:'paused',run:current};
}
