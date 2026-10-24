import test from 'node:test';
import assert from 'node:assert/strict';
import {compatibleObservationBoundaries,validObservationBoundary,validObservationReport,validObservationInstallation} from '../features/alarms/observation-recovery.mjs';
const first={boundaryId:'first',streamId:'stream',captureId:'capture',monotonicEpoch:'clock',configRevision:'revision',nextSequence:'9007199254740993',rawPrefixPersisted:true};
const last={...first,boundaryId:'last',nextSequence:'9007199254740995'};
test('legacy exact positions remain compatible without acquiring a new timing policy',()=>{
 assert.equal(compatibleObservationBoundaries(first,last),true);
 assert.equal(compatibleObservationBoundaries({...first,timingPolicy:null,monoBound:false,monoRuleCount:0},last),true);
 assert.equal(compatibleObservationBoundaries(first,{...last,monotonicEpoch:'other'}),false);
 assert.equal(validObservationBoundary({...last,nextSequence:'18446744073709551616'}),false);
});
test('schema2 completion binds the consumer position to its bounded catch-up evidence',()=>{
 const receipt={schemaVersion:2,installationId:'installation',operationId:'operation',sqlCommitted:true,targetCommitted:true,liveCurrent:false,runtimeHandoffVerified:true,consumerNextSequence:last.nextSequence,consumerRowVersion:'2',installedThroughSequence:last.nextSequence,coveredTailInputCount:7};
 assert.equal(validObservationInstallation(receipt),true);
 for(const changed of [{runtimeHandoffVerified:false},{consumerNextSequence:first.nextSequence},{coveredTailInputCount:10001},{coveredTailInputCount:0.5},{sqlCommitted:false}])assert.equal(validObservationInstallation({...receipt,...changed}),false);
 assert.equal(validObservationInstallation({...receipt,targetCommitted:false,runtimeHandoffVerified:false}),true);
});
test('mono pairs require matching policy, complete bound checkpoints and rule counts',()=>{
 const start={...first,timingPolicy:'observationMonoV1',monoBound:true,monoRuleCount:3},end={...last,timingPolicy:'observationMonoV1',monoBound:true,monoRuleCount:3};
 assert.equal(compatibleObservationBoundaries(start,end),true);
 for(const changed of [{monoBound:false},{monoRuleCount:0},{monoRuleCount:4},{timingPolicy:'futurePolicy'},{timingPolicy:null},{rawPrefixPersisted:false}])assert.equal(compatibleObservationBoundaries(start,{...end,...changed}),false);
 assert.equal(compatibleObservationBoundaries(first,end),false);
});
test('indeterminate or unknown-version reports cannot claim installation eligibility',()=>{
 const report={schemaVersion:2,timingPolicy:'observationMonoV1',candidateComplete:true,knownRuleCount:3,indeterminateRuleCount:0,states:[{}],transitions:[],blockers:[],fromSequence:first.nextSequence,throughSequence:last.nextSequence};
 assert.equal(validObservationReport(report),true);
 assert.equal(validObservationReport({...report,indeterminateRuleCount:1}),false);
 assert.equal(validObservationReport({...report,knownRuleCount:0}),false);
 assert.equal(validObservationReport({...report,schemaVersion:3}),false);
 assert.equal(validObservationReport({...report,timingPolicy:'unknown'}),false);
 assert.equal(validObservationReport({...report,candidateComplete:false,knownRuleCount:0,indeterminateRuleCount:3,blockers:['gap']}),true);
 const legacy={...report,schemaVersion:1};delete legacy.timingPolicy;delete legacy.knownRuleCount;delete legacy.indeterminateRuleCount;assert.equal(validObservationReport(legacy),true);
});
