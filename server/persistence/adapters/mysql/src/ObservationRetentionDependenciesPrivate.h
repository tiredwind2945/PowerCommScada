#pragma once
#include "RetentionTaskPrivate.h"
#include "ObservationRecoveryEvidenceSqlPrivate.h"
#include "powercommscada/alarm/ObservationRecovery.h"
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
namespace powercommscada::persistence::mysql::observation_retention {
// Caller owns the connection/transaction and holds history_retention::lockGuard.
inline DbResult<history::RetentionDependencySnapshot> lockedDependencySnapshot(
    QSqlDatabase &db,const history::RetentionTarget &target,quint64 candidateThrough){
    using Out=DbResult<history::RetentionDependencySnapshot>;history::RetentionDependencySnapshot result;
    const auto fail=[](){return Out::failure({DbErrorCode::Unavailable,{},QStringLiteral("OBSERVATION_RETENTION_PROOF_UNAVAILABLE"),true});};
    if(target.kind!=u"recoveryObservations"||!history::validateRetentionTarget(target))return fail();
    auto retained=retention_task::rawHead(db,target,true);if(!retained)return Out::failure(retained.error());
    result.sourceRetainedFrom=retained.value().payload["retainedFrom"].toString().toULongLong();if(!result.sourceRetainedFrom)return fail();
    QSqlQuery q(db);q.prepare("SELECT context_bytes,next_sequence,record_schema_version,consumer_retained_from,consumer_next_sequence,consumer_row_version,consumer_installation_id FROM recovery_observation_streams WHERE stream_id=? FOR UPDATE");q.addBindValue(target.streamId);
    if(!q.exec()||!q.next())return fail();const auto context=QJsonDocument::fromJson(q.value(0).toByteArray()).object();result.sourceNextSequence=q.value(1).toULongLong();const auto version=q.value(2).toInt();
    const auto recoveryRetained=q.value(3).toULongLong(),recoveryNext=q.value(4).toULongLong(),recoveryVersion=q.value(5).toULongLong();const auto installationId=q.value(6).toString();q.finish();
    if(!PowerComm::ForwardWire::Recovery::context(context)||context["projectId"]!=QJsonValue(target.projectId)||context["nodeId"]!=QJsonValue(target.nodeId)||candidateThrough<result.sourceRetainedFrom||candidateThrough>result.sourceNextSequence)return fail();
    result.baselineEvidence={{"schemaVersion",1},{"kind","recoveryObservations"},{"streamId",target.streamId},{"context",context},{"recordSchemaVersion",version}};
    if(version==2){
        q.prepare("SELECT next_sequence,row_version,checkpoint_bytes,checkpoint_sha256 FROM observation_mono_heads WHERE stream_id=? FOR UPDATE");q.addBindValue(target.streamId);if(!q.exec())return fail();
        if(!q.next())result.blockers.append("monoConsumerUninitialized");else{const auto bytes=q.value(2).toByteArray();alarm::ObservationMonoCheckpoint c;
            if(!alarm::decodeObservationMonoCheckpoint(bytes,&c)||c.streamId!=target.streamId||c.context!=context||c.nextSequence!=q.value(0).toULongLong()||c.rowVersion!=q.value(1).toULongLong()||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=q.value(3).toByteArray())return fail();
            result.consumers.append({"alarm-observation-mono-v1",c.nextSequence,c.rowVersion,bytes,QString::fromLatin1(q.value(3).toByteArray())});result.baselineEvidence["monoCheckpointBase64"]=QString::fromLatin1(bytes.toBase64());
            q.finish();q.prepare(observation_mono::selectBoundary+"WHERE boundary_id=? FOR UPDATE");q.addBindValue(c.baselineBoundaryId);if(!q.exec()||!q.next())return fail();alarm::ObservationMonoBoundary baseline;
            if(!observation_mono::boundaryRow(q,&baseline)||!alarm::validateObservationMonoZeroOrigins(c,baseline))return fail();
            if(!baseline.boundToAnchor)result.blockers.append("monoBaselineUnbound");result.baselineEvidence["monoBaselineBoundaryBase64"]=QString::fromLatin1(alarm::encodeObservationMonoBoundary(baseline).toBase64());

        }q.finish();
    }else if(version!=1)return fail();
    if(!recoveryVersion||!recoveryNext||installationId.isEmpty())result.blockers.append("recoveryConsumerUninitialized");else{
        q.prepare("SELECT installation_json,installation_sha256 FROM recovery_observation_installations WHERE installation_id=? FOR UPDATE");q.addBindValue(installationId);if(!q.exec()||!q.next())return fail();const auto bytes=q.value(0).toByteArray();alarm::ObservationRecoveryInstallation receipt;
        if(!alarm::decodeObservationRecoveryInstallation(bytes,&receipt)||receipt.streamId!=target.streamId||receipt.consumerRetainedFrom!=recoveryRetained||receipt.consumerNextSequence!=recoveryNext||receipt.consumerRowVersion!=recoveryVersion||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray())return fail();
        result.consumers.append({"alarm-observation-recovery-v1",recoveryNext,recoveryVersion,bytes,QString::fromLatin1(q.value(1).toByteArray())});result.baselineEvidence["recoveryReceiptBase64"]=QString::fromLatin1(bytes.toBase64());q.finish();
        q.prepare("SELECT operation_json,operation_sha256 FROM recovery_observation_operations WHERE operation_id=? FOR UPDATE");q.addBindValue(receipt.operationId);if(!q.exec()||!q.next())return fail();const auto operationBytes=q.value(0).toByteArray();alarm::ObservationRecoveryOperation operation;
        if(!alarm::decodeObservationRecoveryOperation(operationBytes,&operation)||QCryptographicHash::hash(operationBytes,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray()||q.value(1).toByteArray()!=receipt.operationSha256||operation.report.streamId!=target.streamId||operation.report.fromSequence<receipt.consumerRetainedFrom||(receipt.monoCheckpoint?operation.report.throughSequence!=receipt.catchUpFromSequence:operation.report.throughSequence!=receipt.consumerNextSequence))return fail();q.finish();
        alarm::ObservationRecoveryEvidence end;if(!observation_evidence::readObservationEvidence(db,operation.report.endBoundaryId,&end)||QCryptographicHash::hash(alarm::encodeObservationRecoveryEvidence(end),QCryptographicHash::Sha256).toHex()!=operation.endEvidenceSha256)return fail();
        result.baselineEvidence["recoveryOperationBase64"]=QString::fromLatin1(operationBytes.toBase64());result.baselineEvidence["recoveryEndEvidenceBase64"]=QString::fromLatin1(alarm::encodeObservationRecoveryEvidence(end).toBase64());
    }
    q.prepare("SELECT o.operation_json,o.operation_sha256 FROM recovery_observation_operations o WHERE o.stream_id=? AND NOT EXISTS(SELECT 1 FROM recovery_observation_installations i WHERE i.operation_id=o.operation_id) ORDER BY o.operation_id LIMIT 1025 FOR UPDATE");q.addBindValue(target.streamId);if(!q.exec())return fail();
    while(q.next()){if(result.intervals.size()>=1024){result.blockers.append("fixedIntervalLimit");break;}const auto bytes=q.value(0).toByteArray();alarm::ObservationRecoveryOperation op;
        if(!alarm::decodeObservationRecoveryOperation(bytes,&op)||op.report.streamId!=target.streamId||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray())return fail();
        result.intervals.append({"observationRecovery",op.operationId,"pending",op.report.fromSequence,op.report.throughSequence});
    }q.finish();
    for(const auto &c:result.consumers){if(!c.rowVersion||c.nextSequence<result.sourceRetainedFrom||c.nextSequence>result.sourceNextSequence)return fail();if(c.nextSequence<candidateThrough)result.blockers.append("consumerBehindPrefix");}
    for(const auto &i:result.intervals)if(i.fromSequence<candidateThrough&&i.throughSequence>result.sourceRetainedFrom)result.blockers.append("fixedRecoveryInterval");
    result.blockers.removeDuplicates();result.complete=result.blockers.isEmpty()&&!result.consumers.isEmpty();
    auto proof=history::retentionDependencyJson(result,true);proof.remove("proofSha256");result.proofSha256=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(proof).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());return Out::success(std::move(result));
}
}
