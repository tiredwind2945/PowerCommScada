export function createControlRequest(projectId,page,target,runtime,parameter){
  const commandId=globalThis.crypto.randomUUID();
  return {schemaVersion:1,projectId,commandId,idempotencyKey:commandId,targetId:target.targetId,parameter:structuredClone(parameter),configRevision:page.targetSet.revisionId,sourceGeneration:runtime.sourceGeneration,deadline:new Date(Date.now()+30000).toISOString()};
}
