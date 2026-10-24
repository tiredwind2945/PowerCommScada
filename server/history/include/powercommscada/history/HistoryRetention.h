#pragma once
#include "powercommscada/realtime/PointValue.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonObject>
#include <functional>
#include <optional>
#include <QByteArrayView>
namespace powercommscada::history {
struct HistoryRetentionKey { QString projectId, pointId, kind; }; // history | soe
struct HistoryRetentionHead {
    HistoryRetentionKey key;
    bool enabled = false;
    quint32 retentionDays = 1095;
    quint64 rowVersion = 0;
    std::optional<realtime::UtcInstant> retainedFrom;
};
struct HistoryRetentionAuthorization {
    QString actorId, sessionId;
    quint64 authzVersion = 0;
    bool allowed = false;
};
using HistoryRetentionAuthorizer = std::function<HistoryRetentionAuthorization()>;
class IHistoryRetentionRepository {
public:
    virtual ~IHistoryRetentionRepository() = default;
    virtual persistence::DbResult<QJsonObject> boundary(const HistoryRetentionKey &key) { return inspect(key); }
    virtual persistence::DbResult<QJsonObject> inspect(const HistoryRetentionKey &) = 0;
    virtual persistence::DbResult<QJsonObject> configure(const HistoryRetentionKey &,quint64,
        bool,quint32,const HistoryRetentionAuthorizer &) = 0;
    virtual persistence::DbResult<QJsonObject> prepare(const HistoryRetentionKey &,QString,
        quint64,const HistoryRetentionAuthorizer &) = 0;
    virtual persistence::DbResult<QJsonObject> execute(QStringView,QStringView,const HistoryRetentionAuthorizer &) = 0;
    virtual persistence::DbResult<QJsonObject> operation(QStringView,QStringView) = 0;
};
struct HistoryRetentionRecord {
    QString tableKind; // head | pin | operation | baseline
    QString projectId, pointId, kind, recordId;
    QJsonObject payload;
};
bool validateHistoryRetentionKey(const HistoryRetentionKey &);
bool validateHistoryRetentionRecord(const HistoryRetentionRecord &);
QByteArray encodeHistoryRetentionRecord(const HistoryRetentionRecord &);
bool decodeHistoryRetentionRecord(QByteArrayView, HistoryRetentionRecord *);
QJsonObject historyRetentionHeadJson(const HistoryRetentionHead &);
}
