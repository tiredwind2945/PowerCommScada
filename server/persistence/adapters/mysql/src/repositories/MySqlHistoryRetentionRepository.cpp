#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/history/HistorySample.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "../infrastructure/HistoryRetentionStoragePrivate.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <tuple>
namespace powercommscada::persistence::mysql {
using namespace history_retention_storage;

class MySqlHistoryRetentionRepository::Impl:public event_storage::Connection {};
MySqlHistoryRetentionRepository::MySqlHistoryRetentionRepository(std::unique_ptr<Impl> p):m_impl(std::move(p)){}
MySqlHistoryRetentionRepository::~MySqlHistoryRetentionRepository()=default;
DbResult<std::unique_ptr<MySqlHistoryRetentionRepository>> MySqlHistoryRetentionRepository::connect(const MySqlProbeConfig &config,QStringView password) {
    using R=DbResult<std::unique_ptr<MySqlHistoryRetentionRepository>>;auto p=std::make_unique<Impl>();if(!p->open(config,password))return R::failure(history_retention::error(DbErrorCode::Unavailable,"HISTORY_RETENTION_CONNECT_FAILED"));
    return R::success(std::unique_ptr<MySqlHistoryRetentionRepository>(new MySqlHistoryRetentionRepository(std::move(p))));
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::boundary(const Key &key) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!history::validateHistoryRetentionKey(key))return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_KEY_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));
    auto current=head(db,key);db.rollback();return current?R::success(history::historyRetentionHeadJson(current.value())):R::failure(current.error());
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::inspect(const Key &key) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!history::validateHistoryRetentionKey(key))return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_KEY_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));
    auto finish=[&](DbError e){db.rollback();return R::failure(e);};
    auto guard=lockGuard(db);if(!guard)return finish(guard.error());auto current=head(db,key);if(!current)return finish(current.error());auto blocked=blockers(db,key);if(!blocked)return finish(blocked.error());
    QJsonArray reasons;for(const auto &reason:blocked.value())reasons.append(reason);
    if(!current.value().enabled)reasons.append("retentionDisabled");
    auto result=history::historyRetentionHeadJson(current.value());result["blockers"]=reasons;
    result["projectId"]=key.projectId;result["pointId"]=key.pointId;result["kind"]=key.kind;
    result["cleanupEligible"]=reasons.isEmpty();
    QSqlQuery watermarks(db);watermarks.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ s.node_id,s.stream_id,s.next_sequence,COALESCE(h.next_sequence,1),COALESCE(a.next_sequence,1) FROM event_input_streams s LEFT JOIN event_consumer_checkpoints h ON h.project_id=s.project_id AND h.node_id=s.node_id AND h.stream_id=s.stream_id AND h.consumer_id='history-events-v1' LEFT JOIN event_consumer_checkpoints a ON a.project_id=s.project_id AND a.node_id=s.node_id AND a.stream_id=s.stream_id AND a.consumer_id='alarm-events-v1' WHERE s.project_id=? ORDER BY s.node_id,s.stream_id LIMIT 65 FOR UPDATE"));watermarks.addBindValue(key.projectId);
    if(!watermarks.exec())return finish(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_WATERMARK_UNAVAILABLE"));
    QJsonArray positions;while(watermarks.next()) {
        if(positions.size()>=64)return finish(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_WATERMARK_BUDGET"));
        positions.append(QJsonObject{{"nodeId",watermarks.value(0).toString()},{"streamId",watermarks.value(1).toString()},
            {"sourceNext",watermarks.value(2).toString()},{"historyNext",watermarks.value(3).toString()},{"alarmNext",watermarks.value(4).toString()}});
    }
    result["consumerWatermarks"]=positions;
    QSqlQuery volume(db);volume.prepare(key.kind==u"soe"?QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ COUNT(*),COALESCE(SUM(OCTET_LENGTH(sample_bytes)),0) FROM history_event_samples WHERE project_id=? AND point_id=?")
        :QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ COUNT(*),COALESCE(SUM(OCTET_LENGTH(sample_bytes)),0) FROM history_samples WHERE project_id=? AND point_id=?"));volume.addBindValue(key.projectId);volume.addBindValue(key.pointId);
    if(!volume.exec()||!volume.next())return finish(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_VOLUME_UNAVAILABLE"));
    quint64 retainedRows=volume.value(0).toULongLong(),retainedBytes=volume.value(1).toULongLong();
    if(key.kind==u"history") {QSqlQuery calculatedVolume(db);calculatedVolume.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ COUNT(*),COALESCE(SUM(OCTET_LENGTH(sample_bytes)),0) FROM calculated_history_samples WHERE project_id=? AND point_id=?"));calculatedVolume.addBindValue(key.projectId);calculatedVolume.addBindValue(key.pointId);if(!calculatedVolume.exec()||!calculatedVolume.next())return finish(error(DbErrorCode::Unavailable,"CALCULATED_HISTORY_VOLUME_UNAVAILABLE"));
        const auto count=calculatedVolume.value(0).toULongLong(),bytes=calculatedVolume.value(1).toULongLong();if(count>std::numeric_limits<quint64>::max()-retainedRows||bytes>std::numeric_limits<quint64>::max()-retainedBytes)return finish(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_VOLUME_OVERFLOW"));retainedRows+=count;retainedBytes+=bytes;}
    result["retainedRows"]=QString::number(retainedRows);result["retainedPayloadBytes"]=QString::number(retainedBytes);
    QSqlQuery baseline(db);baseline.prepare(QStringLiteral("SELECT record_bytes FROM history_retention_baselines WHERE project_id=? AND point_id=? AND kind=?"));bindKey(baseline,key);
    if(!baseline.exec())return finish(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BASELINE_UNAVAILABLE"));
    result["baselinePresent"]=false;
    if(baseline.next()) {
        Record record;if(!history::decodeHistoryRetentionRecord(baseline.value(0).toByteArray(),&record)||record.tableKind!=u"baseline"||record.projectId!=key.projectId||record.pointId!=key.pointId||record.kind!=key.kind)
            return finish(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_BASELINE_INVALID"));
        const auto bytes=QByteArray::fromBase64(record.payload["sampleBase64"].toString().toLatin1());
        if(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=record.payload["sampleSha256"].toString().toLatin1())return finish(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_BASELINE_INVALID"));
        result["baselinePresent"]=true;result["baselineSha256"]=record.payload["sampleSha256"];
    }
    db.rollback();return R::success(result);
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::configure(const Key &key,quint64 expected,bool enabled,quint32 days,const history::HistoryRetentionAuthorizer &authorize) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!history::validateHistoryRetentionKey(key)||!days||days>36500||!authorize)return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_CONFIG_INVALID"));
    auto auth=authorize();if(!auth.allowed)return R::failure(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));
    auto fail=[&](DbError e){db.rollback();return R::failure(e);};
    auto guard=lockGuard(db);if(!guard)return fail(guard.error());auto current=head(db,key);if(!current)return fail(current.error());
    auto h=current.value();if(h.rowVersion!=expected||expected==std::numeric_limits<quint64>::max())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_VERSION_CONFLICT"));
    auto projectDays=key.kind==u"history"?projectRetentionDays(db,key.projectId):DbResult<std::optional<quint32>>::success(std::nullopt);if(!projectDays)return fail(projectDays.error());if(projectDays.value()&&*projectDays.value()!=days)return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PROJECT_PERIOD_REQUIRED"));
    h.enabled=enabled;h.retentionDays=days;++h.rowVersion;auto saved=writeHead(db,h);if(!saved)return fail(saved.error());
    const auto latest=authorize();if(!latest.allowed||latest.actorId!=auth.actorId)return fail(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto recorded=audit(db,key,latest,"history.retention.configure",{},0);if(!recorded)return fail(recorded.error());
    if(!db.commit())return R::failure(error(DbErrorCode::CommitResultUnknown,"HISTORY_RETENTION_CONFIG_UNKNOWN"));
    return R::success(history::historyRetentionHeadJson(h));
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::prepare(const Key &key,QString operationId,quint64 expected,const history::HistoryRetentionAuthorizer &authorize) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!history::validateHistoryRetentionKey(key)||!event_storage::id(operationId)||!authorize)return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PREPARE_INVALID"));
    auto auth=authorize();if(!auth.allowed)return R::failure(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));
    auto fail=[&](DbError e){db.rollback();return R::failure(e);};auto guard=lockGuard(db);if(!guard)return fail(guard.error());
    auto existing=loadOperation(db,key.projectId,operationId);
    if(existing) {const auto &r=existing.value();if(r.pointId!=key.pointId||r.kind!=key.kind||r.payload["actorId"]!=auth.actorId||r.payload["headVersion"].toString()!=QString::number(expected))return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_OPERATION_CONFLICT"));db.rollback();return R::success(recordJson(r));}
    if(existing.error().code!=DbErrorCode::NotFound)return fail(existing.error());
    auto current=head(db,key);if(!current)return fail(current.error());if(!current.value().enabled||current.value().rowVersion!=expected)return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_DISABLED_OR_CHANGED"));
    auto blocked=blockers(db,key);if(!blocked)return fail(blocked.error());if(!blocked.value().isEmpty())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PROTECTED"));
    const auto now=QDateTime::currentDateTimeUtc();realtime::UtcInstant cutoff{now.addDays(-qint64(current.value().retentionDays)).toSecsSinceEpoch(),0};
    if(current.value().retainedFrom&&before(cutoff,*current.value().retainedFrom))return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_CUTOFF_REVERSED"));
    auto selected=candidates(db,key,cutoff);if(!selected)return fail(selected.error());auto rows=selected.takeValue();
    if(rows.size()>1000) {cutoff=rows[1000].received;while(!rows.isEmpty()&&!before(rows.last().received,cutoff))rows.removeLast();if(rows.isEmpty())return fail(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_SAME_TIME_BUDGET"));}
    Record record{"operation",key.projectId,key.pointId,key.kind,operationId,{{"actorId",auth.actorId},{"headVersion",QString::number(expected)},
        {"cutoff",at(cutoff)},{"candidateCount",QString::number(rows.size())},{"candidateSha256",digest(rows)},
        {"state","planned"},{"createdAt",now.toString(Qt::ISODateWithMs)},{"expiresAt",now.addSecs(120).toString(Qt::ISODateWithMs)},{"deletedCount","0"}}};
    const auto bytes=history::encodeHistoryRetentionRecord(record);if(bytes.isEmpty())return fail(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_OPERATION_INVALID"));
    QSqlQuery insert(db);insert.prepare(QStringLiteral("INSERT INTO history_retention_operations(project_id,operation_id,actor_id,operation_state,record_bytes) VALUES (?,?,?,'planned',?)"));insert.addBindValue(key.projectId);insert.addBindValue(operationId);insert.addBindValue(auth.actorId);insert.addBindValue(bytes);
    if(!insert.exec())return fail(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PLAN_SAVE_FAILED"));
    const auto latest=authorize();if(!latest.allowed||latest.actorId!=auth.actorId)return fail(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto recorded=audit(db,key,latest,"history.retention.prepare",operationId,rows.size());if(!recorded)return fail(recorded.error());
    if(!db.commit())return R::failure(error(DbErrorCode::CommitResultUnknown,"HISTORY_RETENTION_PLAN_UNKNOWN"));return R::success(recordJson(record));
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::execute(QStringView project,QStringView operationId,const history::HistoryRetentionAuthorizer &authorize) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!event_storage::id(project)||!event_storage::id(operationId)||!authorize)return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_EXECUTE_INVALID"));
    const auto auth=authorize();if(!auth.allowed)return R::failure(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto &db=m_impl->db;history_retention::CaptureLease captureProtection(db);auto captureLock=captureProtection.acquire(false);if(!captureLock)return R::failure(captureLock.error());
    if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));auto fail=[&](DbError e){db.rollback();return R::failure(e);};
    auto guard=lockGuard(db);if(!guard)return fail(guard.error());auto loaded=loadOperation(db,project,operationId);if(!loaded)return fail(loaded.error());auto record=loaded.takeValue();
    if(record.payload["actorId"]!=auth.actorId)return fail(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_OWNER_MISMATCH"));
    if(record.payload["state"]==QJsonValue("completed")){db.rollback();return R::success(recordJson(record));}
    if(record.payload["state"]!=QJsonValue("planned")||QDateTime::currentDateTimeUtc()>=QDateTime::fromString(record.payload["expiresAt"].toString(),Qt::ISODateWithMs))return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PLAN_EXPIRED"));
    const Key key{record.projectId,record.pointId,record.kind};auto current=head(db,key);if(!current)return fail(current.error());
    if(!current.value().enabled||current.value().rowVersion!=record.payload["headVersion"].toString().toULongLong())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_VERSION_CONFLICT"));
    auto blocked=blockers(db,key);if(!blocked)return fail(blocked.error());if(!blocked.value().isEmpty())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PROTECTED"));
    const auto cutoff=time(record.payload["cutoff"]);
    if(key.kind==u"history"&&!retentionCutoffAllowed(cutoff,current.value().retentionDays))return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PROJECT_PERIOD_CHANGED"));
    auto selected=candidates(db,key,cutoff);if(!selected)return fail(selected.error());const auto &rows=selected.value();
    if(rows.size()>1000||record.payload["candidateCount"].toString()!=QString::number(rows.size())||record.payload["candidateSha256"].toString()!=digest(rows))return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_CANDIDATES_CHANGED"));
    if(!rows.isEmpty()) {
        const auto &last=rows.last();Record baseline{"baseline",key.projectId,key.pointId,key.kind,{},{{"retainedFrom",at(cutoff)},
            {"sampleBase64",QString::fromLatin1(last.bytes.toBase64())},{"sampleSha256",QString::fromLatin1(QCryptographicHash::hash(last.bytes,QCryptographicHash::Sha256).toHex())}}};
        QSqlQuery save(db);save.prepare(QStringLiteral("INSERT INTO history_retention_baselines(project_id,point_id,kind,record_bytes) VALUES (?,?,?,?) ON DUPLICATE KEY UPDATE record_bytes=VALUES(record_bytes)"));bindKey(save,key);save.addBindValue(history::encodeHistoryRetentionRecord(baseline));
        if(!save.exec())return fail(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BASELINE_FAILED"));
    }
    QSqlQuery remove(db);remove.prepare(key.kind==u"soe"?QStringLiteral("DELETE FROM history_event_samples WHERE project_id=? AND point_id=? AND (received_seconds,received_nanos)<(?,?)")
        :QStringLiteral("DELETE FROM history_samples WHERE project_id=? AND point_id=? AND (received_seconds,received_nanos)<(?,?)"));
    remove.addBindValue(key.projectId);remove.addBindValue(key.pointId);remove.addBindValue(cutoff.seconds);remove.addBindValue(cutoff.nanos);
    if(!remove.exec())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_DELETE_COUNT_CHANGED"));
    qint64 removed=remove.numRowsAffected();if(key.kind==u"history") {QSqlQuery calculatedRemove(db);calculatedRemove.prepare(QStringLiteral("DELETE FROM calculated_history_samples WHERE project_id=? AND point_id=? AND (calculated_seconds,calculated_nanos)<(?,?)"));calculatedRemove.addBindValue(key.projectId);calculatedRemove.addBindValue(key.pointId);calculatedRemove.addBindValue(cutoff.seconds);calculatedRemove.addBindValue(cutoff.nanos);if(!calculatedRemove.exec())return fail(error(DbErrorCode::Conflict,"CALCULATED_HISTORY_DELETE_FAILED"));removed+=calculatedRemove.numRowsAffected();}
    if(removed!=rows.size())return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_DELETE_COUNT_CHANGED"));
    auto h=current.value();if(h.rowVersion==std::numeric_limits<quint64>::max())return fail(error(DbErrorCode::CapacityExceeded,"HISTORY_RETENTION_VERSION_EXHAUSTED"));
    ++h.rowVersion;h.retainedFrom=cutoff;auto saved=writeHead(db,h);if(!saved)return fail(saved.error());
    record.payload["state"]="completed";record.payload["deletedCount"]=QString::number(rows.size());
    QSqlQuery done(db);done.prepare(QStringLiteral("UPDATE history_retention_operations SET operation_state='completed',record_bytes=? WHERE project_id=? AND operation_id=? AND operation_state='planned'"));done.addBindValue(history::encodeHistoryRetentionRecord(record));done.addBindValue(project.toString());done.addBindValue(operationId.toString());
    if(!done.exec()||done.numRowsAffected()!=1)return fail(error(DbErrorCode::Conflict,"HISTORY_RETENTION_OPERATION_CHANGED"));
    const auto latest=authorize();if(!latest.allowed||latest.actorId!=auth.actorId)return fail(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_FORBIDDEN"));
    auto recorded=audit(db,key,latest,"history.retention.execute",operationId.toString(),rows.size());if(!recorded)return fail(recorded.error());
    auto protectedCommit=captureProtection.verify();if(!protectedCommit)return fail(protectedCommit.error());
    if(!db.commit()){db.close();return R::failure(error(DbErrorCode::CommitResultUnknown,"HISTORY_RETENTION_COMMIT_UNKNOWN"));}return R::success(recordJson(record));
}
DbResult<QJsonObject> MySqlHistoryRetentionRepository::operation(QStringView project,QStringView id) {
    using R=DbResult<QJsonObject>;if(!m_impl->owner.verifyAccess(u"history-retention")||!event_storage::id(project)||!event_storage::id(id))return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_OPERATION_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));auto r=loadOperation(db,project,id);db.rollback();return r?R::success(recordJson(r.value())):R::failure(r.error());
}
DbResult<void> MySqlHistoryRetentionRepository::pin(QString id,QString project,QString ownerKind,QString ownerId) {
    using R=DbResult<void>;Record record{"pin",project,{},"all",id,{{"ownerId",ownerId},{"ownerKind",ownerKind},{"createdAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"state","active"}}};
    auto bytes=history::encodeHistoryRetentionRecord(record);if(!m_impl->owner.verifyAccess(u"history-retention-pin")||bytes.isEmpty())return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PIN_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));auto guard=lockGuard(db);if(!guard){db.rollback();return guard;}
    QSqlQuery existing(db);existing.prepare(QStringLiteral("SELECT record_bytes FROM history_retention_pins WHERE pin_id=? FOR UPDATE"));existing.addBindValue(id);
    if(!existing.exec()){db.rollback();return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PIN_FAILED"));}
    if(existing.next()) {Record old;const bool same=history::decodeHistoryRetentionRecord(existing.value(0).toByteArray(),&old)&&old.projectId==project&&old.payload["ownerId"]==ownerId&&old.payload["ownerKind"]==ownerKind&&old.payload["state"]==QJsonValue("active");db.rollback();return same?R::success():R::failure(error(DbErrorCode::Conflict,"HISTORY_RETENTION_PIN_CONFLICT"));}
    existing.finish();QSqlQuery q(db);q.prepare(QStringLiteral("INSERT INTO history_retention_pins(pin_id,project_id,pin_state,record_bytes) VALUES (?,?,'active',?)"));q.addBindValue(id);q.addBindValue(project.isEmpty()?QStringLiteral("instance-retention-guard"):project);q.addBindValue(bytes);
    if(!q.exec()){db.rollback();return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PIN_FAILED"));}
    if(!db.commit())return R::failure(error(DbErrorCode::CommitResultUnknown,"HISTORY_RETENTION_PIN_UNKNOWN"));return R::success();
}
DbResult<void> MySqlHistoryRetentionRepository::releasePin(QStringView id,QStringView owner) {
    using R=DbResult<void>;if(!m_impl->owner.verifyAccess(u"history-retention-pin")||!event_storage::id(id)||!event_storage::id(owner))return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PIN_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_BEGIN_FAILED"));auto guard=lockGuard(db);if(!guard){db.rollback();return guard;}
    QSqlQuery q(db);q.prepare(QStringLiteral("SELECT record_bytes FROM history_retention_pins WHERE pin_id=? FOR UPDATE"));q.addBindValue(id.toString());
    if(!q.exec()||!q.next()){db.rollback();return R::failure(error(DbErrorCode::NotFound,"HISTORY_RETENTION_PIN_NOT_FOUND"));}
    Record record;if(!history::decodeHistoryRetentionRecord(q.value(0).toByteArray(),&record)||record.payload["ownerId"]!=owner.toString()){db.rollback();return R::failure(error(DbErrorCode::PermissionDenied,"HISTORY_RETENTION_PIN_OWNER_MISMATCH"));}
    if(record.payload["state"]==QJsonValue("released")){db.rollback();return R::success();}
    record.payload["state"]="released";q.finish();QSqlQuery update(db);update.prepare(QStringLiteral("UPDATE history_retention_pins SET pin_state='released',record_bytes=? WHERE pin_id=?"));update.addBindValue(history::encodeHistoryRetentionRecord(record));update.addBindValue(id.toString());
    if(!update.exec()){db.rollback();return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PIN_RELEASE_FAILED"));}
    if(!db.commit())return R::failure(error(DbErrorCode::CommitResultUnknown,"HISTORY_RETENTION_PIN_RELEASE_UNKNOWN"));return R::success();
}
}
