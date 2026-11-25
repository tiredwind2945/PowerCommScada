import {validId} from './model.mjs';

// An intent selects a published action; it never supplies protocol addresses or
// grants execution permission. Ambiguous matches require an explicit selection.
export function controlIntentTargets(targets=[],intent,scope={}){
 if(!intent)return targets;
 if(!validId(intent.equipmentId)||intent.projectId!==scope.projectId||intent.revisionId!==scope.revisionId||!['open','close','start','stop','setpoint'].includes(intent.action))return [];
 return targets.filter(target=>target.equipmentId===intent.equipmentId&&target.action===intent.action&&target.configRevision===intent.revisionId);
}
export function intentTargetSelection(targets,previous='',intent){
 if(targets.some(target=>target.targetId===previous))return previous;
 return intent?(targets.length===1?targets[0].targetId:''):(targets[0]?.targetId||'');
}

// These are semantic actions, matching the server's device presets. The actual
// command level still comes exclusively from the chosen published target.
export function auxiliaryControlAction(type,value){
 if(value==='adjust')return ['air','fan','pump','heater','dehumidifier'].includes(type)?'setpoint':'';
 if(value!=='on'&&value!=='off')return '';
 if(type==='light')return value==='on'?'close':'open';
 if(type==='door')return value==='on'?'open':'close';
 return ['air','fan','pump','heater','dehumidifier'].includes(type)?(value==='on'?'start':'stop'):'';
}

export function publishedLightingScenes(page,equipmentIds=[]){
 const allowed=new Set(equipmentIds),targets=new Map((page?.targetSet?.targets||[]).map(target=>[target.targetId,target]));
 return (page?.targetSet?.scenes||[]).filter(scene=>!scene.trigger&&scene.steps?.length&&new Set(scene.steps.map(step=>targets.get(step.targetId)?.equipmentId)).size===scene.steps.length&&scene.steps.every(step=>{
  const target=targets.get(step.targetId);
  return target&&allowed.has(target.equipmentId)&&['open','close'].includes(target.action)&&target.parameterType==='none'&&step.parameter?.type==='none'&&step.parameter.value==='';
 }));
}

// A batch shortcut may only select an already published scene with exactly the
// requested devices and action. It cannot skip unavailable devices or add steps.
export function lightingBatchScenes(page,equipmentIds,action){
 if(!equipmentIds.length||new Set(equipmentIds).size!==equipmentIds.length||!['open','close'].includes(action))return [];
 const targets=new Map((page?.targetSet?.targets||[]).map(target=>[target.targetId,target]));
 return publishedLightingScenes(page,equipmentIds).filter(scene=>scene.enabled&&scene.steps.length===equipmentIds.length&&new Set(scene.steps.map(step=>targets.get(step.targetId).equipmentId)).size===equipmentIds.length&&scene.steps.every(step=>targets.get(step.targetId).action===action));
}
