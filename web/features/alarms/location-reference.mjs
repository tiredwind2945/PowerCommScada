export function alarmLocationReference({rule,state}) {
  if (!state?.occurrenceId || !state.synchronized || state.indeterminate ||
      rule.sourceKind === 'calculated' || ['nodeConnectionLost','channelConnectionLost'].includes(rule.kind)) return null;
  let pointId=rule.pointId;
  if (rule.kind==='crossPoint') {
    const actual=state.composite?.inputs.find(input=>input.rule.ruleId===state.composite.triggerRuleId);
    if(!actual?.state.synchronized || actual.state.indeterminate) return null;
    pointId=actual.rule.pointId;
  }
  if (!pointId) return null;
  return {projectId:rule.projectId, revisionId:rule.configRevision, ruleId:rule.ruleId,
    occurrenceId:state.occurrenceId, pointId};
}
