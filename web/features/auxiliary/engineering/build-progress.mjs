const savedSteps=new Set(['setup','config','location']);
const progressKey=({actor,projectId,revisionId})=>`powercomm-auxiliary-build:${JSON.stringify([actor,projectId,revisionId])}`;

export function rememberBuildStep(scope,step,storage){
  if(!scope||!savedSteps.has(step))return;
  try{(storage??globalThis.sessionStorage)?.setItem(progressKey(scope),step);}catch{}
}

export function resumedBuildTab(scope,setup,storage){
  if(!scope||!setup?.generated)return null;
  let step;
  try{step=(storage??globalThis.sessionStorage)?.getItem(progressKey(scope));}catch{}
  if(step==='setup')return null;
  if(step==='config'||step==='location')return step;
  return Number.isInteger(setup.screenCount)&&setup.screenCount>0?'location':'config';
}
