import {maximumAlarmRules} from './capacity.mjs';
import {validNodeConnection} from './node-connection.mjs';
import {validChannelState,markChannelStateReceived} from './channel-state.mjs';
import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validVersion, validateRule, sameAlarmRule, validateState, validateRecoveryRecord, validateRecoveryAnchor, validateAnchorReplayReport, validateCheckpointReplayReport, normalizeAlarmHistoryQuery,validateAlarmHistoryPage,validateAlarmHistorySnapshot,validId,validInhibitionRecord,validCalculatedAlarmTransition,validateRuleDependencies,validObservationMonoTransition} from './model.mjs';
export function createAlarmClient(context, fetcher=globalThis.fetch) {
  const request=createScadaRequester(fetcher);
  function check(body, draft=false) {
    if (body.schemaVersion!==1 || body.projectId!==context.projectId || draft && (body.revisionId!==context.revisionId || !validVersion(body.revisionRowVersion)) || !draft && !validId(body.configRevision)) throw new ScadaApiError(502,'告警返回范围或版本不匹配。');
    return body;
  }
  function record(item, revisionId) {
    return item && typeof item.enabled === 'boolean' && validVersion(item.rowVersion) && !validateRule(item.rule).length && item.rule.projectId === context.projectId && item.rule.configRevision === revisionId;
  }
  const query = fields => new URLSearchParams({projectId:context.projectId,...fields});
  async function historyPage(input,signal,exporting=false) {
      const selected=normalizeAlarmHistoryQuery(exporting==='snapshot'?{...input,afterOrdinal:'0',limit:100}:input);
      if(!validId(context.projectId) || !selected)throw new ScadaApiError(400,'历史告警点范围、时间窗或游标无效。');
      const fields={pointId:selected.pointId,fromSeconds:selected.from.seconds,fromNanos:String(selected.from.nanos),throughSeconds:selected.through.seconds,throughNanos:String(selected.through.nanos),timeBasis:selected.timeBasis,afterOrdinal:selected.afterOrdinal,limit:String(selected.limit)};
      for(const key of ['configRevision','ruleId','transitionKind'])if(selected[key]!==null)fields[key]=selected[key];
      const body=await request(`/api/${exporting==='snapshot'?'v2':'v1'}/alarms/${exporting?'history-export':'history'}?${query(fields)}`,{signal});
      if(!(exporting==='snapshot'?validateAlarmHistorySnapshot:validateAlarmHistoryPage)(body,context.projectId,selected))throw new ScadaApiError(502,'历史告警范围、原规则或扫描游标未通过校验。');
      return body;
  }
  return {
    async published(signal) {
      const body=await request(`/api/v1/alarms/published?${query({})}`,{signal});
      if(body.schemaVersion!==1 || body.projectId!==context.projectId || !validId(body.revisionId)
        || !validVersion(body.revisionRowVersion) || typeof body.canEdit!=='boolean'
        || !Array.isArray(body.rules) || body.rules.length>maximumAlarmRules
        || body.rules.some(item=>!record(item,body.revisionId)) || new Set(body.rules.map(item=>item.rule.ruleId)).size!==body.rules.length)
        throw new ScadaApiError(502,'已发布规则列表未通过校验。');
      return body;
    },
    async draft(signal) {
      const body=check(await request(`/api/v1/alarms/draft?${query({revisionId:context.revisionId})}`,{signal}),true);
      if (!Array.isArray(body.rules) || body.rules.length>maximumAlarmRules || body.rules.some(item=>!record(item,context.revisionId)) || new Set(body.rules.map(item=>item.rule.ruleId)).size!==body.rules.length) throw new ScadaApiError(502,'告警草稿列表未通过校验。');
      if(body.rules.some(item=>validateRuleDependencies(item.rule,body.rules).length))throw new ScadaApiError(502,'告警组合或抑制来源的节点、修订或计时策略不匹配。');
      return body;
    },
    async save(rule,enabled,expectedRuleRowVersion,expectedRevisionRowVersion,signal) {
      const errors=validateRule(rule); if(errors.length)throw new Error(errors[0]);
      const body=check(await request('/api/v1/alarms/draft',{method:'PUT',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,expectedRevisionRowVersion,expectedRuleRowVersion,enabled,rule})}),true);
      if (!record(body.record,context.revisionId) || !sameAlarmRule(rule,body.record.rule) || body.record.enabled!==enabled) throw new ScadaApiError(502,'告警保存返回内容不匹配，请重新读取核验。');
      return body;
    },
    async states(signal) {
      const started=performance.now();
      const body=check(await request(`/api/v1/alarms/states?${query({})}`,{signal}));
      if (!Array.isArray(body.states) || body.states.length>maximumAlarmRules || body.states.some(item=>validateRule(item.rule).length || item.rule.projectId!==context.projectId || item.rule.configRevision!==body.configRevision || !validateState(item.state,item.rule) || !validInhibitionRecord(item) || item.rule.sourceKind==='calculated'&&(Object.hasOwn(item,'nodeConnection')||Object.hasOwn(item,'channelState')) || Object.hasOwn(item,'nodeConnection')&&!validNodeConnection(item.nodeConnection) || Object.hasOwn(item,'channelState')&&!validChannelState(item.channelState,item.rule))) throw new ScadaApiError(502,'告警状态未通过校验。');
      for(const item of body.states)if(item.channelState)markChannelStateReceived(item.channelState,started);
      return body;
    },
    async events(ruleId,afterOrdinal='0',signal) {
      const body=check(await request(`/api/v1/alarms/events?${query({ruleId,afterOrdinal,limit:'100'})}`,{signal}));
      if (!Array.isArray(body.events) || body.events.length>100 || body.events.some(item=>!validVersion(item.ordinal) || !item.transition || item.transition.projectId!==context.projectId || item.transition.ruleId!==ruleId || item.transition.configRevision!==body.configRevision||item.transition.sourceKind==='calculated'&&!validCalculatedAlarmTransition(item.transition)||Object.hasOwn(item.transition,'observationEvidence')&&!validObservationMonoTransition(item.transition)) || body.nextAfterOrdinal!==null && !validVersion(body.nextAfterOrdinal)) throw new ScadaApiError(502,'告警事件页未通过校验。');
      return body;
    },
    history: (input,signal) => historyPage(input,signal),
    historySnapshotExport: (input,signal) => historyPage(input,signal,'snapshot'),
    historyExport: (input,signal) => historyPage(input,signal,true),
    async recovery(pointId,afterOrdinal='0',signal) {
      if(!validId(context.projectId) || !validId(pointId) || !validVersion(afterOrdinal))throw new ScadaApiError(400,'重建点范围或游标无效。');
      const body=await request(`/api/v1/alarms/recovery?${query({pointId,afterOrdinal,limit:'100'})}`,{signal});
      if(body.schemaVersion!==1 || body.projectId!==context.projectId || body.pointId!==pointId || body.complete!==false || !Array.isArray(body.records) || body.records.length>100 || body.nextAfterOrdinal!==null && !validVersion(body.nextAfterOrdinal))throw new ScadaApiError(502,'告警重建返回范围或版本不匹配。');
      let previous=BigInt(afterOrdinal);const ids=new Set();
      for(const item of body.records){
        if(!item || !validVersion(item.ordinal) || BigInt(item.ordinal)<=previous || !validateRecoveryRecord(item.record,context.projectId,pointId) || ids.has(item.record.recordId))throw new ScadaApiError(502,'告警重建记录未通过校验。');
        previous=BigInt(item.ordinal);ids.add(item.record.recordId);
      }
      if(body.nextAfterOrdinal!==null && (!body.records.length || body.nextAfterOrdinal!==String(previous)))throw new ScadaApiError(502,'告警重建游标未通过校验。');
      return body;
    },
    async anchors(pointId,afterOrdinal='0',signal) {
      if(!validId(context.projectId) || !validId(pointId) || !validVersion(afterOrdinal))throw new ScadaApiError(400,'恢复边界点范围或游标无效。');
      const body=await request(`/api/v1/alarms/anchors?${query({pointId,afterOrdinal,limit:'100'})}`,{signal});
      const keys=['schemaVersion','projectId','pointId','complete','anchors','nextAfterOrdinal'];
      if(!body || typeof body!=='object' || Array.isArray(body) || Object.keys(body).length!==keys.length || Object.keys(body).some(key=>!keys.includes(key)) || body.schemaVersion!==1 || body.projectId!==context.projectId || body.pointId!==pointId || body.complete!==false || !Array.isArray(body.anchors) || body.anchors.length>100 || body.nextAfterOrdinal!==null && !validVersion(body.nextAfterOrdinal))throw new ScadaApiError(502,'恢复边界返回范围或版本不匹配。');
      let previous=BigInt(afterOrdinal);const ids=new Set();
      for(const item of body.anchors){
        if(!validateRecoveryAnchor(item,context.projectId,pointId) || BigInt(item.ordinal)<=previous || ids.has(item.anchor.anchorId))throw new ScadaApiError(502,'恢复边界证据未通过校验。');
        previous=BigInt(item.ordinal);ids.add(item.anchor.anchorId);
      }
      if(body.nextAfterOrdinal!==null && (!body.anchors.length || body.nextAfterOrdinal!==String(previous)))throw new ScadaApiError(502,'恢复边界游标未通过校验。');
      return body;
    },
    async anchorReplay(pointId,startOrdinal,endOrdinal,signal) {
      if(!validId(context.projectId) || !validId(pointId) || !validVersion(startOrdinal) || startOrdinal==='0' || !validVersion(endOrdinal) || endOrdinal==='0' || BigInt(startOrdinal)>=BigInt(endOrdinal))throw new ScadaApiError(400,'隔离核对点范围或起止边界无效。');
      const body=await request(`/api/v1/alarms/anchor-replay?${query({pointId,startOrdinal,endOrdinal})}`,{signal});
      if(!validateAnchorReplayReport(body,context.projectId,pointId,startOrdinal,endOrdinal))throw new ScadaApiError(502,'隔离核对范围、版本或证据未通过校验。');
      return body;
    },
    async checkpointReplay(pointId,startOrdinal,endOrdinal,signal) {
      if(!validId(context.projectId) || !validId(pointId) || !validVersion(startOrdinal) || startOrdinal==='0' || !validVersion(endOrdinal) || endOrdinal==='0' || BigInt(startOrdinal)>=BigInt(endOrdinal))throw new ScadaApiError(400,'检查点核对点范围或起止边界无效。');
      const body=await request(`/api/v2/alarms/anchor-replay?${query({pointId,startOrdinal,endOrdinal})}`,{signal});
      if(!validateCheckpointReplayReport(body,context.projectId,pointId,startOrdinal,endOrdinal))throw new ScadaApiError(502,'检查点核对范围、版本或原状态证据未通过校验。');
      return body;
    },
    async shelve(ruleId,occurrenceId,acknowledgementId,expectedRowVersion,durationSeconds,reason,signal,scope='occurrence'){
      if(!['occurrence','rule'].includes(scope)||(scope==='rule'&&occurrenceId!==ruleId)||![ruleId,occurrenceId,acknowledgementId].every(validId)||!validVersion(expectedRowVersion)||!Number.isInteger(durationSeconds)||durationSeconds<0||durationSeconds>86400||typeof reason!=='string'||!reason.trim()||reason.length>512||/[\x00-\x08\x0b\x0c\x0e-\x1f]/.test(reason))throw new ScadaApiError(400,'搁置参数或原因无效。');
      const body=check(await request(`/api/${scope==='rule'?'v2':'v1'}/alarms/shelve`,{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:scope==='rule'?2:1,...(scope==='rule'?{scope:'rule'}:{}),projectId:context.projectId,ruleId,occurrenceId,acknowledgementId,expectedRowVersion,durationSeconds,reason})}));
      const item=body.record,shelf=item?.state?.shelving;
      if(!item||validateRule(item.rule).length||item.rule.projectId!==context.projectId||item.rule.ruleId!==ruleId||item.rule.configRevision!==body.configRevision||!validateState(item.state,item.rule)||!validInhibitionRecord(item)||!shelf||(scope==='rule'?shelf.scope!=='rule':item.state.occurrenceId!==occurrenceId||shelf.scope!==undefined)||shelf.occurrenceId!==occurrenceId||shelf.operationId!==acknowledgementId||shelf.reason!==reason||BigInt(shelf.until.seconds)-BigInt(shelf.time.seconds)!==BigInt(durationSeconds))throw new ScadaApiError(502,'搁置结果不匹配，请刷新核验。');
      return body;
    },
    async acknowledge(ruleId,occurrenceId,acknowledgementId,expectedRowVersion,signal) {
      const body=check(await request('/api/v1/alarms/ack',{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body:JSON.stringify({schemaVersion:1,projectId:context.projectId,ruleId,occurrenceId,acknowledgementId,expectedRowVersion})}));
      if (!body.record || validateRule(body.record.rule).length || body.record.rule.projectId!==context.projectId || body.record.rule.ruleId!==ruleId || body.record.rule.configRevision!==body.configRevision || !validateState(body.record.state,body.record.rule) || !validInhibitionRecord(body.record) || body.record.state.occurrenceId!==occurrenceId || !body.record.state.acknowledged) throw new ScadaApiError(502,'确认返回内容不匹配，请重新查询状态。');
      return body;
    }
  };
}
