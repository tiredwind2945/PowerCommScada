export const conditionNames = Object.freeze({booleanEquals:'遥信状态',doublePointEquals:'双点状态',analogHigh:'遥测上限',analogLow:'遥测下限',qualityAbnormal:'质量异常',integerHigh:'整数遥测上限',integerLow:'整数遥测下限',heartbeatTimeout:'专用心跳点超时',compound:'同点数值复合条件'});
export const severityNames = Object.freeze({information:'提示',warning:'一般',major:'重要',critical:'紧急'});
export const severityLabel = rule => severityNames[rule?.severity] || '未分级';
export const ruleSchemaVersion = rule => rule.kind==='compound'?5:rule.kind==='heartbeatTimeout'?4:Object.hasOwn(rule,'severity') ? 3 : integerKind(rule.kind)?2:1;
export function withSeverity(rule,severity){const next={...rule};if(severity){next.schemaVersion=next.kind==='compound'?5:next.kind==='heartbeatTimeout'?4:3;next.severity=severity;next.guidance=next.guidance||'';}else{delete next.severity;delete next.guidance;next.schemaVersion=next.kind==='compound'?5:next.kind==='heartbeatTimeout'?4:integerKind(next.kind)?2:1;}return next;}
export const integerKind = kind => ['integerHigh','integerLow'].includes(kind);
export const numericKind = kind => ['analogHigh','analogLow','integerHigh','integerLow'].includes(kind);
export function compareIntegerBoundary(value,boundary){const number=BigInt(value),whole=BigInt(Math.trunc(boundary));return number<whole?-1:number>whole?1:boundary>Math.trunc(boundary)?-1:boundary<Math.trunc(boundary)?1:0;}
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const validVersion = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) <= 18446744073709551615n;
const keys = ['schemaVersion','projectId','nodeId','ruleId','ruleVersion','configRevision','pointId','bindingId','channelId','kind','booleanValue','doublePointValue','threshold','hysteresis','activationDelayMillis','recoveryDelayMillis'];
export function createRule(projectId, revisionId) {
  return {schemaVersion:1, projectId,nodeId:'',ruleId:'',ruleVersion:'v1',configRevision:revisionId,pointId:'',bindingId:'',channelId:'',kind:'booleanEquals',booleanValue:true,doublePointValue:'on',threshold:0,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0};
}
export function validateRule(rule) {
  if (!rule || typeof rule !== 'object' || Array.isArray(rule)) return ['告警规则格式不符合当前版本。'];
  const expected=[3,4,5].includes(rule.schemaVersion)?[...keys,'severity','guidance',...(rule.kind==='compound'?['combination','conditions']:[])]:keys;
  if(Object.keys(rule).length!==expected.length || Object.keys(rule).some(key=>!expected.includes(key)) || rule.schemaVersion!==ruleSchemaVersion(rule))return ['告警规则格式不符合当前版本。'];
  if([3,4,5].includes(rule.schemaVersion) && (!Object.hasOwn(severityNames,rule.severity)||typeof rule.guidance!=='string'||rule.guidance.length>1024||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(rule.guidance)))return ['告警等级无效或处置提示超过 1024 字符/包含控制字符。'];
  if (keys.slice(1,9).some(key=>!validId(rule[key]))) return ['工程、节点、规则、版本与绑定 ID 须为有效稳定 ID。'];
  if (!Object.hasOwn(conditionNames,rule.kind) || typeof rule.booleanValue !== 'boolean' || !['on','off'].includes(rule.doublePointValue)) return ['告警条件类型无效。'];
  if (!Number.isFinite(rule.threshold) || !Number.isFinite(rule.hysteresis) || rule.hysteresis < 0 || !Number.isFinite(rule.threshold-rule.hysteresis) || !Number.isFinite(rule.threshold+rule.hysteresis)) return ['阈值和回差须为有效数值，回差不能为负。'];
  if (!numericKind(rule.kind) && (rule.threshold !== 0 || rule.hysteresis !== 0)) return ['状态与质量规则不使用模拟量阈值。'];
  if (rule.hysteresis > 0 && (['analogHigh','integerHigh'].includes(rule.kind) && rule.threshold-rule.hysteresis === rule.threshold || ['analogLow','integerLow'].includes(rule.kind) && rule.threshold+rule.hysteresis === rule.threshold)) return ['回差太小，不能形成不同的恢复边界。'];
  if (['activationDelayMillis','recoveryDelayMillis'].some(key=>!Number.isInteger(rule[key]) || rule[key]<0 || rule[key]>86400000)) return ['激活和恢复延时须为 0～86400000 毫秒整数。'];
  if(rule.kind==='heartbeatTimeout' && (rule.activationDelayMillis<100 || rule.recoveryDelayMillis!==0))return ['专用心跳超时须为100～86400000毫秒，恢复延时须为0。'];
  if(rule.kind==='compound'){
    if(!['all','any'].includes(rule.combination)||!Array.isArray(rule.conditions)||rule.conditions.length<2||rule.conditions.length>8)return ['复合条件须为全部/任一满足，且有2～8项。'];
    const integer=integerKind(rule.conditions[0]?.kind);
    for(const item of rule.conditions){
      if(!item || typeof item!=='object' || Object.keys(item).length!==3 || !['kind','threshold','hysteresis'].every(key=>Object.hasOwn(item,key)) || !numericKind(item.kind) || integerKind(item.kind)!==integer)return ['子条件须为同一种整数或浮点来源的上下限。'];
      const {conditions,combination,...base}=rule;
      if(validateRule({...base,...item,schemaVersion:3}).length)return ['子条件阈值或回差无效。'];
    }
  }
  return [];
}
export function stateLabel(state) {
  const status = state.active ? '活动' : state.occurrenceId ? '已恢复' : '正常';
  const confirmation = state.occurrenceId ? (state.acknowledged ? '已确认' : '未确认') : '无待确认记录';
  return `${status} · ${confirmation}${state.shelvingActive?(state.shelving?.scope==='rule'?' · 规则检修抑制':' · 已搁置'):''}${!state.synchronized ? ' · 陈旧 / 待同步' : state.indeterminate ? ' · 判定不确定' : ''}`;
}
export function validateShelving(value){
  if(!value||typeof value!=='object'||Array.isArray(value)||Object.keys(value).sort().join(',')!==(value.scope==='rule'?'occurrenceId,operationId,operatorId,reason,scope,time,until':'occurrenceId,operationId,operatorId,reason,time,until'))return false;
  if(!['occurrenceId','operationId','operatorId'].every(key=>validId(value[key]))||typeof value.reason!=='string'||!value.reason.trim()||value.reason.length>512||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(value.reason)||!validTime(value.time)||!validTime(value.until))return false;
  const seconds=BigInt(value.until.seconds)-BigInt(value.time.seconds);
  return value.until.nanos===value.time.nanos&&seconds>=0n&&seconds<=86400n;
}
export function validateState(state) {
  return !!state && typeof state === 'object' && validVersion(state.rowVersion) && ['active','acknowledged','synchronized','indeterminate'].every(key=>typeof state[key] === 'boolean') && typeof state.occurrenceId === 'string' && (!Object.hasOwn(state,'shelving')||validateShelving(state.shelving)) && (!Object.hasOwn(state,'shelvingActive')||!!state.shelving&&typeof state.shelvingActive==='boolean');
}
export function filterCurrentAlarmStates(records,{activity='all',confirmation='all',certainty='all',severity='all'}={}) {
  if(!Array.isArray(records) || !['all','unclassified',...Object.keys(severityNames)].includes(severity) || [activity,confirmation,certainty].some(value=>!['all','true','false'].includes(value)))return [];
  return records.filter(({state,rule})=>(severity==='all'||(rule?.severity||'unclassified')===severity) && (activity==='all' || state.active===(activity==='true'))
    && (confirmation==='all' || state.acknowledged===(confirmation==='true'))
    && (certainty==='all' || (state.synchronized && !state.indeterminate)===(certainty==='true')));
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
export function validateRecoveryAnchor(item,projectId,pointId) {
  if(!exactKeys(item,['ordinal','anchor','point','ruleFingerprints','receivedNextSequence','consumerNextSequence','inputStatus']) || !validVersion(item.ordinal) || item.ordinal==='0' || !validVersion(item.receivedNextSequence) || item.receivedNextSequence==='0' || !validVersion(item.consumerNextSequence) || item.consumerNextSequence==='0' || BigInt(item.consumerNextSequence)>BigInt(item.receivedNextSequence) || !Object.hasOwn(anchorInputNames,item.inputStatus))return false;
  const anchor=item.anchor;
  if(!exactKeys(anchor,['protocolVersion','schemaVersion','messageType','anchorId','projectId','nodeId','instanceId','configRevision','sessionEpoch','pointStreamId','snapshotId','pointNextSequence','snapshotChunksSha256','eventStreamId','eventReplayFrom','eventNextSequence','captureId','coverage']) || anchor.protocolVersion!=='1' || anchor.schemaVersion!==1 || anchor.messageType!=='AlarmRecoveryAnchor' || anchor.coverage!=='soeOnly' || anchor.projectId!==projectId || ['anchorId','projectId','nodeId','instanceId','configRevision','pointStreamId','snapshotId','eventStreamId','captureId'].some(key=>!validId(anchor[key])) || ['sessionEpoch','pointNextSequence','eventReplayFrom','eventNextSequence'].some(key=>!validVersion(anchor[key]) || anchor[key]==='0') || anchor.pointNextSequence==='18446744073709551615' || anchor.eventNextSequence==='18446744073709551615' || BigInt(anchor.eventNextSequence)<BigInt(anchor.eventReplayFrom) || BigInt(anchor.eventNextSequence)-BigInt(anchor.eventReplayFrom)>10000n || typeof anchor.snapshotChunksSha256!=='string' || !/^[0-9a-f]{64}$/.test(anchor.snapshotChunksSha256))return false;
  const point=item.point;
  if(!exactKeys(point,['pointId','bindingId','channelId','sourceGeneration','value','quality','sourceTime','receivedTime']) || point.pointId!==pointId || ['pointId','bindingId','channelId'].some(key=>!validId(point[key])) || !validVersion(point.sourceGeneration) || point.sourceGeneration==='0' || !validValue(point.value) || !validQuality(point.quality) || !(point.sourceTime===null || validTime(point.sourceTime,true)) || !validTime(point.receivedTime))return false;
  if(!Array.isArray(item.ruleFingerprints) || item.ruleFingerprints.length>256 || item.ruleFingerprints.some(rule=>!exactKeys(rule,['ruleId','ruleVersion','sha256']) || !validId(rule.ruleId) || !validId(rule.ruleVersion) || typeof rule.sha256!=='string' || !/^[0-9a-f]{64}$/.test(rule.sha256)) || new Set(item.ruleFingerprints.map(rule=>rule.ruleId)).size!==item.ruleFingerprints.length)return false;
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
  const rule=item.rule,transition=item.transition;
  if(!exactKeys(transition,['transitionId','occurrenceId','projectId','ruleId','ruleVersion','configRevision','pointId','kind','inputId','operatorId','sequence','identity','point','processedTime']) || ['transitionId','occurrenceId','inputId'].some(key=>!validId(transition[key])) || transition.projectId!==projectId || transition.ruleId!==rule.ruleId || transition.ruleVersion!==rule.ruleVersion || transition.configRevision!==rule.configRevision || transition.pointId!==query.pointId || !historyKinds.includes(transition.kind) || query.transitionKind!==null && transition.kind!==query.transitionKind || !validVersion(transition.sequence) || transition.sequence==='18446744073709551615' || !validTime(transition.processedTime) || !validPoint(transition.point,query.pointId) || transition.point.bindingId!==rule.bindingId || transition.point.channelId!==rule.channelId)return false;
  const identity=transition.identity;
  if(!exactKeys(identity,['projectId','nodeId','instanceId','configRevision','streamId']) || ['projectId','nodeId','instanceId','configRevision','streamId'].some(key=>!validId(identity[key])) || identity.projectId!==projectId || identity.nodeId!==rule.nodeId || identity.configRevision!==rule.configRevision || (transition.kind==='acknowledged'?!validId(transition.operatorId):transition.operatorId!==''))return false;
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
  if(!Array.isArray(report.rules) || report.rules.length>256 || !Array.isArray(report.transitions) || report.transitions.length>4096 || !Array.isArray(report.gaps) || report.gaps.length>4096)return false;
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
 return {...rule,schemaVersion:5,kind:'compound',severity:rule.severity||'warning',guidance:rule.guidance||'',threshold:0,hysteresis:0,combination:'any',conditions:[{kind:prefix+'Low',threshold:0,hysteresis:0},{kind:prefix+'High',threshold:100,hysteresis:0}]};
}
export function sameAlarmRule(left,right){
 return !validateRule(left).length&&!validateRule(right).length&&Object.keys(left).every(key=>key==='conditions'?
   left.conditions.length===right.conditions.length&&left.conditions.every((item,i)=>['kind','threshold','hysteresis'].every(field=>item[field]===right.conditions[i][field])):left[key]===right[key]);
}
