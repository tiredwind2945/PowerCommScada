import {validId, validVersion, validateRule, validateState, sameAlarmRule} from './model.mjs';

export const maximumAcknowledgements = 50;
export function acknowledgementCandidates(records) {
  return records.filter(({state}) => state.occurrenceId && !state.acknowledged);
}
// Freeze the reviewed occurrences, revisions and CAS versions, never reselect
// from refreshed current state while a batch is running.
export function prepareAcknowledgements(records, projectId, configRevision, operationId) {
  if (!validId(projectId) || !validId(configRevision) || !Array.isArray(records)
      || !records.length || records.length > maximumAcknowledgements) throw new Error('每批请选择 1～50 条待确认发生，请缩小筛选范围。');
  const seen = new Set();
  const items = records.map(record => {
    const {rule, state} = record;
    if (validateRule(rule).length || !validateState(state) || rule.projectId !== projectId
        || rule.configRevision !== configRevision || !validId(state.occurrenceId)
        || state.acknowledged || !validVersion(state.rowVersion) || seen.has(rule.ruleId))
      throw new Error('确认清单的范围、发生或版本无效，请刷新状态。');
    seen.add(rule.ruleId);
    const id = operationId(record);
    if (!validId(id)) throw new Error('确认操作标识无效。');
    return {...structuredClone(record), acknowledgementId:id};
  });
  return {projectId, configRevision, items};
}

export async function acknowledgeSequentially(batch, client, signal) {
  const results = batch.items.map(item => ({ruleId:item.rule.ruleId, occurrenceId:item.state.occurrenceId, status:'notSubmitted'}));
  let error = null;
  for (let index = 0; index < batch.items.length; index++) {
    if (signal.aborted) break;
    const item = batch.items[index];
    try {
      const body = await client.acknowledge(item.rule.ruleId, item.state.occurrenceId,
        item.acknowledgementId, item.state.rowVersion, signal);
      if (body.configRevision !== batch.configRevision || !sameAlarmRule(item.rule, body.record?.rule)
          || body.record.state.occurrenceId !== item.state.occurrenceId
          || !body.record.state.acknowledged || body.record.state.acknowledgementId !== item.acknowledgementId)
        throw new Error('确认返回的修订或操作标识不匹配，请刷新核验。');
      results[index] = {...results[index], status:'confirmed', record:body.record};
    } catch (caught) {
      error = caught;
      results[index].status = [400,401,403,404,409,422].includes(caught.status) ? 'rejected' : 'unknown';
      break; // No automatic retry or subsequent requests after any failure.
    }
  }
  return {results, error};
}
