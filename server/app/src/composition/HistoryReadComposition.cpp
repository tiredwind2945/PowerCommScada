#include "powercommscada/app/HistoryReadComposition.h"

#include "HistoryRepositoryConnection.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include <QUuid>

#include <utility>

namespace powercommscada::app {

namespace {

struct SnapshotPin {
    std::unique_ptr<persistence::mysql::MySqlHistoryRetentionRepository> repository;
    QString id;
    ~SnapshotPin() { if(repository) (void)repository->releasePin(id,id); }
};
std::shared_ptr<SnapshotPin> pin(const MySqlConnectionParameters &connection) {
    auto created=persistence::mysql::MySqlHistoryRetentionRepository::connect(connection.config,connection.password);
    if(!created)return {};
    auto owner=std::make_shared<SnapshotPin>();owner->repository=created.takeValue();owner->id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(!owner->repository->pin(owner->id,QStringLiteral(""),QStringLiteral("export"),owner->id))return {};
    return owner;
}
persistence::DbError unavailable() { return {persistence::DbErrorCode::Unavailable,
    QStringLiteral("历史一致快照不可用"), QStringLiteral("HISTORY_SNAPSHOT_UNAVAILABLE"), false}; }
}
HistoryQueryHttpApi::Reader createMySqlHistoryReader(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings, secrets = std::move(secrets)](const HistoryQuery &query)
        -> persistence::DbResult<QVector<history::HistorySample>> {
        using Result = persistence::DbResult<QVector<history::HistorySample>>;
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return Result::failure(historyConnectionError(conn.status));
        auto repository = persistence::mysql::MySqlHistorySampleRepository::connect(conn.config, conn.password);
        if (!repository) return Result::failure(repository.error());
        return repository.value()->query(query.projectId, query.pointId,
            query.from, query.through, query.limit, query.after);
    };
}

HistoryQueryHttpApi::SnapshotReaderFactory createMySqlHistorySnapshotReader(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)]() -> persistence::DbResult<HistoryQueryHttpApi::Reader> {
        using R=persistence::DbResult<HistoryQueryHttpApi::Reader>;
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return R::failure(unavailable());
        auto created=persistence::mysql::MySqlHistorySampleRepository::connect(conn.config,conn.password);
        if (!created) return R::failure(created.error());
        auto protectedSnapshot=pin(conn);if(!protectedSnapshot)return R::failure(unavailable());
        auto snapshot=created.value()->beginReadSnapshot(); if (!snapshot) return R::failure(snapshot.error());
        std::shared_ptr<persistence::mysql::MySqlHistorySampleRepository> owner=created.takeValue();
        return R::success([owner=std::move(owner),protectedSnapshot=std::move(protectedSnapshot)](const HistoryQuery &query) {
            return owner->query(query.projectId,query.pointId,query.from,query.through,query.limit,query.after);
        });
    };
}
HistoryQueryHttpApi::SnapshotEventReaderFactory createMySqlEventHistorySnapshotReader(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)]() -> persistence::DbResult<HistoryQueryHttpApi::EventReader> {
        using R=persistence::DbResult<HistoryQueryHttpApi::EventReader>;
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return R::failure(unavailable());
        auto created=persistence::mysql::MySqlEventHistorySampleRepository::connect(conn.config,conn.password);
        if (!created) return R::failure(created.error());
        auto protectedSnapshot=pin(conn);if(!protectedSnapshot)return R::failure(unavailable());
        auto snapshot=created.value()->beginReadSnapshot(); if (!snapshot) return R::failure(snapshot.error());
        std::shared_ptr<persistence::mysql::MySqlEventHistorySampleRepository> owner=created.takeValue();
        return R::success([owner=std::move(owner),protectedSnapshot=std::move(protectedSnapshot)](const HistoryQuery &query) {
            return owner->query(query.projectId,query.pointId,query.from,query.through,int(query.limit),query.eventAfter);
        });
    };
}
HistoryQueryHttpApi::RetentionFactory createMySqlHistoryRetentionBackend(
    const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)]() -> persistence::DbResult<std::unique_ptr<history::IHistoryRetentionRepository>> {
        using R=persistence::DbResult<std::unique_ptr<history::IHistoryRetentionRepository>>;
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return R::failure(unavailable());
        auto created=persistence::mysql::MySqlHistoryRetentionRepository::connect(conn.config,conn.password);
        return created?R::success(created.takeValue()):R::failure(created.error());
    };
}
HistoryQueryHttpApi::ExportAuditor createMySqlHistoryExportAuditor(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)](const identity::audit::AuditEvent &event) {
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return false;
        auto repository=persistence::mysql::MySqlAuditRepository::connect(conn.config,conn.password);
        return repository && bool(repository.value()->append(event));
    };
}
HistoryQueryHttpApi::RetentionTaskFactory createMySqlHistoryRetentionTaskBackend(
    const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets){
    return [settings,secrets=std::move(secrets)]()->persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>{
        using R=persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>;
        const MySqlConnectionParameters conn(settings, secrets.get());
        if (!conn) return R::failure(unavailable());
        auto created=persistence::mysql::MySqlRetentionTaskRepository::connect(conn.config,conn.password);
        return created?R::success(created.takeValue()):R::failure(created.error());
    };
}
}
