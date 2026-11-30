import {maximumAlarmRules} from './capacity.mjs';
import {validCalculatedHistory} from '../data/model.mjs';
import {validChannelEvidence,channelStateNames} from './channel-evidence.mjs';
export const connectionRule=rule=>['nodeConnectionLost','channelConnectionLost'].includes(rule?.kind);
export const conditionNames = Object.freeze({channelConnectionLost:'采集通道连接中断',crossPoint:'跨点规则组合',nodeConnectionLost:'Forward节点连接中断',booleanEquals:'遥信状态',doublePointEquals:'双点状态',analogHigh:'遥测上限',analogLow:'遥测下限',qualityAbnormal:'质量异常',integerHigh:'整数遥测上限',integerLow:'整数遥测下限',heartbeatTimeout:'专用心跳点超时',compound:'同点数值复合条件'});
export const severityNames = Object.freeze({information:'提示',warning:'一般',major:'重要',critical:'紧急'});
export const severityLabel = rule => severityNames[rule?.severity] || '未分级';
export const alarmTimingPolicy=rule=>rule?.timingPolicy||'centerSteadyV1';
export const sameAlarmTimingPolicy=(a,b)=>alarmTimingPolicy(a)===alarmTimingPolicy(b);
const legacyRuleSchemaVersion=rule=>rule.sourceKind==='calculated'?10:rule.kind==='channelConnectionLost'?9:rule.kind==='crossPoint'?8:rule.inhibition?7:rule.kind==='nodeConnectionLost'?6:rule.kind==='compound'?5:rule.kind==='heartbeatTimeout'?4:Object.hasOwn(rule,'severity')?3:integerKind(rule.kind)?2:1;
export const ruleSchemaVersion=rule=>rule.timingPolicy==='observationMonoV1'?11:legacyRuleSchemaVersion(rule);
export function normalizeRuleVersion(rule){if(rule.timingPolicy==='observationMonoV1')return {...rule,schemaVersion:11,conditionSchemaVersion:legacyRuleSchemaVersion(rule)};return {...rule,schemaVersion:legacyRuleSchemaVersion(rule)};}
export function withTimingPolicy(rule,policy){
  if(rule.sourceKind==='calculated')return rule;
  if(!['centerSteadyV1','observationMonoV1'].includes(policy))return rule;
  if(policy==='centerSteadyV1'&&rule.kind==='crossPoint'&&(rule.activationDelayMillis||rule.recoveryDelayMillis))return rule;
  const next={...rule};delete next.timingPolicy;delete next.conditionSchemaVersion;
  if(policy==='observationMonoV1'){next.severity=next.severity||'warning';next.guidance=next.guidance||'';next.timingPolicy=policy;}
  return normalizeRuleVersion(next);
}
export function withSeverity(rule,severity){if(rule.sourceKind==='calculated')return severity?{...rule,schemaVersion:10,severity,guidance:rule.guidance||''}:rule;const next={...rule};if(!severity&&(next.inhibition||next.kind==='crossPoint'||next.timingPolicy==='observationMonoV1'))return rule;if(severity){next.schemaVersion=next.kind==='channelConnectionLost'?9:next.kind==='crossPoint'?8:next.inhibition?7:next.kind==='nodeConnectionLost'?6:next.kind==='compound'?5:next.kind==='heartbeatTimeout'?4:3;next.severity=severity;next.guidance=next.guidance||'';}else{delete next.severity;delete next.guidance;next.schemaVersion=next.kind==='nodeConnectionLost'?6:next.kind==='compound'?5:next.kind==='heartbeatTimeout'?4:integerKind(next.kind)?2:1;}return normalizeRuleVersion(next);}
export const integerKind = kind => ['integerHigh','integerLow'].includes(kind);
export const numericKind = kind => ['analogHigh','analogLow','integerHigh','integerLow'].includes(kind);
export function compareIntegerBoundary(value,boundary){const number=BigInt(value),whole=BigInt(Math.trunc(boundary));return number<whole?-1:number>whole?1:boundary>Math.trunc(boundary)?-1:boundary<Math.trunc(boundary)?1:0;}
export const validId = value => typeof value === 'string' && value.trim()===value && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const validVersion = value => typeof value === 'string' && value.trim()===value && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) <= 18446744073709551615n;
const keys = ['schemaVersion','projectId','nodeId','ruleId','ruleVersion','configRevision','pointId','bindingId','channelId','kind','booleanValue','doublePointValue','threshold','hysteresis','activationDelayMillis','recoveryDelayMillis'];
export function createRule(projectId, revisionId) {
  return {schemaVersion:1, projectId,nodeId:'',ruleId:'',ruleVersion:'v1',configRevision:revisionId,pointId:'',bindingId:'',channelId:'',kind:'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0};
}
export function validateRule(rule) {
  if (!rule || typeof rule !== 'object' || Array.isArray(rule)) return ['告警规则格式不符合当前版本。'];
  if(rule.schemaVersion===11||Object.hasOwn(rule,'timingPolicy')||Object.hasOwn(rule,'conditionSchemaVersion')){
    if(rule.schemaVersion!==11||rule.timingPolicy!=='observationMonoV1'||rule.sourceKind==='calculated'||!Number.isInteger(rule.conditionSchemaVersion)||rule.conditionSchemaVersion<1||rule.conditionSchemaVersion>9||!Object.hasOwn(severityNames,rule.severity))return ['节点观测计时策略、条件版本或告警等级无效。'];
    const {timingPolicy,conditionSchemaVersion,...legacy}=rule;legacy.schemaVersion=conditionSchemaVersion;
    if(legacy.kind==='crossPoint'){if(['activationDelayMillis','recoveryDelayMillis'].some(key=>!Number.isInteger(rule[key])||rule[key]<0||rule[key]>86400000))return ['组合激活和恢复延时须为0～86400000毫秒整数。'];legacy.activationDelayMillis=legacy.recoveryDelayMillis=0;}
    return validateRule(legacy);
  }
  const calculated=rule.sourceKind==='calculated';
  const expected=calculated?[...keys.filter(key=>!['nodeId','bindingId','channelId'].includes(key)),'sourceKind','definitionSha256','dependencies','severity','guidance']:[3,4,5,6,7,8,9].includes(rule.schemaVersion)?[...keys,'severity','guidance',...(rule.kind==='compound'?['combination','conditions']:rule.kind==='crossPoint'?['combination','inputs']:[]),...(rule.schemaVersion===7?['inhibition']:[])]:keys;
  if(Object.keys(rule).length!==expected.length || Object.keys(rule).some(key=>!expected.includes(key)) || rule.schemaVersion!==ruleSchemaVersion(rule))return ['告警规则格式不符合当前版本。'];
  if([3,4,5,6,7,8,9,10].includes(rule.schemaVersion) && (!Object.hasOwn(severityNames,rule.severity)||typeof rule.guidance!=='string'||rule.guidance.length>1024||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(rule.guidance)))return ['告警等级无效或处置提示超过 1024 字符/包含控制字符。'];
  if ((calculated?['projectId','ruleId','ruleVersion','configRevision','pointId']:keys.slice(1,9)).some(key=>!validId(rule[key]))) return ['工程、节点、规则、版本与绑定 ID 须为有效稳定 ID。'];
  if(calculated&&(!['booleanEquals','analogHigh','analogLow','integerHigh','integerLow'].includes(rule.kind)||!/^[a-f0-9]{64}$/.test(rule.definitionSha256)||!Array.isArray(rule.dependencies)||rule.dependencies.length<1||rule.dependencies.length>64||new Set(rule.dependencies).size!==rule.dependencies.length||rule.dependencies.some(id=>!validId(id)||id===rule.pointId)||rule.activationDelayMillis!==0||rule.recoveryDelayMillis!==0))return ['计算告警须为固定定义与完整依赖闭包的无延时普通条件。'];
  if (!Object.hasOwn(conditionNames,rule.kind) || typeof rule.booleanValue !== 'boolean' || !['on','off'].includes(rule.doublePointValue)) return ['告警条件类型无效。'];
  if (!Number.isFinite(rule.threshold) || !Number.isFinite(rule.hysteresis) || rule.hysteresis < 0 || !Number.isFinite(rule.threshold-rule.hysteresis) || !Number.isFinite(rule.threshold+rule.hysteresis)) return ['阈值和回差须为有效数值，回差不能为负。'];
  if (!numericKind(rule.kind) && (rule.threshold !== 0 || rule.hysteresis !== 0)) return ['状态与质量规则不使用模拟量阈值。'];
  if (rule.hysteresis > 0 && (['analogHigh','integerHigh'].includes(rule.kind) && rule.threshold-rule.hysteresis === rule.threshold || ['analogLow','integerLow'].includes(rule.kind) && rule.threshold+rule.hysteresis === rule.threshold)) return ['回差太小，不能形成不同的恢复边界。'];
  if (['activationDelayMillis','recoveryDelayMillis'].some(key=>!Number.isInteger(rule[key]) || rule[key]<0 || rule[key]>86400000)) return ['激活和恢复延时须为 0～86400000 毫秒整数。'];
  if(['heartbeatTimeout','nodeConnectionLost','channelConnectionLost'].includes(rule.kind) && (rule.activationDelayMillis<100 || rule.recoveryDelayMillis!==0))return ['专用心跳超时须为100～86400000毫秒，恢复延时须为0。'];
  if(rule.inhibition && (!exactKeys(rule.inhibition,['ruleId','pointId','bindingId','channelId'])||Object.values(rule.inhibition).some(value=>!validId(value))||rule.inhibition.ruleId===rule.ruleId||['heartbeatTimeout','nodeConnectionLost','channelConnectionLost'].includes(rule.kind)))return ['抑制来源须为另一条同节点点值规则的完整绑定。'];
  if(rule.kind==='crossPoint'){
    if(!['all','any'].includes(rule.combination)||!Array.isArray(rule.inputs)||rule.inputs.length<2||rule.inputs.length>8||rule.activationDelayMillis!==0||rule.recoveryDelayMillis!==0)return ['跨点组合须选择2～8条普通规则，组合延时须为0。'];
    if(rule.inputs.some(ref=>!exactKeys(ref,['ruleId','pointId','bindingId','channelId'])||Object.values(ref).some(value=>!validId(value))||ref.ruleId===rule.ruleId)||new Set(rule.inputs.map(ref=>ref.ruleId)).size!==rule.inputs.length||new Set(rule.inputs.map(ref=>ref.pointId)).size<2)return ['跨点规则引用须完整、不重复且至少涉及两个点。'];
    if(['pointId','bindingId','channelId'].some(key=>rule[key]!==rule.inputs[0][key]))return ['组合主引用须等于首项真实来源。'];
  }
  if(rule.kind==='compound'){
    if(!['all','any'].includes(rule.combination)||!Array.isArray(rule.conditions)||rule.conditions.length<2||rule.conditions.length>8)return ['复合条件须为全部/任一满足，且有2～8项。'];
    const integer=integerKind(rule.conditions[0]?.kind);
    for(const item of rule.conditions){
      if(!item || typeof item!=='object' || Object.keys(item).length!==3 || !['kind','threshold','hysteresis'].every(key=>Object.hasOwn(item,key)) || !numericKind(item.kind) || integerKind(item.kind)!==integer)return ['子条件须为同一种整数或浮点来源的上下限。'];
      const {conditions,combination,...base}=rule;
      if(validateRule({...base,...item,schemaVersion:rule.inhibition?7:3}).length)return ['子条件阈值或回差无效。'];
    }
  }
  return [];
}
export function validateRuleDependencies(rule,records){
  if(!rule||rule.sourceKind==='calculated')return [];
  const references=[...(rule.inputs||[]),...(rule.inhibition?[rule.inhibition]:[])];
  for(const ref of references){const target=records.find(item=>(item.rule||item).ruleId===ref.ruleId),source=target?.rule||target;if(!source||source.projectId!==rule.projectId||source.configRevision!==rule.configRevision||source.nodeId!==rule.nodeId||!sameAlarmTimingPolicy(rule,source))return ['组合或抑制引用须为同工程、同修订、同节点且采用相同计时策略的规则。'];}
  return [];
}
const monoOrigin=(value,sequence,nanos)=>exactKeys(value,['sequence','monotonicNanos'])&&positiveVersion(value.sequence)&&value.sequence!=='18446744073709551615'&&validVersion(value.monotonicNanos)&&BigInt(value.sequence)<=BigInt(sequence)&&BigInt(value.monotonicNanos)<=BigInt(nanos);
export function validObservationMonoEvidence(e,identity,sequence){
  if(!exactKeys(e,['schemaVersion','streamId','captureId','monotonicEpoch','rawSequence','monotonicNanos','recordSha256','recordKind','continuous','validity','condition','lastObservation','continuityOrigin','pending','lastFence','operands','channel','completedOrigin',...(e?.schemaVersion===2?['catalogSha256']:[])])||![1,2].includes(e.schemaVersion)||e.schemaVersion===2&&!hash(e.catalogSha256)||!['streamId','captureId','monotonicEpoch'].every(key=>validId(e[key]))||!positiveVersion(e.rawSequence)||e.rawSequence==='18446744073709551615'||!validVersion(e.monotonicNanos)||!hash(e.recordSha256)||!['observation','clockFence','sourceValidity'].includes(e.recordKind)||typeof e.continuous!=='boolean'||!['valid','invalid','unknown'].includes(e.validity)||!['normal','abnormal','indeterminate'].includes(e.condition)||!Array.isArray(e.operands)||e.operands.length>8)return false;
  if(identity&&(e.streamId!==identity.streamId||e.captureId!==identity.instanceId)||sequence!==undefined&&e.rawSequence!==sequence)return false;
  const origin=v=>monoOrigin(v,e.rawSequence,e.monotonicNanos);
  if(!origin(e.continuityOrigin)||e.lastObservation!==null&&!origin(e.lastObservation)||e.completedOrigin!==null&&!origin(e.completedOrigin)||!exactKeys(e.lastFence,['sequence','monotonicNanos','sha256'])||!hash(e.lastFence.sha256)||!origin({sequence:e.lastFence.sequence,monotonicNanos:e.lastFence.monotonicNanos}))return false;
  if(e.pending!==null&&(!exactKeys(e.pending,['sequence','monotonicNanos','target'])||typeof e.pending.target!=='boolean'||!origin({sequence:e.pending.sequence,monotonicNanos:e.pending.monotonicNanos})))return false;
  if(e.operands.some(v=>!exactKeys(v,['ruleId','ruleFingerprint'])||!validId(v.ruleId)||!hash(v.ruleFingerprint))||new Set(e.operands.map(v=>v.ruleId)).size!==e.operands.length)return false;
  return e.channel===null||exactKeys(e.channel,['channelId','generation','state'])&&validId(e.channel.channelId)&&validVersion(e.channel.generation)&&Object.hasOwn(channelStateNames,e.channel.state)&&(e.channel.state==='unavailable'?e.channel.generation==='0':e.channel.generation!=='0');
}
function monoIdentity(identity,rule){return exactKeys(identity,['projectId','nodeId','instanceId','configRevision','streamId'])&&Object.values(identity).every(validId)&&(!rule||identity.projectId===rule.projectId&&identity.nodeId===rule.nodeId&&identity.configRevision===rule.configRevision);}
export function validObservationMonoState(state,rule){
  if(rule?.timingPolicy!=='observationMonoV1'||validateRule(rule).length||!state||!['synchronized','active','acknowledged','indeterminate'].every(key=>typeof state[key]==='boolean')||!positiveVersion(state.rowVersion)||state.rowVersion==='18446744073709551615'||!monoIdentity(state.identity,rule)||!validObservationMonoEvidence(state.observationEvidence,state.identity,state.lastSequence)||state.pendingSince!==null||!validOccurrenceState({...state,pendingActive:null,pendingSince:null})||Object.hasOwn(state,'connection')||Object.hasOwn(state,'composite')||Object.hasOwn(state,'calculationEvidence'))return false;
  const missing=state.lastPoint===null&&state.observationEvidence.schemaVersion===2&&state.indeterminate&&state.pendingActive===null&&state.observationEvidence.lastObservation===null&&state.observationEvidence.validity==='unknown'&&state.observationEvidence.condition==='indeterminate';
  if(connectionRule(rule)?state.lastPoint!==null:!missing&&(!validPoint(state.lastPoint,rule.pointId)||state.lastPoint.bindingId!==rule.bindingId||state.lastPoint.channelId!==rule.channelId))return false;
  const e=state.observationEvidence;if((state.pendingActive===null)!==(e.pending===null)||e.pending&&(state.pendingActive!==e.pending.target||state.pendingActive===state.active))return false;
  if(Object.hasOwn(state,'shelving')&&!validateShelving(state.shelving)||Object.hasOwn(state,'shelvingActive')&&(!state.shelving||typeof state.shelvingActive!=='boolean'))return false;
  if(!state.synchronized||state.indeterminate)return state.indeterminate&&state.pendingActive===null;
  return e.continuous&&e.validity==='valid'&&e.condition!=='indeterminate'&&(state.pendingActive===null?state.active=== (e.condition==='abnormal'):state.pendingActive===(e.condition==='abnormal'));
}
export function validObservationMonoTransition(t,rule){
  if(!exactKeys(t,['transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','kind','inputId','operatorId','sequence','identity','point','processedTime','observationEvidence'])||!['transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','inputId'].every(key=>validId(t[key]))||!historyKinds.includes(t.kind)||!validTime(t.processedTime)||!monoIdentity(t.identity,rule)||t.identity.projectId!==t.projectId||t.identity.configRevision!==t.configRevision||!validObservationMonoEvidence(t.observationEvidence,t.identity,t.sequence)||rule&&(rule.timingPolicy!=='observationMonoV1'||t.ruleId!==rule.ruleId||t.ruleVersion!==rule.ruleVersion||t.projectId!==rule.projectId||t.configRevision!==rule.configRevision||t.pointId!==rule.pointId))return false;
  if(rule&&connectionRule(rule)?t.point!==null:t.point!==null&&(!validPoint(t.point,t.pointId)||rule&&(t.point.bindingId!==rule.bindingId||t.point.channelId!==rule.channelId)))return false;
  if(rule&&!connectionRule(rule)&&t.point===null&&!(t.kind==='acknowledged'&&t.observationEvidence.schemaVersion===2&&t.observationEvidence.validity==='unknown'&&t.observationEvidence.condition==='indeterminate'))return false;
  if(t.kind==='acknowledged')return validId(t.operatorId);
  const e=t.observationEvidence;if(t.operatorId!==''||!e.continuous||e.validity!=='valid'||e.condition!==(t.kind==='activated'?'abnormal':'normal'))return false;
  const delay=rule?(t.kind==='activated'?rule.activationDelayMillis:rule.recoveryDelayMillis):0;
  return !delay||e.completedOrigin!==null&&BigInt(e.monotonicNanos)-BigInt(e.completedOrigin.monotonicNanos)>=BigInt(delay)*1000000n;
}
export function validCalculatedAlarmEvidence(evidence,rule){
 return validCalculatedHistory(evidence,rule?.pointId||evidence?.pointId)&&evidence.sequence!=='18446744073709551615'&&(evidence.value===null||['singlePoint','int64','float64'].includes(evidence.value.kind))&&(!rule||evidence.projectId===rule.projectId&&evidence.configRevision===rule.configRevision&&evidence.definitionSha256===rule.definitionSha256&&[...evidence.dependencies].sort().join('\0')===[...rule.dependencies].sort().join('\0'));
}
export function validCalculatedAlarmState(state,rule){
 if(!exactKeys(state,['sourceKind','rowVersion','synchronized','active','acknowledged','indeterminate','occurrenceId','acknowledgedBy','acknowledgementId','acknowledgedTime','lastSequence','calculationEvidence'])||state.sourceKind!=='calculated'||!positiveVersion(state.rowVersion)||state.rowVersion==='18446744073709551615'||!validCalculatedAlarmEvidence(state.calculationEvidence,rule)||state.lastSequence!==state.calculationEvidence.sequence||!['synchronized','active','acknowledged','indeterminate'].every(key=>typeof state[key]==='boolean')||!validOccurrenceState({...state,pendingActive:null,pendingSince:null}))return false;
 if(!rule)return state.synchronized?!state.indeterminate:state.indeterminate;
 const evidence=state.calculationEvidence,condition=evidence.value===null?null:ordinaryCondition(rule,evidence,state.active);
 return state.synchronized?!state.indeterminate&&condition!==null&&state.active===condition:state.indeterminate;
}
export function validCalculatedAlarmTransition(t,rule){
 if(!exactKeys(t,['sourceKind','transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','kind','inputId','operatorId','sequence','processedTime','calculationEvidence'])||t.sourceKind!=='calculated'||!['transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','inputId'].every(key=>validId(t[key]))||!['activated','recovered','acknowledged'].includes(t.kind)||!validTime(t.processedTime)||!validCalculatedAlarmEvidence(t.calculationEvidence,rule)||t.sequence!==t.calculationEvidence.sequence||t.projectId!==t.calculationEvidence.projectId||t.pointId!==t.calculationEvidence.pointId||t.configRevision!==t.calculationEvidence.configRevision||rule&&(t.ruleId!==rule.ruleId||t.ruleVersion!==rule.ruleVersion))return false;
 if(t.kind==='acknowledged')return validId(t.operatorId);
 if(t.operatorId!==''||t.inputId!=='calculated-live'||t.calculationEvidence.value===null||instantNanos(t.processedTime)<instantNanos(t.calculationEvidence.calculatedAt))return false;
 return !rule||ordinaryCondition(rule,t.calculationEvidence,t.kind==='recovered')===(t.kind==='activated');
}
export function stateLabel(state) {
  const status = state.coverageEvidence ? `${state.active?'活动 · ':''}输入不可判定` : state.active ? '活动' : state.occurrenceId ? '已恢复' : '正常';
  const confirmation = state.occurrenceId ? (state.acknowledged ? '已确认' : '未确认') : '无待确认记录';
  return `${status} · ${confirmation}${state.shelvingActive?(state.shelving?.scope==='rule'?' · 规则检修抑制':' · 已搁置'):''}${!state.synchronized ? ' · 陈旧 / 待同步' : state.indeterminate ? ' · 判定不确定' : ''}`;
}
export function validateShelving(value){
  if(!value||typeof value!=='object'||Array.isArray(value)||Object.keys(value).sort().join(',')!==(value.scope==='rule'?'occurrenceId,operationId,operatorId,reason,scope,time,until':'occurrenceId,operationId,operatorId,reason,time,until'))return false;
  if(!['occurrenceId','operationId','operatorId'].every(key=>validId(value[key]))||typeof value.reason!=='string'||!value.reason.trim()||value.reason.length>512||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(value.reason)||!validTime(value.time)||!validTime(value.until))return false;
  const seconds=BigInt(value.until.seconds)-BigInt(value.time.seconds);
  return value.until.nanos===value.time.nanos&&seconds>=0n&&seconds<=86400n;
}
export function validConnectionEvidence(e,rule){
  const channel=e?.schemaVersion===2;
  if(!exactKeys(e,['schemaVersion','runtimeId','sessionEpoch','connected','observedTime','disconnectReason',...(channel?['channel']:[])])||(!channel&&e.schemaVersion!==1)
    ||!validId(e.runtimeId)||!positiveVersion(e.sessionEpoch)||e.sessionEpoch==='18446744073709551615'||typeof e.connected!=='boolean'||!validTime(e.observedTime))return false;
  if(rule&&(rule.kind==='channelConnectionLost')!==channel)return false;
  if(channel){
    if(!validChannelEvidence(e.channel,rule)||e.channel.sessionEpoch!==e.sessionEpoch||e.channel.sequence==='18446744073709551615')return false;
    const state=e.channel.channel.state;
    return state==='running'?e.connected&&e.disconnectReason==='':!e.connected&&e.disconnectReason===(state==='disconnected'?'transport_disconnected':'configuration_changed');
  }
  return e.connected?e.disconnectReason==='':['transport_disconnected','session_timeout','protocol_rejected','center_revoked','configuration_changed','session_replaced','service_stopped','center_processing_failed'].includes(e.disconnectReason);
}
export function validCoverageAlarmState(state,rule) {
  if(!rule||validateRule(rule).length||connectionRule(rule)||rule.sourceKind==='calculated'||!state||!validOccurrenceState(state)
    ||!positiveVersion(state.rowVersion)||state.rowVersion==='18446744073709551615'||state.synchronized!==false||state.indeterminate!==true
    ||state.pendingActive!==null||state.pendingSince!==null||!validVersion(state.lastSequence)||state.lastSequence==='18446744073709551615')return false;
  const evidence=state.coverageEvidence;
  const identityValid=identity=>exactKeys(identity,['projectId','nodeId','instanceId','configRevision','streamId'])
    &&Object.values(identity).every(validId)&&identity.projectId===rule.projectId&&identity.nodeId===rule.nodeId&&identity.configRevision===rule.configRevision;
  if(!exactKeys(evidence,['schemaVersion','identity','sessionEpoch','sequence','snapshotId','catalogSha256','pointIds'])||evidence.schemaVersion!==1
    ||!identityValid(evidence.identity)||!identityValid(state.identity)||!positiveVersion(evidence.sessionEpoch)
    ||evidence.sessionEpoch==='18446744073709551615'||!validVersion(evidence.sequence)||evidence.sequence==='18446744073709551615'
    ||!validId(evidence.snapshotId)||typeof evidence.catalogSha256!=='string'||!/^[0-9a-f]{64}$/.test(evidence.catalogSha256)
    ||!Array.isArray(evidence.pointIds)||!evidence.pointIds.length||evidence.pointIds.length>128
    ||evidence.pointIds.some((id,index)=>!validId(id)||(index>0&&id<=evidence.pointIds[index-1])))return false;
  const dependencies=new Set([rule.pointId,...(rule.inputs||[]).map(ref=>ref.pointId),...(rule.inhibition?[rule.inhibition.pointId]:[])]);
  if(evidence.pointIds.some(id=>!dependencies.has(id)))return false;
  const {coverageEvidence,...previous}=state;
  if(state.lastPoint===null)return !state.active&&!state.acknowledged&&!state.occurrenceId
    &&!Object.hasOwn(state,'composite')&&!Object.hasOwn(state,'observationEvidence')&&!Object.hasOwn(state,'connection')
    &&!Object.hasOwn(state,'calculationEvidence')&&(!state.shelving||validateShelving(state.shelving));
  if(!validPoint(state.lastPoint,rule.pointId)||state.lastPoint.bindingId!==rule.bindingId||state.lastPoint.channelId!==rule.channelId)return false;
  return validateState(previous,rule);
}
export function validateState(state,rule) {
  if(Object.hasOwn(state||{},'coverageEvidence'))return validCoverageAlarmState(state,rule);
  if(rule?.timingPolicy==='observationMonoV1')return validObservationMonoState(state,rule);
  if(Object.hasOwn(state||{},'observationEvidence'))return false;
  if(state?.sourceKind==='calculated'||rule?.sourceKind==='calculated')return (!rule||rule.sourceKind==='calculated')&&validCalculatedAlarmState(state,rule);
  if(Object.hasOwn(state||{},'calculationEvidence'))return false;
  if(rule?.kind==='crossPoint'){if(!state||!validOccurrenceState(state)||!positiveVersion(state.rowVersion))return false;const proof=compositeEvidence(state?.composite,rule,state?.identity,state?.lastSequence);if(!proof||!sameJson(state?.lastPoint,proof.anchor)||state.pendingActive!==null||state.pendingSince!==null||(!state.synchronized?!state.indeterminate:state.indeterminate!==(proof.condition===null)||proof.condition!==null&&state.active!==proof.condition))return false;}
  else if(Object.hasOwn(state||{},'composite'))return false;
  if(connectionRule(rule) && (!validConnectionEvidence(state?.connection,rule)||state.lastPoint!==null||state.lastSequence!==(state.connection.channel?.sequence||state.connection.sessionEpoch)||state.identity?.instanceId!==state.connection.runtimeId||state.identity?.streamId!==(state.connection.channel?'channel-connection':'node-connection')))return false;
  if(rule && !connectionRule(rule) && Object.hasOwn(state||{},'connection'))return false;
  return !!state && typeof state === 'object' && validVersion(state.rowVersion) && ['active','acknowledged','synchronized','indeterminate'].every(key=>typeof state[key] === 'boolean') && typeof state.occurrenceId === 'string' && (!Object.hasOwn(state,'shelving')||validateShelving(state.shelving)) && (!Object.hasOwn(state,'shelvingActive')||!!state.shelving&&typeof state.shelvingActive==='boolean');
}
export function filterCurrentAlarmStates(records,{activity='all',confirmation='all',certainty='all',severity='all'}={}) {
  if(!Array.isArray(records) || !['all','unclassified',...Object.keys(severityNames)].includes(severity) || [activity,confirmation,certainty].some(value=>!['all','true','false'].includes(value)))return [];
  return records.filter(({state,rule})=>(severity==='all'||(rule?.severity||'unclassified')===severity) && (activity==='all' || state?.active===(activity==='true'))
    && (confirmation==='all' || state?.acknowledged===(confirmation==='true'))
    && (certainty==='all' || Boolean(state?.synchronized && !state.indeterminate)===(certainty==='true')));
}
export const recoveryGapNames=Object.freeze({InitialBaselineMissing:'缺少初始基线',RuleVersionMissing:'原规则版本缺失',SourceChanged:'输入来源变化',OldGeneration:'旧来源代次',ReceiveTimeRegression:'接收时间倒退',InvalidBindingOrType:'绑定或类型无效',QualityIndeterminate:'质量不足以判定',IncompleteInputBoundary:'缺少完整恢复边界'});
const exactKeys=(object,names)=>!!object && typeof object==='object' && !Array.isArray(object) && Object.keys(object).length===names.length && Object.keys(object).every(key=>names.includes(key));
const signed64=value=>typeof value==='string' && /^(0|-?[1-9][0-9]{0,18})$/.test(value) && BigInt(value)>=-9223372036854775808n && BigInt(value)<=9223372036854775807n;
function validTime(value,source=false) {
  if(!exactKeys(value,source?['seconds','nanos','precision','trust']:['seconds','nanos']) || !signed64(value.seconds) || !Number.isInteger(value.nanos) || value.nanos<0 || value.nanos>=1000000000)return false;
  return !source || ['second','millisecond','microsecond','nanosecond','unknown'].includes(value.precision) && ['trusted','untrusted'].includes(value.trust) && (value.precision!=='second' || value.nanos===0) && (value.precision!=='millisecond' || value.nanos%1000000===0) && (value.precision!=='microsecond' || value.nanos%1000===0);
}
function validQuality(value) {
  return exactKeys(value,['validity','freshness','test','substituted','raw']) && ['good','suspect','bad'].includes(value.validity) && ['fresh','stale','unknown'].includes(value.freshness) && typeof value.test==='boolean' && typeof value.substituted==='boolean' && (value.raw===null || exactKeys(value.raw,['protocol','bits']) && validId(value.raw.protocol) && validVersion(value.raw.bits));
}
function validValue(value) {
  if(!value || typeof value!=='object')return false;
  if(value.kind==='decimal')return exactKeys(value,['kind','coefficient','scale']) && signed64(value.coefficient) && Number.isInteger(value.scale) && value.scale>=0 && value.scale<=18;
  if(value.kind==='enumeration')return exactKeys(value,['kind','code']) && typeof value.code==='string' && value.code.length>0 && value.code.length<=128;
  if(!exactKeys(value,['kind','value']))return false;
  switch(value.kind){
    case 'singlePoint':return typeof value.value==='boolean';
    case 'doublePoint':return ['intermediate','off','on','indeterminate'].includes(value.value);
    case 'int64':return signed64(value.value);
    case 'uint64':return validVersion(value.value);
    case 'float64':return typeof value.value==='number' && Number.isFinite(value.value);
    case 'text':return typeof value.value==='string' && value.value.length<=4096;
    default:return false;
  }
}
export function validateRecoveryRecord(record,projectId,pointId) {
  if(!exactKeys(record,['schemaVersion','recordId','projectId','nodeId','streamId','sequence','kind','rule','ruleId','ruleVersion','ruleFingerprint','configRevision','pointId','transition','gapCode','occurrenceId','event','processedTime','complete']) || record.schemaVersion!==1 || record.complete!==false || record.projectId!==projectId || record.pointId!==pointId || ['recordId','projectId','nodeId','streamId','configRevision','pointId'].some(key=>!validId(record[key])) || !validVersion(record.sequence) || record.sequence==='0' || !validTime(record.processedTime))return false;
  const event=record.event;
  if(!exactKeys(event,['eventId','eventKind','pointId','bindingId','channelId','sourceGeneration','sequence','sourceEventId','sourceSequence','effectiveConfigRevision','origin','value','quality','sourceTime','receivedTime']) || event.eventKind!=='pointTransition' || ['eventId','pointId','bindingId','channelId','effectiveConfigRevision'].some(key=>!validId(event[key])) || event.pointId!==pointId || event.sequence!==record.sequence || event.effectiveConfigRevision!==record.configRevision || !validVersion(event.sourceGeneration) || event.sourceGeneration==='0' || !(event.sourceEventId===null || typeof event.sourceEventId==='string' && event.sourceEventId.length>0 && event.sourceEventId.length<=256) || !(event.sourceSequence===null || validVersion(event.sourceSequence)) || !['live','replay'].includes(event.origin) || !validValue(event.value) || !validQuality(event.quality) || !(event.sourceTime===null || validTime(event.sourceTime,true)) || !validTime(event.receivedTime))return false;
  if(record.rule===null){
    if(record.ruleId!=='' || record.ruleVersion!=='' || record.ruleFingerprint!=='' || record.kind!=='gap' || record.gapCode!=='RuleVersionMissing')return false;
  }else if(validateRule(record.rule).length || record.rule.projectId!==projectId || record.rule.nodeId!==record.nodeId || record.rule.pointId!==pointId || record.rule.configRevision!==record.configRevision || record.rule.ruleId!==record.ruleId || record.rule.ruleVersion!==record.ruleVersion || typeof record.ruleFingerprint!=='string' || !/^[0-9a-f]{64}$/.test(record.ruleFingerprint))return false;
  return record.kind==='transition' ? record.rule!==null && ['activated','recovered'].includes(record.transition) && record.gapCode===null && validId(record.occurrenceId) : record.kind==='gap' && record.transition===null && Object.hasOwn(recoveryGapNames,record.gapCode) && record.occurrenceId==='';
}
export function recoveryLabel(record) {
  return record.kind==='gap' ? `缺口：${recoveryGapNames[record.gapCode] || record.gapCode}` : record.transition==='activated' ? '历史激活' : '历史恢复';
}
export const anchorInputNames=Object.freeze({pending:'输入尚未持久到边界',covered:'声明的 SOE 输入已保留',gap:'声明的 SOE 输入存在缺口'});
function validAnchorObservationCursor(anchor){
  const cursor=anchor.observationCursor,context=cursor?.context;
  if(!validId(anchor.observationBoundaryId)||!exactKeys(cursor,['streamId','context','nextSequence','lastStoreSequence','storeThroughSequence','monotonicNanos'])||!validId(cursor.streamId)||!exactKeys(context,['projectId','nodeId','configRevision','captureId','monotonicEpoch'])||Object.values(context).some(value=>!validId(value)))return false;
  if(!['projectId','nodeId','configRevision','captureId'].every(key=>context[key]===anchor[key]))return false;
  return ['nextSequence','lastStoreSequence','storeThroughSequence','monotonicNanos'].every(key=>validVersion(cursor[key]))&&cursor.nextSequence!=='0'&&cursor.storeThroughSequence===cursor.lastStoreSequence;
}
export function validateRecoveryAnchor(item,projectId,pointId) {
  if(!exactKeys(item,['ordinal','anchor','point','ruleFingerprints','receivedNextSequence','consumerNextSequence','inputStatus']) || !validVersion(item.ordinal) || item.ordinal==='0' || !validVersion(item.receivedNextSequence) || item.receivedNextSequence==='0' || !validVersion(item.consumerNextSequence) || item.consumerNextSequence==='0' || BigInt(item.consumerNextSequence)>BigInt(item.receivedNextSequence) || !Object.hasOwn(anchorInputNames,item.inputStatus))return false;
  const anchor=item.anchor;
  const coverage=anchor?.schemaVersion===3;
  const mono=anchor?.schemaVersion===2||coverage&&Object.hasOwn(anchor,'observationCursor');
  if(!exactKeys(anchor,['protocolVersion','schemaVersion','messageType','anchorId','projectId','nodeId','instanceId','configRevision','sessionEpoch','pointStreamId','snapshotId','pointNextSequence','snapshotChunksSha256','eventStreamId','eventReplayFrom','eventNextSequence','captureId','coverage',...(mono?['observationCursor','observationBoundaryId']:[]),...(coverage?['catalogSha256']:[])]) || anchor.protocolVersion!=='1' || ![1,2,3].includes(anchor.schemaVersion) || anchor.messageType!=='AlarmRecoveryAnchor' || anchor.coverage!=='soeOnly' || anchor.projectId!==projectId || ['anchorId','projectId','nodeId','instanceId','configRevision','pointStreamId','snapshotId','eventStreamId','captureId'].some(key=>!validId(anchor[key])) || ['sessionEpoch','pointNextSequence','eventReplayFrom','eventNextSequence'].some(key=>!validVersion(anchor[key]) || anchor[key]==='0') || anchor.pointNextSequence==='18446744073709551615' || anchor.eventNextSequence==='18446744073709551615' || BigInt(anchor.eventNextSequence)<BigInt(anchor.eventReplayFrom) || BigInt(anchor.eventNextSequence)-BigInt(anchor.eventReplayFrom)>10000n || typeof anchor.snapshotChunksSha256!=='string' || !/^[0-9a-f]{64}$/.test(anchor.snapshotChunksSha256) || mono&&!validAnchorObservationCursor(anchor) || coverage&&(typeof anchor.catalogSha256!=='string'||!/^[0-9a-f]{64}$/.test(anchor.catalogSha256)))return false;
  const point=item.point;
  if(!exactKeys(point,['pointId','bindingId','channelId','sourceGeneration','value','quality','sourceTime','receivedTime']) || point.pointId!==pointId || ['pointId','bindingId','channelId'].some(key=>!validId(point[key])) || !validVersion(point.sourceGeneration) || point.sourceGeneration==='0' || !validValue(point.value) || !validQuality(point.quality) || !(point.sourceTime===null || validTime(point.sourceTime,true)) || !validTime(point.receivedTime))return false;
  if(!Array.isArray(item.ruleFingerprints) || item.ruleFingerprints.length>maximumAlarmRules || item.ruleFingerprints.some(rule=>!exactKeys(rule,['ruleId','ruleVersion','sha256']) || !validId(rule.ruleId) || !validId(rule.ruleVersion) || typeof rule.sha256!=='string' || !/^[0-9a-f]{64}$/.test(rule.sha256)) || new Set(item.ruleFingerprints.map(rule=>rule.ruleId)).size!==item.ruleFingerprints.length)return false;
  return item.inputStatus==='covered' ? BigInt(item.receivedNextSequence)>=BigInt(anchor.eventNextSequence) : item.inputStatus==='pending' ? BigInt(item.receivedNextSequence)>=BigInt(anchor.eventReplayFrom) && BigInt(item.receivedNextSequence)<BigInt(anchor.eventNextSequence) : BigInt(item.receivedNextSequence)<BigInt(anchor.eventReplayFrom);
}
export const replayConditionNames=Object.freeze({normal:'正常',abnormal:'异常',indeterminate:'不确定',unsupported:'资料不足，无法重算'});
export const replayComparisonNames=Object.freeze({match:'一致',mismatch:'不一致',indeterminate:'无法确定',unsupported:'资料不足，无法核对'});
export const replayGapNames=Object.freeze({SoeOnlyCoverage:'SOE 专用输入，普通值和品质变化覆盖不足',DelayStateMissing:'延时计时状态缺失',HysteresisStateMissing:'回差状态缺失',BaselineIndeterminate:'起始快照无法判定',QualityIndeterminate:'质量不足以判定',SourceChanged:'来源代次变化',OldGeneration:'旧来源代次',ReceiveTimeRegression:'接收时间倒退',InvalidBindingOrType:'绑定或类型无效',RevisionChanged:'输入修订变化',SequenceGap:'输入序号缺口',InvalidEvent:'输入证据无效',DuplicateEventId:'输入身份重复',EndEvidenceMismatch:'候选与终点证据不一致',EndConditionIndeterminate:'终点条件无法判定'});
export const checkpointReplayGapNames=Object.freeze({...replayGapNames,DelayInputCoverageMissing:'延时过程的普通输入覆盖不足',StateCheckpointMissing:'原边界缺少规则状态检查点',AcknowledgementEvidenceChanged:'起止人工确认证据发生变化'});
const hash=value=>typeof value==='string' && /^[0-9a-f]{64}$/.test(value);
const positiveVersion=value=>validVersion(value) && value!=='0';
function validPoint(point,pointId) {
  return exactKeys(point,['pointId','bindingId','channelId','sourceGeneration','value','quality','sourceTime','receivedTime']) && point.pointId===pointId && ['pointId','bindingId','channelId'].every(key=>validId(point[key])) && positiveVersion(point.sourceGeneration) && validValue(point.value) && validQuality(point.quality) && (point.sourceTime===null || validTime(point.sourceTime,true)) && validTime(point.receivedTime);
}
const historyKinds=['activated','recovered','acknowledged'];
const instantNanos=value=>BigInt(value.seconds)*1000000000n+BigInt(value.nanos);
export function normalizeAlarmHistoryQuery(input) {
  const names=['pointId','from','through','timeBasis','configRevision','ruleId','transitionKind','afterOrdinal','limit'];
  if(!input || typeof input!=='object' || Array.isArray(input) || Object.keys(input).some(key=>!names.includes(key)))return null;
  const query={pointId:input.pointId,from:input.from,through:input.through,timeBasis:input.timeBasis ?? 'processed',configRevision:input.configRevision ?? null,ruleId:input.ruleId ?? null,transitionKind:input.transitionKind ?? null,afterOrdinal:input.afterOrdinal ?? '0',limit:input.limit ?? 100};
  if(!validId(query.pointId) || !validTime(query.from) || !validTime(query.through) || !['processed','received'].includes(query.timeBasis) || [query.configRevision,query.ruleId].some(value=>value!==null && !validId(value)) || query.transitionKind!==null && !historyKinds.includes(query.transitionKind) || !validVersion(query.afterOrdinal) || query.afterOrdinal==='18446744073709551615' || !Number.isInteger(query.limit) || query.limit<1 || query.limit>100)return null;
  const duration=instantNanos(query.through)-instantNanos(query.from);
  return duration>0n && duration<=2678400000000000n?query:null;
}
function validHistoryTransition(item,query,projectId) {
  if(!exactKeys(item,['ordinal','rule','transition']) || !positiveVersion(item.ordinal) || item.ordinal==='18446744073709551615' || validateRule(item.rule).length || item.rule.projectId!==projectId || item.rule.pointId!==query.pointId || query.configRevision!==null && item.rule.configRevision!==query.configRevision || query.ruleId!==null && item.rule.ruleId!==query.ruleId)return false;
  const rule=item.rule,transition=item.transition,connection=connectionRule(rule),cross=rule.kind==='crossPoint';
  if(rule.timingPolicy==='observationMonoV1'){if(!validObservationMonoTransition(transition,rule)||query.transitionKind!==null&&transition.kind!==query.transitionKind)return false;const at=query.timeBasis==='processed'?transition.processedTime:transition.point?.receivedTime;if(!at)return false;const nanos=instantNanos(at);return nanos>=instantNanos(query.from)&&nanos<instantNanos(query.through);}
  if(rule.sourceKind==='calculated'){if(!validCalculatedAlarmTransition(transition,rule)||query.transitionKind!==null&&transition.kind!==query.transitionKind)return false;const at=instantNanos(query.timeBasis==='processed'?transition.processedTime:transition.calculationEvidence.calculatedAt);return at>=instantNanos(query.from)&&at<instantNanos(query.through);}
  if(!exactKeys(transition,['transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','kind','inputId','operatorId','sequence','identity','point','processedTime',...(connection?['connection']:[]),...(cross?['composite']:[])]) || ['transitionId','occurrenceId','inputId'].some(key=>!validId(transition[key])) || transition.projectId!==projectId || transition.ruleId!==rule.ruleId || transition.ruleVersion!==rule.ruleVersion || transition.configRevision!==rule.configRevision || transition.pointId!==query.pointId || !historyKinds.includes(transition.kind) || query.transitionKind!==null && transition.kind!==query.transitionKind || !validVersion(transition.sequence) || transition.sequence==='18446744073709551615' || !validTime(transition.processedTime) || (connection?transition.point!==null||!validConnectionEvidence(transition.connection,rule):!validPoint(transition.point,query.pointId)||transition.point.bindingId!==rule.bindingId||transition.point.channelId!==rule.channelId))return false;
  const identity=transition.identity;
  if(!exactKeys(identity,['projectId','nodeId','instanceId','configRevision','streamId']) || ['projectId','nodeId','instanceId','configRevision','streamId'].some(key=>!validId(identity[key])) || identity.projectId!==projectId || identity.nodeId!==rule.nodeId || identity.configRevision!==rule.configRevision || (transition.kind==='acknowledged'?!validId(transition.operatorId):transition.operatorId!==''))return false;
  if(connection){
    const e=transition.connection;
    if(identity.instanceId!==e.runtimeId||identity.streamId!==(e.channel?'channel-connection':'node-connection')||transition.sequence!==(e.channel?.sequence||e.sessionEpoch))return false;
    if(transition.kind==='activated' && (e.connected||!['transport_disconnected','protocol_rejected','session_timeout'].includes(e.disconnectReason)||transition.inputId!==(e.channel?'channel-connection-delay':'node-connection-delay')||instantNanos(transition.processedTime)-instantNanos(e.observedTime)<BigInt(rule.activationDelayMillis)*1000000n))return false;
    if(transition.kind==='recovered' && (!e.connected||transition.inputId!==(e.channel?'channel-connection':'node-connection')))return false;
    const at=instantNanos(query.timeBasis==='processed'?transition.processedTime:e.observedTime);
    return at>=instantNanos(query.from)&&at<instantNanos(query.through);
  }
  if(cross){
    const proof=compositeEvidence(transition.composite,rule,identity,transition.sequence);
    if(!proof||!sameJson(transition.point,proof.anchor))return false;
    if(transition.kind!=='acknowledged'&&(!['cross-point-live','cross-point-elapsed'].includes(transition.inputId)||proof.condition===null||proof.condition!==(transition.kind==='activated')||instantNanos(transition.processedTime)<instantNanos(proof.received)))return false;
    const at=instantNanos(query.timeBasis==='processed'?transition.processedTime:proof.received);return at>=instantNanos(query.from)&&at<instantNanos(query.through);
  }
  const value=transition.point.value,quality=transition.point.quality;
  if(transition.kind!=='acknowledged'){
    const abnormalQuality=quality.validity!=='good' || quality.freshness!=='fresh' || quality.test || quality.substituted;
    let abnormal;
    if(rule.kind==='qualityAbnormal')abnormal=abnormalQuality;
    else {
      if(abnormalQuality)return false;
  if(rule.kind==='compound'){
        if(value.kind!==(integerKind(rule.conditions[0].kind)?'int64':'float64'))return false;
        const results=rule.conditions.map(item=>{
          const high=['analogHigh','integerHigh'].includes(item.kind),recovery=transition.kind==='recovered'&&item.hysteresis>0;
          const boundary=recovery?(high?item.threshold-item.hysteresis:item.threshold+item.hysteresis):item.threshold;
          const comparison=integerKind(item.kind)?compareIntegerBoundary(value.value,boundary):value.value<boundary?-1:value.value>boundary?1:0;
          return high?(recovery?comparison>0:comparison>=0):(recovery?comparison<0:comparison<=0);
        });
        abnormal=rule.combination==='all'?results.every(Boolean):results.some(Boolean);
      }
      else if(rule.kind==='heartbeatTimeout'){
        if(value.kind!=='singlePoint')return false;
        abnormal=transition.kind==='activated';
        if(abnormal ? transition.inputId!=='alarm-heartbeat-timeout' || instantNanos(transition.processedTime)-instantNanos(transition.point.receivedTime)<BigInt(rule.activationDelayMillis)*1000000n : transition.inputId==='alarm-heartbeat-timeout')return false;
      }
      else if(rule.kind==='booleanEquals'){if(value.kind!=='singlePoint')return false;abnormal=value.value===rule.booleanValue;}
      else if(rule.kind==='doublePointEquals'){if(value.kind!=='doublePoint' || !['on','off'].includes(value.value))return false;abnormal=value.value===rule.doublePointValue;}
      else if(integerKind(rule.kind)){
        if(value.kind!=='int64')return false;
        const high=rule.kind==='integerHigh',recovery=transition.kind==='recovered'&&rule.hysteresis>0;
        const boundary=recovery?(high?rule.threshold-rule.hysteresis:rule.threshold+rule.hysteresis):rule.threshold;
        const compare=compareIntegerBoundary(value.value,boundary);
        abnormal=high?(recovery?compare>0:compare>=0):(recovery?compare<0:compare<=0);
      }
      else {
        if(value.kind!=='float64')return false;
        const active=transition.kind==='recovered';
        abnormal=rule.kind==='analogHigh' ? active && rule.hysteresis>0?value.value>rule.threshold-rule.hysteresis:value.value>=rule.threshold : active && rule.hysteresis>0?value.value<rule.threshold+rule.hysteresis:value.value<=rule.threshold;
      }
    }
    if(abnormal!==(transition.kind==='activated'))return false;
  }
  const at=instantNanos(query.timeBasis==='processed'?transition.processedTime:transition.point.receivedTime);
  return at>=instantNanos(query.from) && at<instantNanos(query.through);
}
export function validateAlarmHistoryPage(body,projectId,input) {
  const query=normalizeAlarmHistoryQuery(input);
  if(!query || !validId(projectId) || !exactKeys(body,['schemaVersion','projectId','pointId','filters','events','scannedCount','scannedThroughOrdinal','nextAfterOrdinal','ordering']) || body.schemaVersion!==1 || body.projectId!==projectId || body.pointId!==query.pointId || body.ordering!=='ordinal' || !exactKeys(body.filters,['from','through','timeBasis','configRevision','ruleId','transitionKind','afterOrdinal','limit']))return false;
  const {pointId,...filters}=query;
  if(!sameJson(body.filters,filters) || !Array.isArray(body.events) || body.events.length>query.limit || !Number.isInteger(body.scannedCount) || body.scannedCount<body.events.length || body.scannedCount>256 || !validVersion(body.scannedThroughOrdinal) || body.scannedThroughOrdinal==='18446744073709551615')return false;
  const after=BigInt(query.afterOrdinal),through=BigInt(body.scannedThroughOrdinal);
  if(body.scannedCount===0 ? through!==after || body.events.length!==0 || body.nextAfterOrdinal!==null : through<=after || BigInt(body.scannedCount)>through-after)return false;
  if(body.nextAfterOrdinal!==null && (!validVersion(body.nextAfterOrdinal) || body.nextAfterOrdinal!==body.scannedThroughOrdinal || through<=after))return false;
  let previous=after;const ids=new Set();
  for(const item of body.events){
    if(!validHistoryTransition(item,query,projectId) || BigInt(item.ordinal)<=previous || BigInt(item.ordinal)>through || ids.has(item.transition.transitionId))return false;
    previous=BigInt(item.ordinal);ids.add(item.transition.transitionId);
  }
  return true;
}
export function validateAlarmHistorySnapshot(body,projectId,input) {
  const query=normalizeAlarmHistoryQuery(input);
  if(!query || query.afterOrdinal!=='0' || query.limit!==100 || !exactKeys(body,['schemaVersion','projectId','pointId','consistency','complete','recordCount','scannedCount','pages']) || body.schemaVersion!==2 || body.projectId!==projectId || body.pointId!==query.pointId || body.consistency!=='databaseSnapshot' || body.complete!==true || !Array.isArray(body.pages) || !body.pages.length || body.pages.length>64)return false;
  let afterOrdinal='0',records=0,scanned=0;const ids=new Set();
  for(let index=0;index<body.pages.length;index++) {
    const page=body.pages[index];
    if(!validateAlarmHistoryPage(page,projectId,{...query,afterOrdinal}) || (page.nextAfterOrdinal!==null)!==(index+1<body.pages.length))return false;
    for(const item of page.events){if(ids.has(item.transition.transitionId))return false;ids.add(item.transition.transitionId);}
    records+=page.events.length;scanned+=page.scannedCount;afterOrdinal=page.nextAfterOrdinal;
  }
  return body.recordCount===records && body.scannedCount===scanned && new TextEncoder().encode(JSON.stringify(body)).length<=16*1024*1024;
}
function validReplayEvent(event,pointId,revisionId) {
  return exactKeys(event,['eventId','eventKind','pointId','bindingId','channelId','sourceGeneration','sequence','sourceEventId','sourceSequence','effectiveConfigRevision','origin','value','quality','sourceTime','receivedTime']) && event.eventKind==='pointTransition' && ['eventId','pointId','bindingId','channelId','effectiveConfigRevision'].every(key=>validId(event[key])) && event.pointId===pointId && event.effectiveConfigRevision===revisionId && positiveVersion(event.sourceGeneration) && positiveVersion(event.sequence) && (event.sourceEventId===null || typeof event.sourceEventId==='string' && event.sourceEventId.length>0 && event.sourceEventId.length<=256) && (event.sourceSequence===null || validVersion(event.sourceSequence)) && ['live','replay'].includes(event.origin) && validValue(event.value) && validQuality(event.quality) && (event.sourceTime===null || validTime(event.sourceTime,true)) && validTime(event.receivedTime);
}
export function compatibleReplayAnchors(start,end) {
  if(!start || !end || !positiveVersion(start.ordinal) || !positiveVersion(end.ordinal) || BigInt(start.ordinal)>=BigInt(end.ordinal))return false;
  return ['projectId','nodeId','configRevision','eventStreamId','captureId'].every(key=>start.anchor[key]===end.anchor[key]) && start.point.pointId===end.point.pointId && start.point.bindingId===end.point.bindingId && start.point.channelId===end.point.channelId && BigInt(start.anchor.eventNextSequence)<=BigInt(end.anchor.eventNextSequence) && start.ruleFingerprints.length===end.ruleFingerprints.length && start.ruleFingerprints.every(rule=>end.ruleFingerprints.some(other=>rule.ruleId===other.ruleId && rule.ruleVersion===other.ruleVersion && rule.sha256===other.sha256));
}
export function validateAnchorReplayReport(report,projectId,pointId,startOrdinal,endOrdinal) {
  const names=['schemaVersion','projectId','pointId','nodeId','configRevision','eventStreamId','captureId','start','end','coverage','complete','installable','checkedNextSequence','pointInputCount','pointComparison','rules','transitions','gaps','processedTime'];
  if(!exactKeys(report,names) || report.schemaVersion!==1 || report.projectId!==projectId || report.pointId!==pointId || ['projectId','pointId','nodeId','configRevision','eventStreamId','captureId'].some(key=>!validId(report[key])) || report.coverage!=='soeOnly' || report.complete!==false || report.installable!==false || !positiveVersion(report.checkedNextSequence) || !Number.isInteger(report.pointInputCount) || report.pointInputCount<0 || report.pointInputCount>1000 || !validTime(report.processedTime))return false;
  for(const endpoint of [report.start,report.end])if(!exactKeys(endpoint,['ordinal','anchorId','snapshotId','eventNextSequence','point']) || !positiveVersion(endpoint.ordinal) || !validId(endpoint.anchorId) || !validId(endpoint.snapshotId) || !positiveVersion(endpoint.eventNextSequence) || !validPoint(endpoint.point,pointId))return false;
  if(report.start.ordinal!==startOrdinal || report.end.ordinal!==endOrdinal || BigInt(startOrdinal)>=BigInt(endOrdinal) || report.start.anchorId===report.end.anchorId || BigInt(report.start.eventNextSequence)>BigInt(report.end.eventNextSequence) || report.start.point.bindingId!==report.end.point.bindingId || report.start.point.channelId!==report.end.point.channelId || BigInt(report.checkedNextSequence)<BigInt(report.start.eventNextSequence) || BigInt(report.checkedNextSequence)>BigInt(report.end.eventNextSequence))return false;
  const pointComparison=report.pointComparison;
  if(!exactKeys(pointComparison,['comparison','candidate']) || !['match','mismatch','indeterminate'].includes(pointComparison.comparison) || !(pointComparison.candidate===null || validPoint(pointComparison.candidate,pointId) && pointComparison.candidate.bindingId===report.start.point.bindingId && pointComparison.candidate.channelId===report.start.point.channelId) || pointComparison.comparison!=='indeterminate' && pointComparison.candidate===null)return false;
  if(!Array.isArray(report.rules) || report.rules.length>maximumAlarmRules || !Array.isArray(report.transitions) || report.transitions.length>4096 || !Array.isArray(report.gaps) || report.gaps.length>4096)return false;
  const rules=new Map();
  for(const item of report.rules){
    if(!exactKeys(item,['rule','ruleId','ruleVersion','sha256','baselineCondition','candidateCondition','endCondition','comparison']) || validateRule(item.rule).length || item.rule.projectId!==projectId || item.rule.pointId!==pointId || item.rule.nodeId!==report.nodeId || item.rule.configRevision!==report.configRevision || item.rule.bindingId!==report.start.point.bindingId || item.rule.channelId!==report.start.point.channelId || item.rule.ruleId!==item.ruleId || item.rule.ruleVersion!==item.ruleVersion || !hash(item.sha256) || ['baselineCondition','candidateCondition','endCondition'].some(key=>!Object.hasOwn(replayConditionNames,item[key])) || !Object.hasOwn(replayComparisonNames,item.comparison) || rules.has(item.ruleId))return false;
    rules.set(item.ruleId,item);
  }
  const ids=new Set(),eventIds=new Set();let previous=BigInt(report.start.eventNextSequence);
  for(const transition of report.transitions){
    if(!exactKeys(transition,['recordId','occurrenceId','occurrenceOrigin','ruleId','ruleVersion','ruleFingerprint','transition','event']) || !hash(transition.recordId) || !hash(transition.occurrenceId) || !['snapshot','event'].includes(transition.occurrenceOrigin) || !['activated','recovered'].includes(transition.transition) || !validReplayEvent(transition.event,pointId,report.configRevision) || ids.has(transition.recordId))return false;
    const original=rules.get(transition.ruleId),sequence=BigInt(transition.event.sequence);
    if(!original || original.ruleVersion!==transition.ruleVersion || original.sha256!==transition.ruleFingerprint || transition.event.bindingId!==original.rule.bindingId || transition.event.channelId!==original.rule.channelId || sequence<previous || sequence>=BigInt(report.end.eventNextSequence) || transition.transition==='activated' && transition.occurrenceOrigin!=='event')return false;
    previous=sequence;ids.add(transition.recordId);eventIds.add(transition.event.eventId);
  }
  if(eventIds.size>report.pointInputCount)return false;
  for(const gap of report.gaps)if(!exactKeys(gap,['code','ruleId','fromSequence','toSequence']) || !validId(gap.code) || gap.ruleId!=='' && !rules.has(gap.ruleId) || !positiveVersion(gap.fromSequence) || !positiveVersion(gap.toSequence) || BigInt(gap.fromSequence)>BigInt(gap.toSequence) || BigInt(gap.fromSequence)<BigInt(report.start.eventNextSequence) || BigInt(gap.toSequence)>BigInt(report.end.eventNextSequence))return false;
  return new TextEncoder().encode(JSON.stringify(report)).length<=4*1024*1024;
}
const canonical=value=>Array.isArray(value)?value.map(canonical):value && typeof value==='object'?Object.fromEntries(Object.keys(value).sort().map(key=>[key,canonical(value[key])])):value;
const sameJson=(a,b)=>JSON.stringify(canonical(a))===JSON.stringify(canonical(b));
function validOccurrenceState(state) {
  if(typeof state.active!=='boolean' || typeof state.indeterminate!=='boolean' || typeof state.acknowledged!=='boolean' || !(state.occurrenceId==='' || validId(state.occurrenceId)) || state.active && !state.occurrenceId || !(state.pendingActive===null || typeof state.pendingActive==='boolean') || !(state.pendingSince===null || validTime(state.pendingSince)) || (state.pendingActive===null)!==(state.pendingSince===null))return false;
  return state.acknowledged ? !!state.occurrenceId && validId(state.acknowledgedBy) && validId(state.acknowledgementId) && validTime(state.acknowledgedTime) : state.acknowledgedBy==='' && state.acknowledgementId==='' && state.acknowledgedTime===null;
}
function validArchivedCheckpoint(checkpoint,report,endpoint) {
  if(checkpoint===null)return true;
  if(!endpoint || !validPoint(endpoint.point,report.pointId))return false;
  if(!exactKeys(checkpoint,['checkpointId','capturedTime','provenance','state']) || !hash(checkpoint.checkpointId) || !validTime(checkpoint.capturedTime) || checkpoint.provenance!=='postBoundary')return false;
  const state=checkpoint.state;
  if(!exactKeys(state,['rowVersion','synchronized','active','acknowledged','indeterminate','occurrenceId','acknowledgedBy','acknowledgementId','acknowledgedTime','identity','lastSequence','lastPoint','pendingActive','pendingSince']) || !positiveVersion(state.rowVersion) || state.synchronized!==true || !validVersion(state.lastSequence) || !validOccurrenceState(state) || !validPoint(state.lastPoint,report.pointId) || !sameJson(state.lastPoint,endpoint.point))return false;
  return exactKeys(state.identity,['projectId','nodeId','instanceId','configRevision','streamId']) && Object.values(state.identity).every(validId) && state.identity.projectId===report.projectId && state.identity.nodeId===report.nodeId && state.identity.configRevision===report.configRevision;
}
export function validateCheckpointReplayReport(report,projectId,pointId,startOrdinal,endOrdinal) {
  if(!report || report.schemaVersion!==2 || !Array.isArray(report.rules) || !Array.isArray(report.transitions))return false;
  if(report.transitions.some(value=>!value || typeof value!=='object' || Array.isArray(value)))return false;
  const originalRules=['rule','ruleId','ruleVersion','sha256','baselineCondition','candidateCondition','endCondition','comparison'];
  for(const result of report.rules){
    if(!exactKeys(result,[...originalRules,'startCheckpoint','endCheckpoint','candidateState']) || !validArchivedCheckpoint(result.startCheckpoint,report,report.start) || !validArchivedCheckpoint(result.endCheckpoint,report,report.end) || !(result.candidateState===null || exactKeys(result.candidateState,['active','indeterminate','occurrenceId','acknowledged','acknowledgedBy','acknowledgementId','acknowledgedTime','pendingActive','pendingSince']) && validOccurrenceState(result.candidateState)) || !result.startCheckpoint && result.candidateState!==null)return false;
  }
  for(const transition of report.transitions){
    if(!['snapshot','checkpoint','event'].includes(transition.occurrenceOrigin))return false;
    if(transition.occurrenceOrigin==='checkpoint'){
      const original=report.rules.find(result=>result.ruleId===transition.ruleId);
      if(!validId(transition.occurrenceId) || !original?.startCheckpoint || !original.startCheckpoint.state.active || transition.occurrenceId!==original.startCheckpoint.state.occurrenceId || transition.transition!=='recovered')return false;
    }else if(!hash(transition.occurrenceId))return false;
  }
  // V1 validates shared evidence without loosening its hashed occurrence IDs.
  // Real checkpoint occurrences are separately bound to the archived state above.
  const projection={...report,schemaVersion:1,rules:report.rules.map(result=>Object.fromEntries(originalRules.map(key=>[key,result[key]]))),transitions:report.transitions.map(transition=>({...transition,occurrenceOrigin:transition.occurrenceOrigin==='checkpoint'?'snapshot':transition.occurrenceOrigin,occurrenceId:transition.occurrenceOrigin==='checkpoint'?'0'.repeat(64):transition.occurrenceId}))};
  if(!validateAnchorReplayReport(projection,projectId,pointId,startOrdinal,endOrdinal))return false;
  return new TextEncoder().encode(JSON.stringify(report)).length<=4*1024*1024;
}

export function withCompound(rule,integer=false){
 const prefix=integer?'integer':'analog';
 const next=normalizeRuleVersion({...rule,schemaVersion:rule.inhibition?7:5,kind:'compound',severity:rule.severity||'warning',guidance:rule.guidance||'',threshold:0,hysteresis:0,combination:'any',conditions:[{kind:prefix+'Low',threshold:0,hysteresis:0},{kind:prefix+'High',threshold:100,hysteresis:0}]});delete next.inputs;return next;
}
export function sameAlarmRule(left,right){
 return !validateRule(left).length&&!validateRule(right).length&&Object.keys(left).every(key=>key==='dependencies'?left.dependencies.length===right.dependencies.length&&[...left.dependencies].sort().every((id,i)=>id===[...right.dependencies].sort()[i]):key==='conditions'?
   left.conditions.length===right.conditions.length&&left.conditions.every((item,i)=>['kind','threshold','hysteresis'].every(field=>item[field]===right.conditions[i][field])):key==='inputs'?left.inputs.length===right.inputs.length&&left.inputs.every((ref,i)=>['ruleId','pointId','bindingId','channelId'].every(field=>ref[field]===right.inputs[i][field])):key==='inhibition'?['ruleId','pointId','bindingId','channelId'].every(field=>left.inhibition[field]===right.inhibition[field]):left[key]===right[key]);
}

export function withInhibition(rule,source){
 const next={...rule};
 if(source&&!sameAlarmTimingPolicy(rule,source))return rule;
 if(source){next.inhibition=Object.fromEntries(['ruleId','pointId','bindingId','channelId'].map(key=>[key,source[key]]));next.severity=next.severity||'warning';next.guidance=next.guidance||'';}
 else delete next.inhibition;
 return normalizeRuleVersion(next);
}
export function validInhibitionRecord(record){
 return record.rule.inhibition?['allowed','suppressed','unknown'].includes(record.inhibitionStatus):!Object.hasOwn(record,'inhibitionStatus');
}
export function inhibitionLabel(record){
 if(!record.rule.inhibition)return '';
 return ({allowed:'条件已核验，当前放行',suppressed:'条件抑制中',unknown:'抑制条件待核验，阻断提醒与自动动作'})[record.inhibitionStatus]||'抑制条件待核验，阻断提醒与自动动作';
}

export const ordinaryCombinationSource=rule=>rule.sourceKind!=='calculated'&&!rule.inhibition&&!['crossPoint','heartbeatTimeout','nodeConnectionLost','channelConnectionLost','qualityAbnormal'].includes(rule.kind);
function ordinaryCondition(rule,point,active){
 const q=point.quality,value=point.value;
 if(q.validity!=='good'||q.freshness!=='fresh'||q.test||q.substituted)return null;
 if(rule.kind==='booleanEquals')return value.kind==='singlePoint'?value.value===rule.booleanValue:null;
 if(rule.kind==='doublePointEquals')return value.kind==='doublePoint'&&['on','off'].includes(value.value)?value.value===rule.doublePointValue:null;
 if(rule.kind==='compound'){
  const results=rule.conditions.map(item=>ordinaryCondition({...rule,...item,kind:item.kind},point,active));
  return results.includes(null)?null:rule.combination==='all'?results.every(Boolean):results.some(Boolean);
 }
 if(!numericKind(rule.kind)||value.kind!==(integerKind(rule.kind)?'int64':'float64'))return null;
 const high=['analogHigh','integerHigh'].includes(rule.kind),recovery=active&&rule.hysteresis>0,boundary=recovery?(high?rule.threshold-rule.hysteresis:rule.threshold+rule.hysteresis):rule.threshold;
 const comparison=integerKind(rule.kind)?compareIntegerBoundary(value.value,boundary):value.value<boundary?-1:value.value>boundary?1:0;
 return high?(recovery?comparison>0:comparison>=0):(recovery?comparison<0:comparison<=0);
}
export function compositeEvidence(e,rule,identity,sequence){
 if(!exactKeys(e,['schemaVersion','triggerRuleId','inputs'])||e.schemaVersion!==1||!Array.isArray(e.inputs)||e.inputs.length!==rule.inputs?.length||!validVersion(sequence)||sequence==='18446744073709551615'||!exactKeys(identity,['projectId','nodeId','instanceId','configRevision','streamId'])||Object.values(identity).some(value=>!validId(value))||identity.projectId!==rule.projectId||identity.nodeId!==rule.nodeId||identity.configRevision!==rule.configRevision)return null;
 let maximum=0n,unknown=false,received=null;const values=[];
 for(let i=0;i<e.inputs.length;i++){
  const input=e.inputs[i],source=input?.rule,state=input?.state,ref=rule.inputs[i];
  if(!exactKeys(input,['rule','state'])||validateRule(source).length||!ordinaryCombinationSource(source)||!['ruleId','pointId','bindingId','channelId'].every(key=>source[key]===ref[key])||source.projectId!==rule.projectId||source.nodeId!==rule.nodeId||source.configRevision!==rule.configRevision||!validateState(state,source)||!positiveVersion(state.rowVersion)||!sameJson(state.identity,identity)||!validVersion(state.lastSequence)||BigInt(state.lastSequence)>BigInt(sequence)||!validPoint(state.lastPoint,source.pointId)||state.lastPoint.bindingId!==source.bindingId||state.lastPoint.channelId!==source.channelId||!(state.pendingActive===null||typeof state.pendingActive==='boolean'))return null;
  if(!exactKeys(state,['rowVersion','synchronized','active','acknowledged','indeterminate','occurrenceId','acknowledgedBy','acknowledgementId','acknowledgedTime','identity','lastSequence','lastPoint','pendingActive','pendingSince',...(state.shelving?['shelving']:[])]))return null;
  if(!validOccurrenceState(state))return null;
  const condition=ordinaryCondition(source,state.lastPoint,state.active);
  if(state.synchronized){
   if(state.indeterminate!==(condition===null)||(condition===null&&state.pendingActive!==null))return null;
   if(condition!==null){if(state.pendingActive===null?state.active!==condition:state.pendingActive!==condition||state.active===condition||!validTime(state.pendingSince))return null;}
  }else if(!state.indeterminate||state.pendingActive!==null)return null;
  unknown=unknown||!state.synchronized||state.indeterminate||state.pendingActive!==null;
  maximum=BigInt(state.lastSequence)>maximum?BigInt(state.lastSequence):maximum;
  if(source.ruleId===e.triggerRuleId)received=state.lastPoint.receivedTime;
  values.push(state.active);
 }
 if(maximum!==BigInt(sequence)||!received)return null;
 return {condition:unknown?null:rule.combination==='all'?values.every(Boolean):values.some(Boolean),anchor:e.inputs[0].state.lastPoint,received};
}
export function withCrossPoint(rule,sources){
 const next={...rule,kind:'crossPoint',schemaVersion:8,severity:rule.severity||'warning',guidance:rule.guidance||'',threshold:0,hysteresis:0,activationDelayMillis:rule.timingPolicy==='observationMonoV1'?rule.activationDelayMillis:0,recoveryDelayMillis:rule.timingPolicy==='observationMonoV1'?rule.recoveryDelayMillis:0,combination:'all',inputs:sources.map(source=>Object.fromEntries(['ruleId','pointId','bindingId','channelId'].map(key=>[key,source[key]])))};
 delete next.inhibition;delete next.conditions;
 if(sources.some(source=>source.timingPolicy!==undefined&&!sameAlarmTimingPolicy(rule,source)))return rule;
 if(sources.length)for(const key of ['nodeId','pointId','bindingId','channelId'])next[key]=sources[0][key];return normalizeRuleVersion(next);
}
