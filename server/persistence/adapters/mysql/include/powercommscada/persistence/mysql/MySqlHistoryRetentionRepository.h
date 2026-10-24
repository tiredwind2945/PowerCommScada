#pragma once
#include "powercommscada/history/HistoryRetention.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlHistoryRetentionRepository final : public history::IHistoryRetentionRepository {
public:
    ~MySqlHistoryRetentionRepository();
    static DbResult<std::unique_ptr<MySqlHistoryRetentionRepository>> connect(const MySqlProbeConfig &,QStringView password);
    DbResult<QJsonObject> boundary(const history::HistoryRetentionKey &) override;
    DbResult<QJsonObject> inspect(const history::HistoryRetentionKey &);
    DbResult<QJsonObject> configure(const history::HistoryRetentionKey &,quint64 expectedVersion,
        bool enabled,quint32 retentionDays,const history::HistoryRetentionAuthorizer &);
    DbResult<QJsonObject> prepare(const history::HistoryRetentionKey &,QString operationId,
        quint64 expectedVersion,const history::HistoryRetentionAuthorizer &);
    DbResult<QJsonObject> execute(QStringView projectId,QStringView operationId,const history::HistoryRetentionAuthorizer &);
    DbResult<QJsonObject> operation(QStringView projectId,QStringView operationId);
    // Every pin producer and cleanup holds the same durable guard row. Pins
    // survive a crash; expiry never silently releases a backup/recovery pin.
    DbResult<void> pin(QString pinId,QString projectId,QString ownerKind,QString ownerId);
    DbResult<void> releasePin(QStringView pinId,QStringView ownerId);
private:
    class Impl;
    explicit MySqlHistoryRetentionRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
