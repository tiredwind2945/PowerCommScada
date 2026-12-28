#include "PackageSnapshotPrivate.h"
#include "PackageSnapshotRetentionPrivate.h"
#include "../infrastructure/RecoveryObservationStoragePrivate.h"
#include "powercommscada/project/RecoveryObservationPackageCodec.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
namespace powercommscada::persistence::mysql::package_snapshot {
namespace R=PowerComm::ForwardWire::Recovery;
// Uses the caller's existing read-only RR snapshot, never starts a second one.
void captureRecoveryObservations(Context &c){
    // QMYSQL binds a default-constructed QString as SQL NULL. A keyset lower
    // bound must be the non-null empty string or the first query returns no
    // streams and the strict table coverage check correctly rejects capture.
    QString after=QStringLiteral("");
    for(;;){
    std::optional<alarm::RecoveryObservationStream> current;
    QByteArray dictionary;
    c.scanPrepared(QStringLiteral("SELECT stream_id,context_bytes,next_sequence,row_version,last_store_sequence,last_monotonic_nanos,checkpoint_id,project_id,node_id,config_revision,capture_id,monotonic_epoch,capture_closed,consumer_retained_from,consumer_next_sequence,consumer_row_version,consumer_installation_id,record_schema_version,last_fence_sequence,last_fence_monotonic_nanos,source_positions_bytes FROM recovery_observation_streams WHERE stream_id>? ORDER BY stream_id LIMIT 1"),{after},[&](QSqlQuery &q){
        alarm::RecoveryObservationStream s{q.value(0).toString(),object(q.value(1).toByteArray()),number(q.value(2)),number(q.value(3)),number(q.value(4)),number(q.value(5)),q.value(6).toString(),boolean(q.value(12)),number(q.value(13)),number(q.value(14)),number(q.value(15)),q.value(16).toString(),q.value(17).toInt(),number(q.value(18)),number(q.value(19)),q.value(20).isNull()?QJsonObject{}:object(q.value(20).toByteArray())};
        qsizetype at=7;for(const auto k:{"projectId","nodeId","configRevision","captureId","monotonicEpoch"})require(s.context[k]==QJsonValue(q.value(at++).toString()));
        dictionary=observation_storage::streamDictionary(s.streamId,q.value(1).toByteArray());
        current=std::move(s);
    });
    if(!current)break;const auto &s=*current;after=s.streamId;
        const auto participant=project::RecoveryObservationStreamPackageCodec::descriptor().participantId;
        const auto headPayload=project::RecoveryObservationStreamPackageCodec::encode(s);c.write(participant,headPayload);
        // The manifest exposes the same per-stream head whose exact payload
        // contains both durable input and consumer positions in this RR view.
        if(quint64(c.result.watermarks.size())+c.hashes.size()>=10000)
            fail(QStringLiteral("PACKAGE_SNAPSHOT_WATERMARK_LIMIT"),DbErrorCode::CapacityExceeded);
        c.result.watermarks.append({participant,s.context["projectId"].toString(),s.context["nodeId"].toString(),s.streamId,s.nextSequence,1,digest(headPayload+'\n')});
        const history::RetentionTarget target{QStringLiteral("recoveryObservations"),s.context["projectId"].toString(),{},s.context["nodeId"].toString(),s.streamId};
        const auto lower=retainedLower(c,target);quint64 next=lower,lastStore=0,lastMono=0,lastFence=0,lastFenceMono=0;bool closed=false;
        const auto archivedPosition=[&](quint64 sequence){QSqlQuery q(c.db);q.prepare("SELECT record_bytes FROM history_retention_evidence WHERE target_key=? AND sequence=?");q.addBindValue(history::retentionTargetKey(target));q.addBindValue(QString::number(sequence));require(q.exec()&&q.next(),"PACKAGE_SNAPSHOT_OBSERVATION_PREFIX_MISSING");history::RetentionTaskRecord leaf;require(history::decodeRetentionTaskRecord(q.value(0).toByteArray(),&leaf)&&leaf.recordType==u"evidence"&&leaf.payload["sequence"]==QJsonValue(QString::number(sequence))&&history::retentionTargetKey(leaf.target)==history::retentionTargetKey(target),"PACKAGE_SNAPSHOT_OBSERVATION_PREFIX_INVALID");return leaf.payload["position"].toObject();};
        if(lower>1){QSqlQuery q(c.db);q.prepare("SELECT record_bytes FROM history_retention_raw_baselines WHERE target_key=?");q.addBindValue(history::retentionTargetKey(target));require(q.exec()&&q.next());history::RetentionTaskRecord b;require(history::decodeRetentionTaskRecord(q.value(0).toByteArray(),&b));const auto raw=QByteArray::fromBase64(b.payload["lastRecordBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);const auto r=object(raw);require(R::record(r)&&R::encode(r)==raw&&R::digest(r)==b.payload["lastRecordSha256"].toString().toLatin1()&&r["sequence"]==QJsonValue(QString::number(lower-1))&&r["streamId"]==QJsonValue(s.streamId)&&r["context"]==QJsonValue(s.context));lastStore=r["storeSequence"].toString().toULongLong();lastMono=r["monotonicNanos"].toString().toULongLong();closed=r["kind"]==QJsonValue("gap")&&r["reason"]!=QJsonValue("captureStarted");}

        c.scanPrepared(QStringLiteral("SELECT sequence,record_bytes,record_sha256,payload_bytes FROM recovery_observation_inputs WHERE stream_id=? ORDER BY sequence"),{s.streamId},[&](QSqlQuery &r){
            const auto stored=r.value(1).toByteArray();
            require(number(r.value(3))==quint64(stored.size()));
            const auto raw=observation_storage::decode(stored,dictionary);
            require(!raw.isEmpty(),"PACKAGE_SNAPSHOT_OBSERVATION_STORAGE_INVALID");
            const auto v=object(raw);require(R::record(v)&&R::encode(v)==raw&&R::digest(v)==r.value(2).toByteArray());
            const auto sequence=number(r.value(0)),store=v["storeSequence"].toString().toULongLong(),mono=v["monotonicNanos"].toString().toULongLong();
            require(!closed&&sequence==next&&v["sequence"]==QJsonValue(QString::number(next))&&v["streamId"]==QJsonValue(s.streamId)&&v["context"]==QJsonValue(s.context)&&v["schemaVersion"]==QJsonValue(s.recordSchemaVersion)&&mono>=lastMono
                &&(v["kind"]==QJsonValue("observation")?store>lastStore:(v["kind"]==QJsonValue("clockFence")||v["kind"]==QJsonValue("sourceValidity"))?store>=lastStore:store==lastStore));
            if(next==1)require(v["kind"]==QJsonValue("gap")&&v["reason"]==QJsonValue("captureStarted")&&store==0&&mono==0);
            if(v["kind"]==QJsonValue("clockFence")||v["kind"]==QJsonValue("sourceValidity")){const auto f=v["fence"].toObject();const auto previous=f["previousSequence"].toString().toULongLong(),previousMono=f["previousMonotonicNanos"].toString().toULongLong();if(!lastFence&&previous&&previous<lower){const auto position=archivedPosition(previous);require(position["schemaVersion"]==QJsonValue(2)&&position["context"]==QJsonValue(s.context)&&(position["kind"]==QJsonValue("clockFence")||position["kind"]==QJsonValue("sourceValidity"))&&position["monotonicNanos"]==QJsonValue(QString::number(previousMono)));lastFence=previous;lastFenceMono=previousMono;}require(previous==lastFence&&previousMono==lastFenceMono&&(!lastFence||mono-lastFenceMono<=1000000000ULL));lastFence=sequence;lastFenceMono=mono;}
            closed=v["kind"]==QJsonValue("gap")&&v["reason"]!=QJsonValue("captureStarted");++next;lastStore=store;lastMono=mono;c.write(project::RecoveryObservationPackageCodec::descriptor().participantId,project::RecoveryObservationPackageCodec::encode(v));
        });
        if(s.recordSchemaVersion==2&&!lastFence&&s.lastFenceSequence&&s.lastFenceSequence<lower){const auto p=archivedPosition(s.lastFenceSequence);require((p["kind"]==QJsonValue("clockFence")||p["kind"]==QJsonValue("sourceValidity"))&&p["context"]==QJsonValue(s.context)&&p["monotonicNanos"]==QJsonValue(QString::number(s.lastFenceMonotonicNanos)));lastFence=s.lastFenceSequence;lastFenceMono=s.lastFenceMonotonicNanos;}
        require(lastFence==s.lastFenceSequence&&lastFenceMono==s.lastFenceMonotonicNanos,"PACKAGE_SNAPSHOT_OBSERVATION_FENCE_HEAD_INVALID");
        require(next==s.nextSequence&&lastStore==s.lastStoreSequence&&lastMono==s.lastMonotonicNanos&&closed==s.captureClosed,QStringLiteral("PACKAGE_SNAPSHOT_OBSERVATION_COVERAGE_INVALID"));
    }
    c.scan(QStringLiteral("SELECT boundary_id,stream_id,next_sequence,anchor_ordinal,boundary_json,boundary_sha256 FROM recovery_observation_boundaries ORDER BY boundary_id"),[&](QSqlQuery &q){
        const auto raw=q.value(4).toByteArray();const auto b=object(raw);require(R::boundary(b)&&R::encode(b)==raw&&R::digest(b)==q.value(5).toByteArray());
        const auto cursor=b["cursor"].toObject();require(b["boundaryId"]==QJsonValue(q.value(0).toString())&&cursor["streamId"]==QJsonValue(q.value(1).toString())&&cursor["nextSequence"]==QJsonValue(q.value(2).toString()));
        c.write(project::RecoveryObservationBoundaryPackageCodec::descriptor().participantId,project::RecoveryObservationBoundaryPackageCodec::encode({b,number(q.value(3))}));
    });
    c.scan(QStringLiteral("SELECT operation_json,operation_sha256,operation_id,project_id,node_id,stream_id,start_boundary_id,end_boundary_id FROM recovery_observation_operations ORDER BY operation_id"),[&](QSqlQuery &q){
        const auto raw=q.value(0).toByteArray();alarm::ObservationRecoveryOperation r;require(digest(raw)==q.value(1).toByteArray()&&alarm::decodeObservationRecoveryOperation(raw,&r));
        require(r.operationId==q.value(2).toString()&&r.projectId==q.value(3).toString()&&r.nodeId==q.value(4).toString()&&r.report.streamId==q.value(5).toString()
            &&r.report.startBoundaryId==q.value(6).toString()&&r.report.endBoundaryId==q.value(7).toString());
        c.write(project::RecoveryObservationOperationPackageCodec::descriptor().participantId,project::RecoveryObservationOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT installation_json,installation_sha256,installation_id,operation_id,project_id,node_id FROM recovery_observation_installations ORDER BY installation_id"),[&](QSqlQuery &q){
        const auto raw=q.value(0).toByteArray();alarm::ObservationRecoveryInstallation r;require(digest(raw)==q.value(1).toByteArray()&&alarm::decodeObservationRecoveryInstallation(raw,&r));
        require(r.installationId==q.value(2).toString()&&r.operationId==q.value(3).toString()&&r.projectId==q.value(4).toString()&&r.nodeId==q.value(5).toString());
        c.write(project::RecoveryObservationInstallationPackageCodec::descriptor().participantId,project::RecoveryObservationInstallationPackageCodec::encode(r));
    });
}
}
