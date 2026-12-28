#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include "../infrastructure/EventWriteGuardPrivate.h"
#include "../infrastructure/RetentionTaskPrivate.h"
#include <QJsonDocument>
#include <limits>
#include <optional>
namespace powercommscada::persistence::mysql {
using namespace event_storage;
// Match the backup/recovery contract for history. Alarm recovery retains its
// independently sized state and advances it through its own transaction.
constexpr qsizetype MaximumHistoryCheckpointBytes = 8 * 1024 * 1024;
class MySqlEventConsumerRepository::Impl : public Connection {};
MySqlEventConsumerRepository::MySqlEventConsumerRepository(std::unique_ptr<Impl> p) : m_impl(std::move(p)) {}
MySqlEventConsumerRepository::~MySqlEventConsumerRepository() = default;
DbResult<std::unique_ptr<MySqlEventConsumerRepository>> MySqlEventConsumerRepository::connect(const MySqlProbeConfig &config, QStringView password) {
    using R = DbResult<std::unique_ptr<MySqlEventConsumerRepository>>;
    auto p = std::make_unique<Impl>();
    if (!p->open(config, password)) return R::failure(error());
    return R::success(std::unique_ptr<MySqlEventConsumerRepository>(new MySqlEventConsumerRepository(std::move(p))));
}
DbResult<QVector<event::EventStreamId>> MySqlEventConsumerRepository::pendingStreams(
    QStringView consumerId, std::optional<event::EventStreamId> after, int limit) {
    using R = DbResult<QVector<event::EventStreamId>>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("event-consumer"));
    if (!access) return R::failure(access.error());
    if (!consumer(consumerId) || limit < 1 || limit > 100 || (after && !stream(*after))) return R::failure(error(DbErrorCode::InvalidData));
    QString sql = QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ s.project_id,s.node_id,s.stream_id,s.next_sequence,COALESCE(c.next_sequence,1) "
        "FROM event_input_streams s LEFT JOIN event_consumer_checkpoints c "
        "ON c.project_id=s.project_id AND c.node_id=s.node_id AND c.stream_id=s.stream_id AND c.consumer_id=? "
        "WHERE s.next_sequence<>COALESCE(c.next_sequence,1) ");
    if (after) sql += QStringLiteral("AND (s.project_id,s.node_id,s.stream_id) > (?,?,?) ");
    sql += QStringLiteral("ORDER BY s.project_id,s.node_id,s.stream_id LIMIT ?");
    QSqlQuery q(m_impl->db); q.prepare(sql); q.addBindValue(consumerId.toString());
    if (after) bindStream(q, *after);
    q.addBindValue(limit);
    if (!q.exec()) return R::failure(sqlError(q.lastError()));
    QVector<event::EventStreamId> result;
    while (q.next()) {
        event::EventStreamId s{q.value(0).toString(),q.value(1).toString(),q.value(2).toString()};
        if (!stream(s) || !q.value(4).toULongLong() || q.value(4).toULongLong() > q.value(3).toULongLong()) return R::failure(error(DbErrorCode::InvalidData));
        result.push_back(std::move(s));
    }
    return R::success(std::move(result));
}
namespace {
// Reading a page only needs to exclude cleanup. Keep the original lock order
// (guard, retained head/baseline, stream/checkpoint) and all per-stream locks.
// Bootstrapping the guard and repairing a retired checkpoint are writes: both
// restart once under the exclusive guard, with no evidence from the first read.
// nullopt requests that restart and is returned only after a clean rollback.
std::optional<DbResult<event::EventConsumerPage>> readConsumerPage(QSqlDatabase &db, QStringView consumerId,
    const event::EventStreamId &s, int limit, bool exclusive)
{
    using R = DbResult<event::EventConsumerPage>;
    if (!db.transaction()) return R::failure(error());
    const auto fail = [&](DbError e) {
        if (!db.rollback()) db.close();
        return R::failure(std::move(e));
    };
    const auto restartExclusive = [&]() -> std::optional<R> {
        if (!db.rollback()) { db.close(); return R::failure(error()); }
        return std::nullopt;
    };
    const auto guard = exclusive ? history_retention::lockGuard(db)
        : history_retention::lockExistingGuard(db,history_retention::GuardMode::SharedAppend);
    if (!guard) {
        if (!exclusive && guard.error().diagnosticCode == u"HISTORY_RETENTION_GUARD_MISSING")
            return restartExclusive();
        return fail(guard.error());
    }
    const history::RetentionTarget target{"eventInputs",s.projectId,{},s.nodeId,s.streamId};
    // verifiedRawBaseline already locks and checks the head. A missing
    // baseline is valid only for an intact prefix beginning at sequence 1.
    const auto baseline = retention_task::verifiedRawBaseline(db,target);
    if (!baseline) return fail(baseline.error());
    const quint64 lower = baseline.value()
        ? baseline.value()->payload["retainedFrom"].toString().toULongLong() : 1;
    QSqlQuery checkpoint(db);
    checkpoint.prepare(QStringLiteral("SELECT s.next_sequence,c.next_sequence,c.row_version,c.state_bytes FROM event_input_streams s "
        "LEFT JOIN event_consumer_checkpoints c ON c.project_id=s.project_id AND c.node_id=s.node_id AND c.stream_id=s.stream_id AND c.consumer_id=? "
        "WHERE s.project_id=? AND s.node_id=? AND s.stream_id=? FOR UPDATE"));
    checkpoint.addBindValue(consumerId.toString()); bindStream(checkpoint,s);
    if (!checkpoint.exec()) return fail(sqlError(checkpoint.lastError()));
    if (!checkpoint.next()) return fail(error(DbErrorCode::NotFound));
    const quint64 high = checkpoint.value(0).toULongLong();
    event::EventConsumerPage result; result.checkpoint.stream=s; result.checkpoint.consumerId=consumerId.toString();
    if (!checkpoint.value(1).isNull()) {
        result.checkpoint.nextSequence=checkpoint.value(1).toULongLong();
        result.checkpoint.rowVersion=checkpoint.value(2).toULongLong();
        result.checkpoint.stateBytes=checkpoint.value(3).toByteArray();
        if (!result.checkpoint.rowVersion) return fail(error(DbErrorCode::InvalidData));
    }
    checkpoint.finish();result.checkpoint.retainedFrom=lower;
    if(result.checkpoint.nextSequence<lower){
        if (!exclusive) return restartExclusive();
        if(!baseline.value())return fail(retention_task::error(DbErrorCode::InvalidData,"EVENT_RETAINED_BASELINE_MISSING"));QJsonObject proof;for(const auto &v:baseline.value()->payload["consumers"].toArray())if(v.toObject()["consumerId"]==QJsonValue(consumerId.toString()))proof=v.toObject();if(proof.isEmpty())return fail(retention_task::error(DbErrorCode::InvalidData,"EVENT_RETAINED_CONSUMER_MISSING"));
        const auto next=proof["nextSequence"].toString().toULongLong();if(next<lower||next>high)return fail(retention_task::error(DbErrorCode::InvalidData,"EVENT_RETAINED_CONSUMER_INVALID"));const auto bytes=QByteArray::fromBase64(proof["checkpointBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);const auto version=result.checkpoint.rowVersion+1;QSqlQuery restore(db);restore.prepare("INSERT INTO event_consumer_checkpoints(project_id,node_id,stream_id,consumer_id,next_sequence,row_version,state_bytes) VALUES (?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE next_sequence=VALUES(next_sequence),row_version=VALUES(row_version),state_bytes=VALUES(state_bytes)");bindStream(restore,s);restore.addBindValue(consumerId.toString());restore.addBindValue(QString::number(next));restore.addBindValue(QString::number(version));restore.addBindValue(bytes.isNull()?QByteArray(""):bytes);if(!restore.exec())return fail(sqlError(restore.lastError()));result.checkpoint.nextSequence=next;result.checkpoint.rowVersion=version;result.checkpoint.stateBytes=bytes;
    }
    if (!high || !result.checkpoint.nextSequence || result.checkpoint.nextSequence>high
        || result.checkpoint.stateBytes.size()>(consumerId==u"history-events-v1"?MaximumHistoryCheckpointBytes:MaximumStateBytes)) return fail(error(DbErrorCode::InvalidData));
    QSqlQuery events(db);
    events.prepare(QStringLiteral("SELECT sequence,event_id,event_bytes FROM event_inputs WHERE project_id=? AND node_id=? AND stream_id=? "
        "AND sequence>=? AND sequence<? ORDER BY sequence LIMIT ?"));
    bindStream(events,s);events.addBindValue(QString::number(result.checkpoint.nextSequence));events.addBindValue(QString::number(high));events.addBindValue(limit);
    if (!events.exec()) return fail(sqlError(events.lastError()));
    quint64 next=result.checkpoint.nextSequence; qsizetype bytes=0;
    while (events.next()) {
        const auto raw=events.value(2).toByteArray();
        QJsonParseError parse;const auto doc=QJsonDocument::fromJson(raw,&parse);
        integration::forward_::ForwardEvent decoded;
        if (parse.error!=QJsonParseError::NoError || !doc.isObject()
            || !integration::forward_::EventBatchCodec::decodeEvent(doc.object(),&decoded)
            || decoded.sequence!=next || decoded.sequence!=events.value(0).toULongLong()
            || decoded.eventId!=events.value(1).toString()) return fail(error(DbErrorCode::InvalidData));
        // Bound each page to the ingress batch budget without skipping records.
        if (bytes+raw.size()>1024*1024 && !result.events.isEmpty()) break;
        if (raw.size()>1024*1024) return fail(error(DbErrorCode::InvalidData));
        result.events.push_back(doc.object());bytes+=raw.size();++next;
    }
    events.finish();
    if (result.events.isEmpty() && result.checkpoint.nextSequence<high) return fail(error(DbErrorCode::InvalidData));
    if (!db.commit()) return fail(error());
    return R::success(std::move(result));
}
} // namespace
DbResult<event::EventConsumerPage> MySqlEventConsumerRepository::loadPage(
    QStringView consumerId, const event::EventStreamId &s, int limit) {
    using R = DbResult<event::EventConsumerPage>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("event-consumer"));
    if (!access) return R::failure(access.error());
    if (!consumer(consumerId) || !stream(s) || limit < 1 || limit > 100) return R::failure(error(DbErrorCode::InvalidData));
    for (const bool exclusive : {false,true}) {
        auto page = readConsumerPage(m_impl->db,consumerId,s,limit,exclusive);
        if (page) return std::move(*page);
    }
    return R::failure(error());
}
DbResult<event::EventConsumerCheckpoint> MySqlEventConsumerRepository::commit(
    const event::EventConsumerCheckpoint &expected, quint64 nextSequence, const QByteArray &stateBytes) {
    using R = DbResult<event::EventConsumerCheckpoint>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("event-consumer"));
    if (!access) return R::failure(access.error());
    // Alarm recovery advances its checkpoint only with immutable recovery
    // records in IAlarmRecoveryRepository's transaction.
    if (!stream(expected.stream) || expected.consumerId != u"history-events-v1" || !expected.nextSequence || nextSequence<expected.nextSequence
        || expected.rowVersion==std::numeric_limits<quint64>::max() || stateBytes.size()>MaximumHistoryCheckpointBytes
        || expected.stateBytes.size()>MaximumHistoryCheckpointBytes || (!expected.rowVersion && (expected.nextSequence!=1 || !expected.stateBytes.isEmpty())))
        return R::failure(error(DbErrorCode::InvalidData));
    auto &db=m_impl->db;
    history_retention::AppendGuardTiming guardTiming("EVENT_CHECKPOINT_TIMING");
    const auto guard = beginEventWrite(db, !expected.rowVersion, guardTiming);
    if (!guard) return R::failure(guard.error());
    auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    const auto &s=expected.stream;auto retained=retention_task::rawHead(db,{"eventInputs",s.projectId,{},s.nodeId,s.streamId});if(!retained)return fail(retained.error());if(expected.nextSequence<retained.value().payload["retainedFrom"].toString().toULongLong())return fail(retention_task::error(DbErrorCode::Conflict,"EVENT_RETAINED_INPUT_GAP"));
    // Match inbox lock order, then checkpoint. A consumer can never get ahead of durable input.
    QSqlQuery input(db);input.prepare(QStringLiteral("SELECT next_sequence FROM event_input_streams WHERE project_id=? AND node_id=? AND stream_id=? FOR UPDATE"));
    bindStream(input,expected.stream);
    if(!input.exec()) return fail(sqlError(input.lastError()));
    if(!input.next() || nextSequence>input.value(0).toULongLong()) return fail(error(DbErrorCode::Conflict));
    input.finish();
    QSqlQuery old(db);old.prepare(QStringLiteral("SELECT next_sequence,row_version,state_bytes FROM event_consumer_checkpoints WHERE project_id=? AND node_id=? AND stream_id=? AND consumer_id=? FOR UPDATE"));
    bindStream(old,expected.stream);old.addBindValue(expected.consumerId);
    if(!old.exec()) return fail(sqlError(old.lastError()));
    const bool exists=old.next();
    if(exists != (expected.rowVersion!=0) || (exists && (old.value(0).toULongLong()!=expected.nextSequence
        || old.value(1).toULongLong()!=expected.rowVersion || old.value(2).toByteArray()!=expected.stateBytes))) return fail(error(DbErrorCode::Conflict));
    old.finish();
    QSqlQuery write(db);
    if(exists) {
        write.prepare(QStringLiteral("UPDATE event_consumer_checkpoints SET next_sequence=?,row_version=?,state_bytes=? WHERE project_id=? AND node_id=? AND stream_id=? AND consumer_id=? AND row_version=?"));
        write.addBindValue(QString::number(nextSequence));write.addBindValue(QString::number(expected.rowVersion+1));write.addBindValue(stateBytes.isNull()?QByteArray(""):stateBytes);
        bindStream(write,expected.stream);write.addBindValue(expected.consumerId);write.addBindValue(QString::number(expected.rowVersion));
    } else {
        write.prepare(QStringLiteral("INSERT INTO event_consumer_checkpoints (project_id,node_id,stream_id,consumer_id,next_sequence,row_version,state_bytes) VALUES (?,?,?,?,?,1,?)"));
        bindStream(write,expected.stream);write.addBindValue(expected.consumerId);write.addBindValue(QString::number(nextSequence));write.addBindValue(stateBytes.isNull()?QByteArray(""):stateBytes);
    }
    if(!write.exec()) return fail(sqlError(write.lastError()));
    if(write.numRowsAffected()!=1) return fail(error(DbErrorCode::Conflict));
    write.finish();
    if(!db.commit()) { db.rollback(); return R::failure(error(DbErrorCode::CommitResultUnknown)); }
    auto result=expected;result.nextSequence=nextSequence;result.rowVersion++;result.stateBytes=stateBytes;
    return R::success(std::move(result));
}
}
