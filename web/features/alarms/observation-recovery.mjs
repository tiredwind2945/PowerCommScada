import {validId} from './model.mjs';
const position=value=>typeof value==='string'&&/^[1-9][0-9]*$(?![\s\S])/.test(value)&&BigInt(value)<=18446744073709551615n;
export const observationTimingPolicy=row=>row?.timingPolicy??null;
export function validObservationBoundary(row){
 if(!row||!['boundaryId','streamId','captureId','monotonicEpoch','configRevision'].every(key=>validId(row[key]))||!position(row.nextSequence)||typeof row.rawPrefixPersisted!=='boolean')return false;
 const policy=observationTimingPolicy(row);
 if(policy===null)return !row.monoBound&&(!Object.hasOwn(row,'monoRuleCount')||row.monoRuleCount===0);
 return policy==='observationMonoV1'&&typeof row.monoBound==='boolean'&&Number.isSafeInteger(row.monoRuleCount)&&row.monoRuleCount>0&&row.monoRuleCount<=4096;
}
export function compatibleObservationBoundaries(start,end){
 if(!validObservationBoundary(start)||!validObservationBoundary(end)||start.boundaryId===end.boundaryId||!['streamId','captureId','monotonicEpoch','configRevision'].every(key=>start[key]===end[key])||BigInt(start.nextSequence)>=BigInt(end.nextSequence)||!start.rawPrefixPersisted||!end.rawPrefixPersisted||observationTimingPolicy(start)!==observationTimingPolicy(end))return false;
 return observationTimingPolicy(start)===null||start.monoBound&&end.monoBound&&start.monoRuleCount===end.monoRuleCount;
}
export function validObservationReport(report){
 if(!report||![1,2].includes(report.schemaVersion)||typeof report.candidateComplete!=='boolean'||!Array.isArray(report.states)||!Array.isArray(report.transitions)||!Array.isArray(report.blockers)||!position(report.fromSequence)||!position(report.throughSequence)||BigInt(report.fromSequence)>=BigInt(report.throughSequence))return false;
 if(observationTimingPolicy(report)===null)return report.schemaVersion===1;
 return report.timingPolicy==='observationMonoV1'&&Number.isSafeInteger(report.knownRuleCount)&&report.knownRuleCount>=0&&Number.isSafeInteger(report.indeterminateRuleCount)&&report.indeterminateRuleCount>=0&&report.knownRuleCount+report.indeterminateRuleCount<=4096&&(!report.candidateComplete||report.knownRuleCount>0&&report.indeterminateRuleCount===0);
}
export function validObservationInstallation(receipt){
 if(!receipt||![1,2].includes(receipt.schemaVersion)||!validId(receipt.installationId)||!validId(receipt.operationId)||receipt.sqlCommitted!==true||typeof receipt.targetCommitted!=='boolean'||typeof receipt.liveCurrent!=='boolean'||!position(receipt.consumerNextSequence)||!position(receipt.consumerRowVersion)||receipt.targetCommitted&&receipt.runtimeHandoffVerified===false)return false;
 return receipt.schemaVersion===1||position(receipt.installedThroughSequence)&&receipt.installedThroughSequence===receipt.consumerNextSequence&&Number.isSafeInteger(receipt.coveredTailInputCount)&&receipt.coveredTailInputCount>=0&&receipt.coveredTailInputCount<=10000&&(!receipt.targetCommitted||receipt.runtimeHandoffVerified===true);
}
