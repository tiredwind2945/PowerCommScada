import test from 'node:test';import assert from 'node:assert/strict';
import {protocolIncidentQuery,protocolIncidentRows,protocolPhaseLabel} from '../features/identity/protocol-incidents.mjs';
import {auditOutcome,auditDetailText} from '../features/identity/audit-presentation.mjs';
const row=(sequence,phase='running')=>({auditId:sequence,moduleId:'integration.forward.protocol',subjectId:'input',context:{sourceId:'incident-1',configRevision:'rev-1'},details:{sourceEventSequence:sequence,phase},action:'protocol.event.observed',outcome:'success'});
test('association clears unrelated action, user, time and result filters and keeps current scope',()=>{
 const q=protocolIncidentQuery(row('1'));assert.equal(q.sourceId,'incident-1');assert.equal(q.subjectId,'input');assert.equal(q.configRevision,'rev-1');assert.ok(!q.action&&!q.fromUtc&&!q.untilUtc&&!q.actorId);assert.equal(q.auditScope,undefined);assert.equal(protocolIncidentQuery({...row('1'),moduleId:'identity'}),null);
});
test('source uint64 ordering and incident isolation',()=>{const rows=[row('18446744073709551615'),row('9007199254740993'),row('2'),{...row('3'),context:{sourceId:'other'}},row('invalid')];assert.deepEqual(protocolIncidentRows(rows,'incident-1').map(r=>r.auditId),['2','9007199254740993','18446744073709551615']);});
test('phase facts never imply operation or root-cause success',()=>{assert.equal(auditOutcome(row('1')).label,'运行中');assert.equal(protocolPhaseLabel('admission_gap'),'日志受理存在缺口');assert.equal(auditDetailText('state_observed','completionEvidence'),'状态观测');assert.equal(auditDetailText('may_have_applied','effectCertainty'),'可能已产生作用');});

test('possible device effects remain visibly unknown on a failed protocol stage',()=>{const r=row('1','timed_out');r.details.effectCertainty='may_have_applied';r.action='protocol.event.problem';assert.equal(auditOutcome(r).label,'请求超时（作用结果待核验）');assert.equal(auditOutcome(r).tone,'warning');r.action='protocol.event.observed';assert.equal(auditOutcome(r).tone,'warning');});
