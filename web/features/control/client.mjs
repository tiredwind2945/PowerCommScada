import {createScadaRequester,ScadaApiError} from '../../src/common/scada-http.mjs';
import {validId,validVersion,exactKeys,validateTargetSet,validateCommand,validParameter,validActions,sceneCommandId} from './model.mjs';
import {validPoint} from '../data/model.mjs';
const fail=message=>{throw new ScadaApiError(502,message);};
export function createControlClient(context,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher);
  const query=values=>new URLSearchParams({projectId:context.projectId,...values}).toString();
  const write=(body,signal)=>({method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify(body)});
  function targets(body,revisionId=context.revisionId){
    if(!exactKeys(body,['schemaVersion','targetSet'],['enabled','simulationOnly','runtime']) || ![1,2].includes(body.schemaVersion) || body.schemaVersion===2 && (typeof body.enabled!=='boolean'||typeof body.simulationOnly!=='boolean') || Object.hasOwn(body,'enabled') && typeof body.enabled!=='boolean' || Object.hasOwn(body,'simulationOnly') && (typeof body.simulationOnly!=='boolean' || body.schemaVersion===1 && body.simulationOnly!==true) || Object.hasOwn(body,'runtime') && (!Array.isArray(body.runtime) || body.runtime.length!==0) || !validateTargetSet(body.targetSet,context.projectId,revisionId))fail('控制目标返回的工程、版本或内容不匹配。');
    return body.targetSet;
  }
  function command(body,commandId){
    if(!exactKeys(body,['schemaVersion','command']) || body.schemaVersion!==1 || !validateCommand(body.command,context.projectId,commandId))fail('命令返回的范围、身份或状态不匹配，请查询原命令。');
    return body.command;
  }
  return {
    async draft(signal){return targets(await request(`/api/v1/control/targets?${query({revisionId:context.revisionId})}`,{signal}));},
    async save(targetSet,expectedRowVersion,expectedRevisionRowVersion,operationId,signal){
      if(!validateTargetSet(targetSet,context.projectId,context.revisionId) || !validVersion(expectedRowVersion) || !validVersion(expectedRevisionRowVersion) || !validId(operationId))throw new ScadaApiError(400,'目标草稿、操作 ID 或并发版本无效。');
      const body={schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRowVersion,expectedRevisionRowVersion,operationId,targetSet};
      return targets(await request('/api/v1/control/targets',{...write(body,signal),method:'PUT'}));
    },
    async savedOperation(operationId,signal){
      if(!validId(operationId))throw new ScadaApiError(400,'保存操作 ID 无效。');
      return targets(await request(`/api/v1/control/target-operations?${query({operationId})}`,{signal}));
    },
    async published(signal){
      const body=await request(`/api/v1/control/published-targets?${query({})}`,{signal});
      if(!exactKeys(body,['schemaVersion','enabled','simulationOnly','targetSet','runtime']) || ![1,2].includes(body.schemaVersion) || typeof body.enabled!=='boolean' || typeof body.simulationOnly!=='boolean' || body.schemaVersion===1 && body.simulationOnly!==true || !validateTargetSet(body.targetSet,context.projectId) || !Array.isArray(body.runtime) || body.runtime.length!==body.targetSet.targets.length)fail('控制能力或已发布目标返回不匹配。');
      const remaining=new Set(body.targetSet.targets.map(target=>target.targetId));
      if(body.runtime.some(item=>!exactKeys(item,['targetId','current','configRevision','sourceGeneration','executionGeneration','reasonCode','availableActions']) || !remaining.delete(item.targetId) || typeof item.current!=='boolean' || !(item.configRevision==='' || validId(item.configRevision)) || !(item.sourceGeneration==='' && !item.current || validVersion(item.sourceGeneration) && (!item.current || item.sourceGeneration!=='0')) || !validVersion(item.executionGeneration) || typeof item.reasonCode!=='string' || item.reasonCode.length>128 || !validActions(item.availableActions)))fail('控制目标运行观测范围或代次无效。');
      return body;
    },
    async commands(commandId='',signal){
      if(commandId && !validId(commandId))throw new ScadaApiError(400,'命令 ID 无效。');
      const body=await request(`/api/v1/control/commands?${query(commandId?{commandId}:{})}`,{signal});
      if(!exactKeys(body,['schemaVersion','commands']) || body.schemaVersion!==1 || !Array.isArray(body.commands) || body.commands.length>100 || commandId && body.commands.length!==1 || body.commands.some(item=>!validateCommand(item,context.projectId,commandId)) || new Set(body.commands.map(item=>item.commandId)).size!==body.commands.length)fail('命令查询返回的范围或状态不匹配。');
      return body.commands;
    },
    async create(input,signal){
      const fields=['schemaVersion','projectId','commandId','idempotencyKey','targetId','parameter','configRevision','sourceGeneration','deadline'];
      if(!exactKeys(input,fields) || input.schemaVersion!==1 || input.projectId!==context.projectId || ['commandId','idempotencyKey','targetId','configRevision'].some(key=>!validId(input[key])) || !validVersion(input.sourceGeneration) || input.sourceGeneration==='0' || !validParameter(input.parameter) || typeof input.deadline!=='string')throw new ScadaApiError(400,'命令范围、来源代次或参数无效。');
      return command(await request('/api/v1/control/commands',write(input,signal)),input.commandId);
    },
    async sceneStep(input,signal){
      const id=sceneCommandId(input.sceneId,input.runId,input.stepIndex);
      if(!id||input.projectId!==context.projectId||input.schemaVersion!==1||!validId(input.configRevision))throw new ScadaApiError(400,'场景范围或步骤无效。');
      return command(await request('/api/v1/control/scene-step',write(input,signal)),id);
    },
    async action(action,commandId,expectedRowVersion,signal){
      if(!['approve','cancel'].includes(action) || !validId(commandId) || !validVersion(expectedRowVersion) || expectedRowVersion==='0')throw new ScadaApiError(400,'命令动作或并发版本无效。');
      return command(await request(`/api/v1/control/${action}`,write({schemaVersion:1,projectId:context.projectId,commandId,expectedRowVersion},signal)),commandId);
    },
    async latest(target,signal){
      const body=await request(`/api/v1/realtime/points/latest?${query({nodeId:target.nodeId,pointId:target.pointId})}`,{signal});
      if(body?.schemaVersion!==1 || body.projectId!==context.projectId || body.nodeId!==target.nodeId || !validId(body.configRevision) || !['current','stale'].includes(body.availability) || !validPoint(body.point,target.pointId))fail('实时展示返回的目标、值或质量不匹配。');
      return body;
    }
  };
}
