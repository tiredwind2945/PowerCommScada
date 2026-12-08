export const permissiveLabels=Object.freeze({remote:'远方状态',maintenance:'检修状态',fault:'故障状态',permit:'其他许可'});
export const actionLabels=Object.freeze({open:'分闸',close:'合闸',start:'启动',stop:'停止',setpoint:'写入设定值'});
export const parameterLabels=Object.freeze({none:'无参数',boolean:'布尔值',int64:'有符号 64 位整数',decimal:'十进制数'});
export const stateLabels=Object.freeze({awaiting_approval:'待另一身份审批',ready:'已授权 · 待发送',dispatching:'发送准备中',sent:'已发送',protocol_completed:'协议已完成',feedback_verified:'反馈已核验',rejected:'已拒绝',expired:'已过期',cancelled:'发送前已取消',result_unknown:'结果未知 · 需查证'});
export const validId=value=>typeof value==='string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$(?![\s\S])/.test(value);
export const validVersion=value=>typeof value==='string' && /^(0|[1-9][0-9]{0,19})$(?![\s\S])/.test(value) && BigInt(value)<=18446744073709551615n;
const signed=value=>typeof value==='string' && /^(0|-?[1-9][0-9]{0,18})$(?![\s\S])/.test(value) && BigInt(value)>=-9223372036854775808n && BigInt(value)<=9223372036854775807n;
export function normalizeDecimal(value){
  if(typeof value!=='string' || !value.length || value.length>64)return null;
  const match=/^(-?)(0|[1-9][0-9]*)(?:\.([0-9]+))?(?:[eE]([+-]?[0-9]+))?$(?![\s\S])/.exec(value);if(!match)return null;
  // Only the bounded integer exponent is converted to Number. The mantissa
  // remains a digit string and never passes through binary floating point.
  let exponent=match[4]===undefined?0:Number(match[4]);if(!Number.isInteger(exponent) || exponent<-308 || exponent>308)return null;
  exponent-=(match[3] || '').length;let digits=(match[2]+(match[3] || '')).replace(/^0+/,'') || '0';
  if(digits==='0')return {negative:false,digits:'0',exponent:0};
  while(digits.length>1 && digits.endsWith('0')){digits=digits.slice(0,-1);exponent++;}
  return {negative:match[1]==='-',digits,exponent};
}
export const decimal=value=>normalizeDecimal(value)!==null;
export function compareDecimals(left,right){
  const a=normalizeDecimal(left),b=normalizeDecimal(right);if(!a || !b)return null;
  if(a.negative!==b.negative)return a.negative?-1:1;
  let result=0;
  if(a.digits==='0' || b.digits==='0')result=a.digits===b.digits?0:a.digits==='0'?-1:1;
  else {
    const aMagnitude=a.digits.length+a.exponent,bMagnitude=b.digits.length+b.exponent;
    if(aMagnitude!==bMagnitude)result=aMagnitude<bMagnitude?-1:1;
    else {const length=Math.max(a.digits.length,b.digits.length),aDigits=a.digits.padEnd(length,'0'),bDigits=b.digits.padEnd(length,'0');result=aDigits===bDigits?0:aDigits<bDigits?-1:1;}
  }
  return a.negative?-result:result;
}
export const exactKeys=(value,required,optional=[])=>!!value && typeof value==='object' && !Array.isArray(value) && required.every(key=>Object.hasOwn(value,key)) && Object.keys(value).every(key=>required.includes(key) || optional.includes(key));
export const validActions=value=>Array.isArray(value) && value.length<=6 && new Set(value).size===value.length && value.every(action=>['control.read','control.request','control.approve','control.cancel','control.release','control.release.approve'].includes(action));
export const validCapabilities=value=>exactKeys(value,['protocolScenes','automaticProtocolScenes','investigation','release'])&&Object.values(value).every(item=>typeof item==='boolean');
export const validControlEnvelope=value=>[1,2,3,4].includes(value?.schemaVersion)
  && (value.schemaVersion===4?validCapabilities(value.capabilities):!Object.hasOwn(value,'capabilities'));
export const validParameter=value=>exactKeys(value,['type','value']) && Object.hasOwn(parameterLabels,value.type) && typeof value.value==='string' && (value.type==='none'?value.value==='':value.type==='boolean'?['true','false'].includes(value.value):value.type==='int64'?signed(value.value):decimal(value.value));
export const parameterText=parameter=>!validParameter(parameter)?'参数格式无效':parameter.type==='none'?'无参数':parameter.type==='boolean'?parameter.value==='true'?'true / 真':'false / 假':parameter.value;
export function initialParameter(target){return {type:target.parameterType,value:target.parameterType==='none'?'':target.parameterType==='boolean'?'false':target.minimum || '0'};}
export function createTarget(revisionId){return {targetId:`target-${globalThis.crypto.randomUUID()}`,equipmentId:'',nodeId:'',pointId:'',targetBindingId:'',action:'open',parameterType:'none',minimum:'',maximum:'',approvalRequired:true,configRevision:revisionId,sourceGeneration:'1',enabled:false,executionMode:'simulation'};}
export function validateTarget(target){
  const fields=['targetId','equipmentId','nodeId','pointId','targetBindingId','action','parameterType','minimum','maximum','approvalRequired','configRevision','sourceGeneration','enabled','executionMode'];
  if(!exactKeys(target,fields,['permissives','feedback','protocolControl']))return ['控制目标字段不完整或含未知字段。'];
  if(Object.hasOwn(target,'protocolControl')){const p=target.protocolControl;
    if(target.executionMode!=='protocol'||!validId(target.equipmentId)||target.action==='setpoint'||target.parameterType!=='none'
      ||!exactKeys(p,['schemaVersion','kind','channelId','commonAddress','ioa','close','selectBeforeExecute'])||p.schemaVersion!==1||p.kind!=='iec104Single'||!validId(p.channelId)
      ||!Number.isInteger(p.commonAddress)||p.commonAddress<1||p.commonAddress>65535||!Number.isInteger(p.ioa)||p.ioa<0||p.ioa>16777215||typeof p.close!=='boolean'||p.selectBeforeExecute!==true)return ['IEC104命令必须显式绑定设备、通道、公共地址、命令IOA及动作电平。'];
  }
  if(Object.hasOwn(target,'feedback')){const f=target.feedback;
    if(!validId(target.equipmentId)||!exactKeys(f,['pointId','bindingId','sourceGeneration','expectedValue','timeoutMillis'])||!validId(f.pointId)||!validId(f.bindingId)||f.pointId===target.pointId||f.bindingId===target.targetBindingId||!validVersion(f.sourceGeneration)||f.sourceGeneration==='0'||typeof f.expectedValue!=='boolean'||!Number.isInteger(f.timeoutMillis)||f.timeoutMillis<100||f.timeoutMillis>30000)return ['独立反馈必须绑定另一布尔点，时限为100～30000毫秒。'];
  }
  if(Object.hasOwn(target,'permissives')){
    const values=target.permissives;
    if(!Array.isArray(values)||values.length>4||values.length&&!validId(target.equipmentId)
      ||new Set(values.map(p=>p?.role)).size!==values.length||new Set(values.map(p=>p?.pointId)).size!==values.length
      ||values.some(p=>!exactKeys(p,['role','pointId','bindingId','sourceGeneration','expectedValue'],['automaticOnly'])
        ||(Object.hasOwn(p,'automaticOnly')&&(p.automaticOnly!==true||p.role!=='permit'))
        ||!Object.hasOwn(permissiveLabels,p.role)||!validId(p.pointId)||!validId(p.bindingId)||!validVersion(p.sourceGeneration)||p.sourceGeneration==='0'||typeof p.expectedValue!=='boolean'))return ['控制许可条件必须绑定设备，角色和点位不可重复，且只接受明确的布尔允许值。'];
  }
  if(['targetId','nodeId','pointId','targetBindingId','configRevision'].some(field=>!validId(target[field])) || !validVersion(target.sourceGeneration) || target.sourceGeneration==='0' || !(target.equipmentId==='' || validId(target.equipmentId)))return ['目标、设备、点位、绑定、版本或来源代次无效。'];
  if(!Object.hasOwn(actionLabels,target.action) || !Object.hasOwn(parameterLabels,target.parameterType) || !['simulation','protocol'].includes(target.executionMode) || typeof target.enabled!=='boolean' || typeof target.approvalRequired!=='boolean')return ['控制动作、参数类型、模式或策略无效。'];
  if(target.action!=='setpoint' && target.parameterType!=='none' || target.action==='setpoint' && target.parameterType==='none')return ['分合与启停不接受参数；设定值必须声明类型。'];
  if(typeof target.minimum!=='string' || typeof target.maximum!=='string')return ['参数范围必须使用十进制文本。'];
  if(['none','boolean'].includes(target.parameterType))return target.minimum==='' && target.maximum===''?[]:['无参数及布尔动作不填写数值范围。'];
  const valid=target.parameterType==='int64'?signed:decimal;
  if(!valid(target.minimum) || !valid(target.maximum) || (target.parameterType==='int64'?BigInt(target.minimum)>BigInt(target.maximum):compareDecimals(target.minimum,target.maximum)>0))return ['数值范围不完整、格式无效或最小值大于最大值。'];
  return [];
}
export function validateParameterForTarget(parameter,target){
  if(validateTarget(target).length || !validParameter(parameter) || parameter.type!==target.parameterType)return '参数类型或格式与已发布目标不匹配。';
  if(['int64','decimal'].includes(parameter.type)){
    const within=parameter.type==='int64'?BigInt(parameter.value)>=BigInt(target.minimum) && BigInt(parameter.value)<=BigInt(target.maximum):compareDecimals(parameter.value,target.minimum)>=0 && compareDecimals(parameter.value,target.maximum)<=0;
    if(!within)return '参数超出已发布目标的允许范围。';
  }
  return '';
}
export function commandActions(command,actorUserId,enabled,preview=false){
  if(!command || preview || command.archived || !validId(actorUserId))return {approve:false,cancel:false};
  return {approve:enabled && command.availableActions?.includes('control.approve') && command.status==='awaiting_approval' && actorUserId!==command.actor.actorId,cancel:!!command.availableActions?.includes('control.cancel') && ['awaiting_approval','ready'].includes(command.status)};
}
export function supportsControlMode(page,target){
  return !!page&&!!target&&validControlEnvelope(page)
    && (target.executionMode==='simulation'||[2,3,4].includes(page.schemaVersion)&&page.simulationOnly===false&&target.executionMode==='protocol'&&(!target.feedback||[3,4].includes(page.schemaVersion)));
}
export function canRequestControl(page,target,runtime,preview=false){
  return !!page?.enabled && !preview && !!target?.enabled
    && supportsControlMode(page,target)
    && !!runtime?.current && !!runtime.availableActions?.includes('control.request') && runtime.configRevision===page.targetSet.revisionId && runtime.sourceGeneration!=='0';
}
export const uncertainError=error=>error?.status===0 || error?.status===502 || error?.status>=500;

export function validateTargetSet(value,projectId,revisionId){
  if(!exactKeys(value,['schemaVersion','projectId','revisionId','rowVersion','revisionRowVersion','targets'],['scenes']) || value.schemaVersion!==1 || value.projectId!==projectId || !validId(value.revisionId) || revisionId && value.revisionId!==revisionId || !validVersion(value.rowVersion) || !validVersion(value.revisionRowVersion) || !Array.isArray(value.targets) || value.targets.length>64)return false;
  return new Set(value.targets.map(target=>target.targetId)).size===value.targets.length && value.targets.every(target=>!validateTarget(target).length && target.configRevision===value.revisionId) && validateScenes(Object.hasOwn(value,'scenes')?value.scenes:[],value.targets);
}
const instant=value=>typeof value==='string' && /^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$(?![\s\S])/.test(value) && Number.isFinite(Date.parse(value)) && new Date(value).toISOString()===value;
const actor=(value,empty=false)=>exactKeys(value,['actorId','authzVersion'],empty?[]:['subjectType']) && (!Object.hasOwn(value,'subjectType')||value.subjectType==='system') && validVersion(value.authzVersion) && (empty && value.actorId===''?value.authzVersion==='0':validId(value.actorId) && value.authzVersion!=='0');
const nanos=value=>Number.isInteger(value)&&value>=0&&value<1e9;
function feedbackSample(value){
  if(!exactKeys(value,['sequence','value','receivedSeconds','receivedNanos','sourceTime','quality'])||!validVersion(value.sequence)||typeof value.value!=='boolean'||!signed(value.receivedSeconds)||!nanos(value.receivedNanos))return false;
  const q=value.quality,t=value.sourceTime;
  if(!exactKeys(q,['validity','freshness','test','substituted'],['raw'])||q.validity!=='good'||q.freshness!=='fresh'||q.test!==false||q.substituted!==false)return false;
  if(Object.hasOwn(q,'raw')&&(!exactKeys(q.raw,['protocol','bits'])||typeof q.raw.protocol!=='string'||q.raw.protocol.length>64||!validVersion(q.raw.bits)))return false;
  return t===null||exactKeys(t,['seconds','nanos','precision','trusted'])&&signed(t.seconds)&&nanos(t.nanos)&&Number.isInteger(t.precision)&&t.precision>=0&&t.precision<=4&&typeof t.trusted==='boolean';
}
export function validateCommand(value,projectId,commandId){
  const fields=['schemaVersion','projectId','commandId','idempotencyKey','target','parameter','actor','approver','requestSha256','deadline','createdAt','updatedAt','approvedAt','executionGeneration','rowVersion','status','reasonCode','archived','availableActions'];
  if(!exactKeys(value,fields,['feedbackEvidence']) || value.schemaVersion!==1 || value.projectId!==projectId || !validId(value.commandId) || commandId && value.commandId!==commandId || !validId(value.idempotencyKey) || validateTarget(value.target).length || validateParameterForTarget(value.parameter,value.target)!=='' || !actor(value.actor) || !actor(value.approver,true))return false;
  if(typeof value.requestSha256!=='string' || !/^[a-f0-9]{64}$(?![\s\S])/.test(value.requestSha256) || !['deadline','createdAt','updatedAt'].every(key=>instant(value[key])) || !(value.approvedAt===null || value.approvedAt==='' || instant(value.approvedAt)) || !validVersion(value.executionGeneration) || !validVersion(value.rowVersion) || value.rowVersion==='0' || !Object.hasOwn(stateLabels,value.status) || typeof value.reasonCode!=='string' || value.reasonCode.length>128 || typeof value.archived!=='boolean' || !validActions(value.availableActions))return false;
  if(Object.hasOwn(value,'feedbackEvidence')){const e=value.feedbackEvidence;
    if(!value.target.feedback||!exactKeys(e,['armedAt','protocolCompletedAt','deadline','streamId','baselineSeconds','baselineNanos','sample'])||!instant(e.armedAt)||!instant(e.deadline)||!(e.protocolCompletedAt===''||instant(e.protocolCompletedAt))||typeof e.streamId!=='string'||!e.streamId||e.streamId.length>128||!signed(e.baselineSeconds)||!Number.isInteger(e.baselineNanos)||e.baselineNanos<0||e.baselineNanos>=1e9||!e.sample||typeof e.sample!=='object'||Array.isArray(e.sample))return false;
    if(value.status==='protocol_completed'?(!e.protocolCompletedAt||!feedbackSample(e.sample)||e.sample.value!==value.target.feedback.expectedValue):Object.keys(e.sample).length!==0)return false;
  }
  const matchedReason=value.target.executionMode==='protocol'?'CONTROL_PROTOCOL_FEEDBACK_MATCHED':'CONTROL_SIMULATION_FEEDBACK_MATCHED';
  if(value.target.feedback&&value.status==='feedback_verified')return false;
  if(value.target.feedback&&value.status==='protocol_completed'&&(!value.feedbackEvidence||value.reasonCode!==matchedReason))return false;
  if(['CONTROL_SIMULATION_FEEDBACK_MATCHED','CONTROL_PROTOCOL_FEEDBACK_MATCHED'].includes(value.reasonCode)&&(!value.target.feedback||!value.feedbackEvidence||value.status!=='protocol_completed'||value.reasonCode!==matchedReason))return false;
  if(value.reasonCode==='CONTROL_FEEDBACK_PENDING'&&(value.status!=='sent'||!value.feedbackEvidence?.protocolCompletedAt))return false;
  const created=Date.parse(value.createdAt),deadline=Date.parse(value.deadline),approved=!!value.approver.actorId;
  if(Date.parse(value.updatedAt)<created || deadline<=created || deadline-created>300000)return false;
  if(approved?(value.approver.actorId===value.actor.actorId || !instant(value.approvedAt) || Date.parse(value.approvedAt)<created || Date.parse(value.approvedAt)>=deadline):value.approvedAt!=='' && value.approvedAt!==null)return false;
  if(value.status==='awaiting_approval' && (!value.target.approvalRequired || approved))return false;
  if(value.target.approvalRequired && ['ready','dispatching','sent','protocol_completed','feedback_verified'].includes(value.status) && !approved)return false;
  if(['dispatching','sent','protocol_completed','feedback_verified','result_unknown'].includes(value.status) && value.executionGeneration==='0')return false;
  return !(value.target.executionMode==='simulation' && value.status==='feedback_verified');
}

export function sceneCommandId(sceneId,runId,index){
 if(typeof sceneId!=='string'||!(/^[A-Za-z0-9][A-Za-z0-9_-]{0,23}$(?![\s\S])/).test(sceneId)||typeof runId!=='string'||!(/^[a-f0-9]{32}$(?![\s\S])/).test(runId)||!Number.isInteger(index)||index<0||index>=8)return '';
 return `s.${sceneId}.${runId}.${index}`;
}
export function validateScenes(scenes,targets){
 if(!Array.isArray(scenes)||scenes.length>16||new Set(scenes.map(s=>s.sceneId)).size!==scenes.length)return false;
 return scenes.every(scene=>{
  if(!exactKeys(scene,['sceneId','name','enabled','steps'],['trigger'])||!sceneCommandId(scene.sceneId,'a'.repeat(32),0)||typeof scene.name!=='string'||!scene.name.length||scene.name.length>80||scene.name.trim()!==scene.name||/[\x00-\x1f]/.test(scene.name)||typeof scene.enabled!=='boolean'||!Array.isArray(scene.steps)||!scene.steps.length||scene.steps.length>8)return false;
  if(Object.hasOwn(scene,'trigger')){const t=scene.trigger;
   if(!exactKeys(t,['kind','systemId','nodeId','pointId','bindingId','ruleId','value'])||!['pointBoolean','pointHigh','pointLow','alarmActivated'].includes(t.kind)||![t.systemId,t.pointId,t.bindingId].every(validId)||(scene.enabled||t.nodeId!=='')&&!validId(t.nodeId)||typeof t.value!=='string')return false;
   if(t.kind==='alarmActivated'?!validId(t.ruleId)||t.value!=='':t.ruleId!==''||(t.kind==='pointBoolean'?!['true','false'].includes(t.value):!decimal(t.value)))return false;
  }
  const bindings=new Set();return scene.steps.every(step=>{
   if(!exactKeys(step,['targetId','parameter']))return false;
   const target=targets.find(t=>t.targetId===step.targetId);if(!target||validateParameterForTarget(step.parameter,target)||scene.enabled&&(!target.enabled||!target.equipmentId||scene.trigger&&target.approvalRequired))return false;
   const key=JSON.stringify([target.nodeId,target.targetBindingId]);if(bindings.has(key))return false;bindings.add(key);return true;
  });
 });
}
