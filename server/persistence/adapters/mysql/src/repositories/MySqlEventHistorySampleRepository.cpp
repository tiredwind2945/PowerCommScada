#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include <QJsonDocument>
namespace powercommscada::persistence::mysql {
using namespace event_storage;
namespace {
bool before(realtime::UtcInstant a,realtime::UtcInstant b) { return a.seconds<b.seconds || (a.seconds==b.seconds && a.nanos<b.nanos); }
}
class MySqlEventHistorySampleRepository::Impl : public Connection { public: bool readSnapshot = false; };
MySqlEventHistorySampleRepository::MySqlEventHistorySampleRepository(std::unique_ptr<Impl> p):m_impl(std::move(p)) {}
MySqlEventHistorySampleRepository::~MySqlEventHistorySampleRepository()=default;
DbResult<std::unique_ptr<MySqlEventHistorySampleRepository>> MySqlEventHistorySampleRepository::connect(const MySqlProbeConfig &config,QStringView password) {
    using R=DbResult<std::unique_ptr<MySqlEventHistorySampleRepository>>;
    auto p=std::make_unique<Impl>();if(!p->open(config,password)) return R::failure(error());
    return R::success(std::unique_ptr<MySqlEventHistorySampleRepository>(new MySqlEventHistorySampleRepository(std::move(p))));
}
DbResult<void> MySqlEventHistorySampleRepository::beginReadSnapshot() {
    using R=DbResult<void>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("event-history-snapshot"));
    if(!access) return R::failure(access.error());
    if(m_impl->readSnapshot) return R::failure(error(DbErrorCode::Conflict));
    QSqlQuery query(m_impl->db);
    if(!query.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        ||!query.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY")))
        return R::failure(sqlError(query.lastError()));
    m_impl->readSnapshot=true;return R::success();
}
DbResult<void> MySqlEventHistorySampleRepository::appendBatch(const QVector<history::EventHistorySample> &samples) {
    using R=DbResult<void>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("event-history"));
    if(!access) return R::failure(access.error());
    if(m_impl->readSnapshot) return R::failure(error(DbErrorCode::Conflict));
    if(samples.size()>100) return R::failure(error(DbErrorCode::InvalidData));
    if(samples.isEmpty()) return R::success();
    QVector<QByteArray> encoded;QVector<integration::forward_::ForwardEvent> events;
    qsizetype total=0;
    for(const auto &sample:samples) {
        QByteArray bytes;integration::forward_::ForwardEvent event;
        if(!integration::forward_::EventHistorySampleCodec::encode(sample,&bytes)
            || !integration::forward_::EventBatchCodec::decodeEvent(sample.event,&event)) return R::failure(error(DbErrorCode::InvalidData));
        total+=bytes.size();if(total>8*1024*1024) return R::failure(error(DbErrorCode::InvalidData));
        encoded.push_back(std::move(bytes));events.push_back(std::move(event));
    }
    auto &db=m_impl->db;if(!db.transaction()) return R::failure(error());
    auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    const auto retentionGuard=history_retention::lockGuard(db);if(!retentionGuard)return fail(retentionGuard.error());
    for(qsizetype i=0;i<samples.size();++i) {
        const auto allowed=history_retention::allowAppend(db,{samples[i].stream.projectId,*events[i].pointId,QStringLiteral("soe")},events[i].receivedTime);
        if(!allowed)return fail(allowed.error());
    }
    for(qsizetype i=0;i<samples.size();++i) {
        const auto &s=samples[i];const auto &event=events[i];
        QSqlQuery existing(db);
        existing.prepare(QStringLiteral("SELECT stream_id,sequence,event_id,sample_bytes FROM history_event_samples "
            "WHERE project_id=? AND node_id=? AND ((stream_id=? AND sequence=?) OR event_id=?) FOR UPDATE"));
        bindStream(existing,s.stream);existing.addBindValue(QString::number(event.sequence));existing.addBindValue(event.eventId);
        if(!existing.exec()) return fail(sqlError(existing.lastError()));
        if(existing.next()) {
            const bool same=existing.value(0).toString()==s.stream.streamId && existing.value(1).toULongLong()==event.sequence
                && existing.value(2).toString()==event.eventId && existing.value(3).toByteArray()==encoded[i];
            if(!same || existing.next()) return fail(error(DbErrorCode::Conflict));
            continue;
        }
        existing.finish();
        QSqlQuery insert(db);insert.prepare(QStringLiteral("INSERT INTO history_event_samples "
            "(project_id,node_id,stream_id,sequence,event_id,point_id,config_revision,received_seconds,received_nanos,sample_bytes) VALUES (?,?,?,?,?,?,?,?,?,?)"));
        bindStream(insert,s.stream);insert.addBindValue(QString::number(event.sequence));insert.addBindValue(event.eventId);
        insert.addBindValue(*event.pointId);insert.addBindValue(event.effectiveConfigRevision);
        insert.addBindValue(event.receivedTime.seconds);insert.addBindValue(event.receivedTime.nanos);insert.addBindValue(encoded[i]);
        if(!insert.exec()) return fail(sqlError(insert.lastError()));
    }
    if(!db.commit()) { db.rollback(); return R::failure(error(DbErrorCode::CommitResultUnknown)); }
    return R::success();
}
DbResult<QVector<history::EventHistorySample>> MySqlEventHistorySampleRepository::query(
    QStringView projectId,QStringView pointId,realtime::UtcInstant from,realtime::UtcInstant through,
    int limit,std::optional<history::EventHistoryCursor> after) {
    using R=DbResult<QVector<history::EventHistorySample>>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("event-history"));
    if(!access) return R::failure(access.error());
    if(!id(projectId)||!id(pointId)||from.nanos>=1000000000||through.nanos>=1000000000
        ||!before(from,through)||limit<1||limit>1000
        ||(after && (after->receivedTime.nanos>=1000000000||before(after->receivedTime,from)||!before(after->receivedTime,through)
            ||!id(after->nodeId)||!id(after->streamId)||!after->sequence))) return R::failure(error(DbErrorCode::InvalidData));
    QString sql=QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ node_id,stream_id,sequence,event_id,config_revision,received_seconds,received_nanos,sample_bytes "
        "FROM history_event_samples WHERE project_id=? AND point_id=? "
        "AND (received_seconds,received_nanos)>=(?,?) AND (received_seconds,received_nanos)<(?,?) ");
    if(after) sql+=QStringLiteral("AND (received_seconds,received_nanos,node_id,stream_id,sequence)>(?,?,?,?,?) ");
    sql+=QStringLiteral("ORDER BY received_seconds,received_nanos,node_id,stream_id,sequence LIMIT ?");
    QSqlQuery q(m_impl->db);q.prepare(sql);q.addBindValue(projectId.toString());q.addBindValue(pointId.toString());
    const auto lower=after?after->receivedTime:from;
    q.addBindValue(lower.seconds);q.addBindValue(lower.nanos);q.addBindValue(through.seconds);q.addBindValue(through.nanos);
    if(after) {q.addBindValue(after->receivedTime.seconds);q.addBindValue(after->receivedTime.nanos);q.addBindValue(after->nodeId);q.addBindValue(after->streamId);q.addBindValue(QString::number(after->sequence));}
    q.addBindValue(limit);if(!q.exec()) return R::failure(sqlError(q.lastError()));
    QVector<history::EventHistorySample> result;
    while(q.next()) {
        history::EventHistorySample sample;integration::forward_::ForwardEvent event;
        if(!integration::forward_::EventHistorySampleCodec::decode(q.value(7).toByteArray(),&sample)
            || !integration::forward_::EventBatchCodec::decodeEvent(sample.event,&event)
            ||sample.stream.projectId!=projectId||sample.stream.nodeId!=q.value(0).toString()||sample.stream.streamId!=q.value(1).toString()
            ||event.sequence!=q.value(2).toULongLong()||event.eventId!=q.value(3).toString()||event.effectiveConfigRevision!=q.value(4).toString()
            ||event.pointId!=std::optional<QString>(pointId.toString())||event.receivedTime.seconds!=q.value(5).toLongLong()||event.receivedTime.nanos!=q.value(6).toUInt())
            return R::failure(error(DbErrorCode::InvalidData));
        result.push_back(std::move(sample));
    }
    return R::success(std::move(result));
}
}
