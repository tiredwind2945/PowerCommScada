#pragma once
#include "HistoryRetentionPrivate.h"
#include "powercommscada/history/RetentionTask.h"
#include "powercommscada/project/RetentionTaskPackageCodec.h"
#include <QSqlQuery>
#include <QCryptographicHash>
#include <QJsonDocument>
namespace powercommscada::persistence::mysql::retention_task {
using Record=history::RetentionTaskRecord;
inline DbError error(DbErrorCode code,const char *reason){return {code,QStringLiteral("持久保留任务未完成，请查原任务及原分块"),QString::fromLatin1(reason),false};}
// All callers acquire history_retention::lockGuard before this function when
// using lock=true. The independent head does not fabricate an original source.
inline DbResult<Record> rawHead(QSqlDatabase &db,const history::RetentionTarget &target,bool lock=true){
    using R=DbResult<Record>;if(!history::rawRetentionTarget(target)||!history::validateRetentionTarget(target))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_TARGET_INVALID"));
    const auto key=history::retentionTargetKey(target);QSqlQuery q(db);q.prepare(QStringLiteral("SELECT row_version,record_bytes FROM history_retention_raw_heads WHERE target_key=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}));q.addBindValue(key);
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RAW_HEAD_UNAVAILABLE"));
    if(!q.next())return R::success({"rawHead",key,target,1,{{"retainedFrom","1"},{"sourceNextSequence","1"},{"baselineSha256",""},{"lastTaskId",""},{"lastChunkId",""}}});
    Record r;if(!history::decodeRetentionTaskRecord(q.value(1).toByteArray(),&r)||r.recordType!=u"rawHead"||r.recordId!=key||history::retentionTargetKey(r.target)!=key||r.rowVersion!=q.value(0).toULongLong())return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RAW_HEAD_INVALID"));return R::success(std::move(r));
}
inline DbResult<std::optional<Record>> rawBaseline(QSqlDatabase &db,const history::RetentionTarget &target,bool lock=true){
    using R=DbResult<std::optional<Record>>;const auto key=history::retentionTargetKey(target);QSqlQuery q(db);q.prepare(QStringLiteral("SELECT row_version,record_bytes FROM history_retention_raw_baselines WHERE target_key=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}));q.addBindValue(key);
    if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RAW_BASELINE_UNAVAILABLE"));if(!q.next())return R::success(std::nullopt);Record r;
    if(!history::decodeRetentionTaskRecord(q.value(1).toByteArray(),&r)||r.recordType!=u"rawBaseline"||r.recordId!=key||history::retentionTargetKey(r.target)!=key||r.rowVersion!=q.value(0).toULongLong())return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RAW_BASELINE_INVALID"));return R::success(std::move(r));
}
}
namespace powercommscada::persistence::mysql::retention_task {
inline DbResult<std::optional<Record>> verifiedRawBaseline(QSqlDatabase &db,const history::RetentionTarget &target){
    using R=DbResult<std::optional<Record>>;auto h=rawHead(db,target);if(!h)return R::failure(h.error());auto b=rawBaseline(db,target);if(!b)return b;const auto lower=h.value().payload["retainedFrom"].toString().toULongLong();if(lower==1)return b.value()?R::failure(error(DbErrorCode::InvalidData,"RETENTION_UNEXPECTED_BASELINE")):R::success(std::nullopt);if(!b.value()||project::RetentionTaskPackageCodec::encode(*b.value()).isEmpty()||b.value()->payload["retainedFrom"].toString().toULongLong()!=lower||h.value().payload["baselineSha256"].toString()!=QString::fromLatin1(QCryptographicHash::hash(history::encodeRetentionTaskRecord(*b.value()),QCryptographicHash::Sha256).toHex()))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_BASELINE_PROOF_MISMATCH"));return b;
}
}
namespace powercommscada::persistence::mysql::retention_task {
// Caller holds the common retention guard in its transaction. An immutable
// archival event is checked against retained raw bytes or its committed leaf.
inline DbResult<void> matchesRetainedEventSource(QSqlDatabase &db,const history::RetentionTarget &t,quint64 sequence,const QJsonObject &event){using R=DbResult<void>;const auto bytes=QJsonDocument(event).toJson(QJsonDocument::Compact);QSqlQuery q(db);q.prepare("SELECT event_bytes FROM event_inputs WHERE project_id=? AND node_id=? AND stream_id=? AND sequence=?");q.addBindValue(t.projectId);q.addBindValue(t.nodeId);q.addBindValue(t.streamId);q.addBindValue(QString::number(sequence));if(!q.exec())return R::failure(error(DbErrorCode::Unavailable,"EVENT_SOURCE_PROOF_UNAVAILABLE"));if(q.next())return q.value(0).toByteArray()==bytes?R::success():R::failure(error(DbErrorCode::InvalidData,"EVENT_SOURCE_BYTES_MISMATCH"));q.finish();auto baseline=verifiedRawBaseline(db,t);if(!baseline)return R::failure(baseline.error());if(!baseline.value()||sequence>=baseline.value()->payload["retainedFrom"].toString().toULongLong())return R::failure(error(DbErrorCode::InvalidData,"EVENT_SOURCE_OR_RETAINED_PROOF_MISSING"));q.prepare("SELECT e.record_bytes,c.record_bytes FROM history_retention_evidence e JOIN history_retention_chunks c ON c.chunk_id=e.chunk_id WHERE e.target_key=? AND e.sequence=?");q.addBindValue(history::retentionTargetKey(t));q.addBindValue(QString::number(sequence));if(!q.exec()||!q.next())return R::failure(error(DbErrorCode::InvalidData,"EVENT_RETAINED_LEAF_MISSING"));Record leaf,chunk;if(!history::decodeRetentionTaskRecord(q.value(0).toByteArray(),&leaf)||!history::decodeRetentionTaskRecord(q.value(1).toByteArray(),&chunk)||leaf.recordType!=u"evidence"||chunk.recordType!=u"chunk"||history::retentionTargetKey(leaf.target)!=history::retentionTargetKey(t)||history::retentionTargetKey(chunk.target)!=history::retentionTargetKey(t)||(chunk.payload["state"]!=QJsonValue("committed")&&chunk.payload["state"]!=QJsonValue("archived"))||leaf.payload["chunkId"]!=QJsonValue(chunk.recordId)||leaf.payload["sequence"]!=QJsonValue(QString::number(sequence))||sequence<chunk.payload["from"].toString().toULongLong()||sequence>=chunk.payload["through"].toString().toULongLong()||leaf.payload["recordSha256"].toString().toLatin1()!=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()||leaf.payload["recordBytes"]!=QJsonValue(QString::number(bytes.size())))return R::failure(error(DbErrorCode::InvalidData,"EVENT_RETAINED_LEAF_CONTENT_MISMATCH"));return R::success();}
}
