#pragma once
#include "MySqlDriverRegistration.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/event/IEventConsumerRepository.h"
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
namespace powercommscada::persistence::mysql::event_storage {
constexpr qsizetype MaximumStateBytes = 64 * 1024 * 1024;
inline DbError error(DbErrorCode code = DbErrorCode::Unavailable) {
    return {code, QStringLiteral("事件消费者持久化操作未确认"),
        QStringLiteral("EVENT_CONSUMER_STORAGE_FAILED"), code == DbErrorCode::Unavailable || code == DbErrorCode::Timeout};
}
inline DbError sqlError(const QSqlError &sql) {
    if (sql.nativeErrorCode() == QStringLiteral("1062")) return error(DbErrorCode::Conflict);
    if (sql.nativeErrorCode() == QStringLiteral("1205") || sql.nativeErrorCode() == QStringLiteral("1213")) return error(DbErrorCode::Timeout);
    return error();
}
inline bool id(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
inline bool stream(const event::EventStreamId &s) { return id(s.projectId) && id(s.nodeId) && id(s.streamId); }
inline bool consumer(QStringView s) { return s == u"history-events-v1" || s == u"alarm-events-v1"; }
inline void bindStream(QSqlQuery &query, const event::EventStreamId &s) {
    query.addBindValue(s.projectId); query.addBindValue(s.nodeId); query.addBindValue(s.streamId);
}
class Connection {
public:
    ThreadBoundResource owner;
    QString name = QStringLiteral("event-consumer-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db;
    bool open(const MySqlProbeConfig &config, QStringView password) {
        if (config.host.isEmpty() || !config.port || config.databaseName.isEmpty() || config.username.isEmpty()) return false;
        db = registerMySqlDatabase(name);
        db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
        db.setConnectOptions(config.connectOptions);
        return db.open(config.username, password.toString());
    }
    ~Connection() { db.close(); db = {}; removeMySqlDatabase(name); }
};
}
