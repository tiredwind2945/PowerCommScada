#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/EventWriteGuardPrivate.h"
#include "../infrastructure/RetentionTaskPrivate.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QRegularExpression>
#include <QUuid>
#include <limits>
namespace powercommscada::persistence::mysql {
namespace {
DbError error(DbErrorCode code = DbErrorCode::Unavailable) {
    return {code, QStringLiteral("事件持久输入事务未确认"), QStringLiteral("EVENT_INBOX_FAILED"), true};
}
bool id(QStringView s) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return re.matchView(s).hasMatch();
}
}
class MySqlEventInboxRepository::Impl {
public:
    ThreadBoundResource owner;
    QString name = QStringLiteral("event-inbox-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db;
    ~Impl() { db.close(); db = {}; removeMySqlDatabase(name); }
};
MySqlEventInboxRepository::MySqlEventInboxRepository(std::unique_ptr<Impl> impl): m_impl(std::move(impl)) {}
MySqlEventInboxRepository::~MySqlEventInboxRepository() = default;
DbResult<std::unique_ptr<MySqlEventInboxRepository>> MySqlEventInboxRepository::connect(
    const MySqlProbeConfig &config, QStringView password) {
    using R = DbResult<std::unique_ptr<MySqlEventInboxRepository>>;
    auto p = std::make_unique<Impl>();
    p->db = registerMySqlDatabase(p->name);
    p->db.setHostName(config.host); p->db.setPort(config.port);
    p->db.setDatabaseName(config.databaseName); p->db.setConnectOptions(config.connectOptions);
    if (!p->db.open(config.username, password.toString())) return R::failure(error());
    return R::success(std::unique_ptr<MySqlEventInboxRepository>(new MySqlEventInboxRepository(std::move(p))));
}
DbResult<event::EventReceipt> MySqlEventInboxRepository::persist(const event::EventInputBatch &batch) {
    using R = DbResult<event::EventReceipt>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("event-inbox"));
    if (!access) return R::failure(access.error());
    if (!id(batch.projectId) || !id(batch.nodeId) || !id(batch.streamId)
        || batch.events.isEmpty() || batch.events.size() > 100
        || QJsonDocument(batch.events).toJson(QJsonDocument::Compact).size() > 1024*1024)
        return R::failure(error(DbErrorCode::InvalidData));
    quint64 first = 0, end = 0;
    for (const auto &value : batch.events) {
        const auto e = value.toObject(); bool ok = false;
        const auto seq = e.value("sequence").toString().toULongLong(&ok);
        if (!ok || seq == 0 || seq == std::numeric_limits<quint64>::max()
            || (!end ? false : seq != end) || !id(e.value("eventId").toString())
            || !id(e.value("effectiveConfigRevision").toString()))
            return R::failure(error(DbErrorCode::InvalidData));
        if (!first) first = seq;
        end = seq+1;
    }
    auto &db = m_impl->db;
    history_retention::AppendGuardTiming guardTiming("EVENT_INBOX_APPEND_TIMING");
    const auto guard = event_storage::beginEventWrite(db, first == 1, guardTiming);
    if (!guard) return R::failure(guard.error());
    auto fail = [&](DbErrorCode c = DbErrorCode::Unavailable) { db.rollback(); return R::failure(error(c)); };
    auto bind = [&](QSqlQuery &q) {
        q.addBindValue(batch.projectId);q.addBindValue(batch.nodeId);q.addBindValue(batch.streamId);
    };
    auto retained=retention_task::rawHead(db,{"eventInputs",batch.projectId,{},batch.nodeId,batch.streamId});if(!retained){db.rollback();return R::failure(retained.error());}if(first<retained.value().payload["retainedFrom"].toString().toULongLong()){db.rollback();return R::failure(retention_task::error(DbErrorCode::Conflict,"EVENT_RETAINED_INPUT_GAP"));}
    // A noninitial prefix cannot create a stream. Its existing row is the
    // serialization point even for a duplicate or partially repeated batch.
    if (first == 1) {
        QSqlQuery ensure(db);
        ensure.prepare(QStringLiteral("INSERT INTO event_input_streams (project_id,node_id,stream_id,next_sequence,checkpoint_id) "
            "VALUES (?,?,?,1,?) ON DUPLICATE KEY UPDATE stream_id=stream_id"));
        bind(ensure);ensure.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (!ensure.exec()) return fail();
    }
    QSqlQuery lock(db);
    lock.prepare(QStringLiteral("SELECT next_sequence FROM event_input_streams "
        "WHERE project_id=? AND node_id=? AND stream_id=? FOR UPDATE"));bind(lock);
    if (!lock.exec()) return fail();
    if (!lock.next()) return fail(lock.lastError().isValid() ? DbErrorCode::Unavailable : DbErrorCode::Conflict);
    quint64 next = lock.value(0).toULongLong();
    lock.finish();
    if (first > next) return fail(DbErrorCode::Conflict);
    for (const auto &value : batch.events) {
        const auto e = value.toObject();
        const quint64 seq = e.value("sequence").toString().toULongLong();
        // Preserve raw provenance; this inbox never invokes downstream actions.
        const auto bytes = QJsonDocument(e).toJson(QJsonDocument::Compact);
        if (seq < next) {
            QSqlQuery old(db);old.prepare(QStringLiteral("SELECT event_bytes FROM event_inputs "
                "WHERE project_id=? AND node_id=? AND stream_id=? AND sequence=?"));bind(old);
            old.addBindValue(QString::number(seq));
            if (!old.exec() || !old.next() || old.value(0).toByteArray() != bytes) return fail(DbErrorCode::Conflict);
        } else {
            QSqlQuery insert(db);insert.prepare(QStringLiteral("INSERT INTO event_inputs "
                "(project_id,node_id,stream_id,sequence,event_id,event_bytes,retention_received_at,live_ingested_at) VALUES (?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
            bind(insert);insert.addBindValue(QString::number(seq));insert.addBindValue(e.value("eventId").toString());insert.addBindValue(bytes);
            if (!insert.exec()) return fail();
            next = seq+1;
        }
    }
    const auto checkpoint = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlQuery update(db);update.prepare(QStringLiteral("UPDATE event_input_streams SET next_sequence=?,checkpoint_id=? "
        "WHERE project_id=? AND node_id=? AND stream_id=?"));
    update.addBindValue(QString::number(next));update.addBindValue(checkpoint);bind(update);
    if (!update.exec()) return fail();
    if (!db.commit()) return fail(DbErrorCode::CommitResultUnknown);
    return R::success({checkpoint,end});
}
DbResult<QJsonArray> MySqlEventInboxRepository::read(QStringView project, QStringView node,
    QStringView stream, quint64 after, int limit) {
    using R = DbResult<QJsonArray>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("event-inbox"));
    if (!access) return R::failure(access.error());
    if (!id(project) || !id(node) || !id(stream) || limit < 1 || limit > 100) return R::failure(error(DbErrorCode::InvalidData));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error());auto guard=history_retention::lockGuard(db);if(!guard){db.rollback();return R::failure(guard.error());}auto retained=retention_task::rawHead(db,{"eventInputs",project.toString(),{},node.toString(),stream.toString()});if(!retained){db.rollback();return R::failure(retained.error());}if(after==std::numeric_limits<quint64>::max()||after+1<retained.value().payload["retainedFrom"].toString().toULongLong()){db.rollback();return R::failure(retention_task::error(DbErrorCode::Conflict,"EVENT_RETAINED_INPUT_GAP"));}
    QSqlQuery q(m_impl->db);q.prepare(QStringLiteral("SELECT event_bytes FROM event_inputs "
        "WHERE project_id=? AND node_id=? AND stream_id=? AND sequence>? ORDER BY sequence LIMIT ?"));
    q.addBindValue(project.toString());q.addBindValue(node.toString());q.addBindValue(stream.toString());
    q.addBindValue(QString::number(after));q.addBindValue(limit);
    if (!q.exec()){db.rollback();return R::failure(error());}
    QJsonArray events;
    while(q.next()) events.append(QJsonDocument::fromJson(q.value(0).toByteArray()).object());
    db.rollback();return R::success(events);
}
}
