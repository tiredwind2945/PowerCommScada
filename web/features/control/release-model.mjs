import {exactKeys,validId,validVersion,validActions} from './model.mjs';

const version=value=>validVersion(value)&&value!=='0';
const text=(value,max)=>typeof value==='string'&&value.trim().length>0&&value.length<=max&&!/[\x00-\x1f\x7f]/.test(value);
const instant=value=>typeof value==='string'&&/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$/.test(value)&&Number.isFinite(Date.parse(value))&&new Date(value).toISOString()===value;
export const releaseStatusLabels=Object.freeze({awaiting_approval:'待另一身份复核审批',applying:'解除处理中 · 待核对',node_released:'节点已解除 · 中心待核对',completed:'忙锁已解除 · 原命令仍为未知',reconciliation_required:'解除结果待查证'});
export const verificationLabels=Object.freeze({on_site_check:'现场核查',independent_readback:'独立回读'});
export function validateInvestigation(value,commandId){
 return exactKeys(value,['schemaVersion','commandId','matched','releaseEligible','reasonCode','evidence','availableActions'])&&value.schemaVersion===1&&value.commandId===commandId&&validId(value.commandId)&&typeof value.matched==='boolean'&&typeof value.releaseEligible==='boolean'&&typeof value.reasonCode==='string'&&value.reasonCode.length<=128&&validActions(value.availableActions)&&(value.evidence===null||typeof value.evidence==='object'&&!Array.isArray(value.evidence));
}
export function validateReleaseRequest(value,projectId){
 return exactKeys(value,['schemaVersion','projectId','commandId','operationId','expectedCommandRowVersion','verificationMethod','observedState','evidenceReference','reason'],['expectedReviewVersion'])&&value.schemaVersion===1&&value.projectId===projectId&&[value.projectId,value.commandId,value.operationId].every(validId)&&version(value.expectedCommandRowVersion)&&Object.hasOwn(verificationLabels,value.verificationMethod)&&text(value.observedState,128)&&text(value.evidenceReference,256)&&text(value.reason,512)&&(!Object.hasOwn(value,'expectedReviewVersion')||version(value.expectedReviewVersion));
}
export function validateReleaseApproval(value,projectId){
 return exactKeys(value,['schemaVersion','projectId','operationId','expectedRowVersion','reviewVersion'])&&value.schemaVersion===1&&value.projectId===projectId&&[value.projectId,value.operationId].every(validId)&&version(value.expectedRowVersion)&&version(value.reviewVersion);
}
export function validateReleaseOperation(value,projectId,operationId){
 const fields=['schemaVersion','projectId','operationId','commandId','rowVersion','reviewVersion','status','requestedBy','approvedBy','deadline','verificationMethod','observedState','evidenceReference','reason','reasonCode','availableActions'];
 return exactKeys(value,fields)&&value.schemaVersion===1&&value.projectId===projectId&&(!operationId||value.operationId===operationId)&&[value.projectId,value.operationId,value.commandId,value.requestedBy].every(validId)&&(value.approvedBy===''||validId(value.approvedBy)&&value.approvedBy!==value.requestedBy)&&version(value.rowVersion)&&version(value.reviewVersion)&&Object.hasOwn(releaseStatusLabels,value.status)&&instant(value.deadline)&&Object.hasOwn(verificationLabels,value.verificationMethod)&&text(value.observedState,128)&&text(value.evidenceReference,256)&&text(value.reason,512)&&typeof value.reasonCode==='string'&&value.reasonCode.length<=128&&validActions(value.availableActions);
}
export function canApproveRelease(operation,actorUserId,now=Date.now()){
 return !!operation&&validId(actorUserId)&&operation.status==='awaiting_approval'&&actorUserId!==operation.requestedBy&&operation.approvedBy===''&&Date.parse(operation.deadline)>now&&operation.availableActions.includes('control.release.approve');
}
export function canRequestReleaseReview({command,evidence,operation,operationId='',reviewLoaded=false,pending=false,visible=false,capabilities,evidenceCommandVersion}){
 if(!visible||pending||!capabilities?.release||command?.status!=='result_unknown'||command.archived||evidenceCommandVersion!==command.rowVersion||!evidence?.releaseEligible||!evidence.availableActions?.includes('control.release'))return false;
 if(!operation)return operationId==='';
 return reviewLoaded&&operation.status!=='completed'&&operation.commandId===command.commandId&&operation.operationId===operationId;
}
export function releaseReviewRequest({projectId,command,form,operation,newOperationId}){
 if(operation&&(operation.status==='completed'||operation.projectId!==projectId||operation.commandId!==command.commandId))return null;
 const request={schemaVersion:1,projectId,commandId:command.commandId,operationId:operation?.operationId||newOperationId,expectedCommandRowVersion:command.rowVersion,...form,...(operation?{expectedReviewVersion:operation.reviewVersion}:{})};
 return validateReleaseRequest(request,projectId)?request:null;
}
