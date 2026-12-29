import {validCoverageReading} from '../data/coverage.mjs';
import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId,validVersion,validEngineeringUnit,exactKeys,validateTarget,validateTargetSet,validateCommand,validParameter,validActions,validControlEnvelope,sceneCommandId} from './model.mjs';
import {validateInvestigation,validateReleaseOperation,validateReleaseRequest,validateReleaseApproval} from './release-model.mjs';
import {validPoint} from '../data/model.mjs';
const fail=message=>{throw new ScadaApiError(502,message);};
export function createControlClient(context,fetcher=globalThis.fetch){
  const request=createScadaRequester(fetcher);
  const query=values=>new URLSearchParams({projectId:context.projectId,...values}).toString();
  const write=(body,signal)=>({method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify(body)});
  function targets(body,revisionId=context.revisionId){
    if(!exactKeys(body,['schemaVersion','targetSet'],['enabled','simulationOnly','runtime','capabilities']) || !validControlEnvelope(body) || body.schemaVersion!==1 && (typeof body.enabled!=='boolean'||typeof body.simulationOnly!=='boolean') || Object.hasOwn(body,'enabled') && typeof body.enabled!=='boolean' || Object.hasOwn(body,'simulationOnly') && (typeof body.simulationOnly!=='boolean' || body.schemaVersion===1 && body.simulationOnly!==true || body.schemaVersion===3 && body.simulationOnly!==false) || Object.hasOwn(body,'runtime') && (!Array.isArray(body.runtime) || body.runtime.length!==0) || !validateTargetSet(body.targetSet,context.projectId,revisionId))fail('控制目标返回的工程、版本或内容不匹配。');
    return body.targetSet;
  }
  function command(body,commandId){
    if(!exactKeys(body,['schemaVersion','command']) || body.schemaVersion!==1 || !validateCommand(body.command,context.projectId,commandId))fail('命令返回的范围、身份或状态不匹配，请查询原命令。');
    return body.command;
  }
  return {
    async targetPage({equipmentId='',afterTargetId='',expectedRowVersion='',published=false}={},signal){
      const revisionId=context.revisionId;
      if(!validId(context.projectId)||!published&&!validId(revisionId)||equipmentId&&!validId(equipmentId)
        ||afterTargetId&&(!validId(afterTargetId)||!validVersion(expectedRowVersion)||expectedRowVersion==='0'))
        throw new ScadaApiError(400,'控制关联的工程、设备或分页范围无效。');
      const params={schemaVersion:2,limit:100,...(published?{}:{revisionId}),...(equipmentId?{equipmentId}:{}),
        ...(afterTargetId?{afterTargetId,expectedRowVersion}:{})};
      const page=await request(`/api/v2/control/targets?${query(params)}`,{signal});
      if(page?.schemaVersion!==2||page.projectId!==context.projectId||!validId(page.revisionId)
        ||revisionId&&page.revisionId!==revisionId||!validVersion(page.rowVersion)||!validVersion(page.revisionRowVersion)
        ||afterTargetId&&page.rowVersion!==expectedRowVersion||!Array.isArray(page.targets)||page.targets.length>100
        ||page.targets.some((t,i)=>validateTarget(t).length||t.configRevision!==page.revisionId
          ||equipmentId&&t.equipmentId!==equipmentId||t.targetId<=(i?page.targets[i-1].targetId:afterTargetId))
        ||page.nextAfter!==''&&(!validId(page.nextAfter)||page.nextAfter!==page.targets.at(-1)?.targetId))
        fail('关联操作的设备或版本与当前工程不一致，请刷新后重试。');
      return page;
    },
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
    async published(signal,equipmentId='',scenesOnly=false){
      if(equipmentId&&!validId(equipmentId))throw new ScadaApiError(400,'设备范围无效。');
      const body=await request(`/api/v1/control/published-targets?${query(equipmentId?{equipmentId}:scenesOnly?{scenesOnly:1}:{})}`,{signal});
      if(!exactKeys(body,['schemaVersion','enabled','simulationOnly','targetSet','runtime'],['capabilities']) || !validControlEnvelope(body) || typeof body.enabled!=='boolean' || typeof body.simulationOnly!=='boolean' || body.schemaVersion===1 && body.simulationOnly!==true || body.schemaVersion===3 && body.simulationOnly!==false || !validateTargetSet(body.targetSet,context.projectId,undefined,true) || !Array.isArray(body.runtime) || body.runtime.length!==body.targetSet.targets.length)fail('控制能力或已发布目标返回不匹配。');
      if(equipmentId&&body.targetSet.targets.some(target=>target.equipmentId!==equipmentId))fail('已发布目标超出设备范围。');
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
      if(!exactKeys(input,fields,['engineeringUnit']) || Object.hasOwn(input,'engineeringUnit')&&(!validEngineeringUnit(input.engineeringUnit)||input.parameter?.type!=='decimal') || input.schemaVersion!==1 || input.projectId!==context.projectId || ['commandId','idempotencyKey','targetId','configRevision'].some(key=>!validId(input[key])) || !validVersion(input.sourceGeneration) || input.sourceGeneration==='0' || !validParameter(input.parameter) || typeof input.deadline!=='string')throw new ScadaApiError(400,'命令范围、来源代次或参数无效。');
      const result=command(await request('/api/v1/control/commands',write(input,signal)),input.commandId);
      if(result.idempotencyKey!==input.idempotencyKey||result.target.targetId!==input.targetId
        ||result.target.configRevision!==input.configRevision||result.target.sourceGeneration!==input.sourceGeneration
        ||result.parameter.type!==input.parameter.type||result.parameter.value!==input.parameter.value
        ||input.engineeringUnit!==undefined&&result.target.operation?.unit!==input.engineeringUnit)
        fail('返回命令与申请的目标、参数或工程单位不一致，请查询原命令。');
      return result;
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
    async investigation(commandId,signal){
      if(!validId(commandId))throw new ScadaApiError(400,'原命令 ID 无效。');
      const body=await request(`/api/v1/control/investigation?${query({commandId})}`,{signal});
      if(!validateInvestigation(body,commandId))fail('原命令查证返回的范围或证据无效。');
      return body;
    },
    async releaseOperation(operationId,signal){
      if(!validId(operationId))throw new ScadaApiError(400,'解除申请 ID 无效。');
      const body=await request(`/api/v1/control/release-operation?${query({operationId})}`,{signal});
      if(!exactKeys(body,['schemaVersion','operation'])||body.schemaVersion!==1||!validateReleaseOperation(body.operation,context.projectId,operationId))fail('解除申请返回的范围、版本或身份无效。');
      return body.operation;
    },
    async releaseRequest(input,signal){
      if(!validateReleaseRequest(input,context.projectId))throw new ScadaApiError(400,'解除复核申请内容、命令版本或证据无效。');
      const body=await request('/api/v1/control/release-request',write(input,signal));
      if(!exactKeys(body,['schemaVersion','operation'])||body.schemaVersion!==1||!validateReleaseOperation(body.operation,context.projectId,input.operationId)||body.operation.commandId!==input.commandId)fail('解除申请受理结果不匹配，请查询原申请。');
      return body.operation;
    },
    async releaseApprove(input,signal){
      if(!validateReleaseApproval(input,context.projectId))throw new ScadaApiError(400,'解除审批的申请范围或复核版本无效。');
      const body=await request('/api/v1/control/release-approve',write(input,signal));
      if(!exactKeys(body,['schemaVersion','operation'])||body.schemaVersion!==1||!validateReleaseOperation(body.operation,context.projectId,input.operationId))fail('解除审批结果不匹配，请查询原申请。');
      return body.operation;
    },
    async latest(target,signal){
      const body=await request(`/api/v1/realtime/points/latest?${query({nodeId:target.nodeId,pointId:target.pointId})}`,{signal});
      if(!(body?.schemaVersion===1||validCoverageReading(body,target.pointId)) || body.projectId!==context.projectId || body.nodeId!==target.nodeId || !validId(body.configRevision) || !['current','stale','unavailable'].includes(body.availability) || !(body.point===null&&body.schemaVersion===2)&&!validPoint(body.point,target.pointId))fail('实时展示返回的目标、值或质量不匹配。');
      return body;
    }
  };
}
