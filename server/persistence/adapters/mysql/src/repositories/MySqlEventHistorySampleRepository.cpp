#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include "../infrastructure/EventWriteGuardPrivate.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QElapsedTimer>
#include "powercommscada/project/LogicalPoint.h"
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
    // Appending samples never bootstraps a stream or a checkpoint. Keep
    // cleanup fenced and serialize duplicate identities on the sample rows.
    auto &db=m_impl->db;
    history_retention::AppendGuardTiming timing("EVENT_HISTORY_APPEND_TIMING");
    const auto transaction=beginEventWrite(db,false,timing);
    if(!transaction)return R::failure(transaction.error());
    auto fail=[&](DbError e){if(!db.rollback())db.close();return R::failure(std::move(e));};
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
    return queryPage(projectId,pointId,from,through,limit,after,false,{});
}
DbResult<QVector<history::EventHistorySample>> MySqlEventHistorySampleRepository::queryNewest(
    QStringView projectId,QStringView pointId,realtime::UtcInstant from,realtime::UtcInstant through,
    int limit,std::optional<history::EventHistoryCursor> after,const std::function<bool(QStringView)> &canReadPoint) {
    return queryPage(projectId,pointId,from,through,limit,after,true,canReadPoint);
}
DbResult<QVector<history::EventHistorySample>> MySqlEventHistorySampleRepository::queryPage(
    QStringView projectId,QStringView pointId,realtime::UtcInstant from,realtime::UtcInstant through,
    int limit,std::optional<history::EventHistoryCursor> after,bool newestFirst,
    const std::function<bool(QStringView)> &canReadPoint) {
    using R=DbResult<QVector<history::EventHistorySample>>;
    const bool allPoints = pointId.isEmpty();
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("event-history"));
    if(!access) return R::failure(access.error());
    if(!id(projectId)||(allPoints ? (!newestFirst || !canReadPoint || m_impl->readSnapshot) : !id(pointId))||from.nanos>=1000000000||through.nanos>=1000000000
        ||!before(from,through)||limit<1||limit>1000
        ||(after && (after->receivedTime.nanos>=1000000000||before(after->receivedTime,from)||!before(after->receivedTime,through)
            ||!id(after->nodeId)||!id(after->streamId)||!after->sequence))) return R::failure(error(DbErrorCode::InvalidData));
    QByteArray readable;
    if (allPoints) {
        // One distinct-key scan using the point/time index, not one history query per point.
        QSqlQuery points(m_impl->db);
        points.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ DISTINCT point_id "
            "FROM history_event_samples WHERE project_id=? ORDER BY point_id LIMIT 200001"));
        points.addBindValue(projectId.toString());
        if (!points.exec()) return R::failure(sqlError(points.lastError()));
        QElapsedTimer budget;budget.start();
        QJsonArray ids;
        int count=0;
        while (points.next()) {
            if (++count>200000 || budget.elapsed()>5000) return R::failure(error());
            const auto candidate=points.value(0).toString();
            if (canReadPoint(candidate)) ids.append(candidate);
        }
        if (points.lastError().isValid()) return R::failure(sqlError(points.lastError()));
        if (ids.isEmpty()) return R::success({});
        readable=QJsonDocument(ids).toJson(QJsonDocument::Compact);
    }
    QString sql=QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ h.node_id,h.stream_id,h.sequence,h.event_id,"
        "h.config_revision,h.received_seconds,h.received_nanos,h.sample_bytes,");
    // Only a matched local live input can support the backfill indication.
    // Archive restores leave live_ingested_at NULL; archived raw inputs can be absent.
    sql+=m_impl->readSnapshot ? QStringLiteral("NULL ")
        : QStringLiteral("(SELECT TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',e.live_ingested_at)"
            " FROM event_inputs e WHERE e.project_id=h.project_id AND e.node_id=h.node_id AND e.stream_id=h.stream_id"
            " AND e.sequence=h.sequence AND e.event_id=h.event_id) ");
    sql+=QStringLiteral(",h.point_id ");
    if (newestFirst) sql+=QStringLiteral(",p.point_name,p.unit,CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END ");
    sql+=QStringLiteral("FROM history_event_samples h ");
    if (newestFirst) sql+=QStringLiteral("LEFT JOIN project_revisions r ON r.revision_id=h.config_revision "
        "AND r.project_id=h.project_id AND r.revision_status='published' "
        "LEFT JOIN logical_points p ON p.revision_id=r.revision_id AND p.point_id=h.point_id ");
    sql+=QStringLiteral("WHERE h.project_id=? ");
    sql+=allPoints ? QStringLiteral("AND h.point_id IN (SELECT CONVERT(p.id USING ascii) COLLATE ascii_bin "
        "FROM JSON_TABLE(?, '$[*]' COLUMNS (id VARCHAR(64) PATH '$')) p) ")
        : QStringLiteral("AND h.point_id=? ");
    sql+=QStringLiteral("AND (h.received_seconds,h.received_nanos)>=(?,?) AND (h.received_seconds,h.received_nanos)<(?,?) ");
    if(after) sql+=newestFirst
        ? QStringLiteral("AND (h.received_seconds,h.received_nanos,h.node_id,h.stream_id,h.sequence)<(?,?,?,?,?) ")
        : QStringLiteral("AND (h.received_seconds,h.received_nanos,h.node_id,h.stream_id,h.sequence)>(?,?,?,?,?) ");
    sql+=newestFirst
        ? QStringLiteral("ORDER BY h.received_seconds DESC,h.received_nanos DESC,h.node_id DESC,h.stream_id DESC,h.sequence DESC LIMIT ?")
        : QStringLiteral("ORDER BY h.received_seconds,h.received_nanos,h.node_id,h.stream_id,h.sequence LIMIT ?");
    QSqlQuery q(m_impl->db);if(!q.prepare(sql))return R::failure(sqlError(q.lastError()));
    q.addBindValue(projectId.toString());q.addBindValue(allPoints ? QString::fromUtf8(readable) : pointId.toString());
    const auto lower=after&&!newestFirst?after->receivedTime:from;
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
            ||event.pointId!=std::optional<QString>(q.value(9).toString())
            ||(!allPoints && event.pointId!=std::optional<QString>(pointId.toString()))
            ||(allPoints && !canReadPoint(*event.pointId))||event.receivedTime.seconds!=q.value(5).toLongLong()||event.receivedTime.nanos!=q.value(6).toUInt())
            return R::failure(error(DbErrorCode::InvalidData));
        if (!q.value(8).isNull()) {
            bool ok=false;
            const auto usecs=q.value(8).toLongLong(&ok);
            if (!ok || usecs<=0) return R::failure(error(DbErrorCode::InvalidData));
            sample.centerIngestedAt=realtime::UtcInstant{usecs/1000000,quint32(usecs%1000000)*1000};
        }
        if (newestFirst) {
            sample.pointName=q.value(10).toString().left(200);
            sample.pointUnit=q.value(11).toString().left(32);
            project::SinglePointStateSemantics mapping;
            if (project::decodeSinglePointStateSemantics(q.value(12).toString().toUtf8(), &mapping)
                && mapping.origin==u"manual") {
                const auto kind=sample.event.value("value").toObject().value("kind");
                const bool doublePair=(mapping.openValue==u"off"&&mapping.closedValue==u"on")
                    ||(mapping.openValue==u"on"&&mapping.closedValue==u"off");
                if ((kind=="singlePoint"&&mapping.openValue.isEmpty())
                    ||(kind=="doublePoint"&&doublePair)||(kind=="enumeration"&&!mapping.openValue.isEmpty()))
                    sample.pointStateSemantics=QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(mapping)).object();
            }
        }
        result.push_back(std::move(sample));
    }
    if (q.lastError().isValid()) return R::failure(sqlError(q.lastError()));
    return R::success(std::move(result));
}
}
