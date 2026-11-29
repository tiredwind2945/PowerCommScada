#include "powercommscada/app/HistoryReadComposition.h"

#include "HistoryRepositoryConnection.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include <QUuid>

#include <utility>

namespace powercommscada::app {

persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>
connectHistoryRepository(
    const AppConfig::IdentitySettings &settings,
    QStringView password)
{
    using Repository = persistence::mysql::MySqlHistorySampleRepository;
    using Result = persistence::DbResult<std::unique_ptr<Repository>>;
    if (!settings.enabled)
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("历史样本需要身份数据库连接"),
            QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false});
    persistence::mysql::MySqlProbeConfig connection;
    connection.host = settings.mysql.host;
    connection.port = settings.mysql.port;
    connection.databaseName = settings.mysql.databaseName;
    connection.username = settings.mysql.username;
    connection.connectOptions = settings.mysql.connectOptions;
    return Repository::connect(connection, password);
}

namespace {

persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>
connectHistoryRepository(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets)
{
    using Result = persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>;
    if (!settings.enabled || !secrets)
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("历史样本需要身份数据库连接"),
            QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false});
    QString password;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded())
            return Result::failure({persistence::DbErrorCode::Unavailable,
                QStringLiteral("无法解析历史数据库口令引用"),
                QStringLiteral("HISTORY_SECRET_UNAVAILABLE"), true});
        password = QString::fromUtf8(secret.value->bytes());
    }
    auto repository = connectHistoryRepository(settings, QStringView{password});
    password.fill(QChar{});
    password.clear();
    return repository;
}

struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.fill(QChar{}); }
};
bool connection(const AppConfig::IdentitySettings &settings,
                const std::shared_ptr<const ISecretProvider> &secrets, Connection &out) {
    if (!settings.enabled || !secrets) return false;
    if (!settings.mysql.allowEmptyPassword) {
        auto resolved = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!resolved.succeeded()) return false;
        out.password = QString::fromUtf8(resolved.value->bytes());
    }
    out.config.host = settings.mysql.host; out.config.port = settings.mysql.port;
    out.config.databaseName = settings.mysql.databaseName; out.config.username = settings.mysql.username;
    out.config.connectOptions = settings.mysql.connectOptions;
    return true;
}
struct SnapshotPin {
    std::unique_ptr<persistence::mysql::MySqlHistoryRetentionRepository> repository;
    QString id;
    ~SnapshotPin() { if(repository) (void)repository->releasePin(id,id); }
};
std::shared_ptr<SnapshotPin> pin(const Connection &connection) {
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
        auto repository = connectHistoryRepository(settings, secrets);
        if (!repository) return Result::failure(repository.error());
        return repository.value()->query(query.projectId, query.pointId,
            query.from, query.through, query.limit, query.after);
    };
}

HistoryQueryHttpApi::SnapshotReaderFactory createMySqlHistorySnapshotReader(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)]() -> persistence::DbResult<HistoryQueryHttpApi::Reader> {
        using R=persistence::DbResult<HistoryQueryHttpApi::Reader>;
        Connection conn; if (!connection(settings,secrets,conn)) return R::failure(unavailable());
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
        Connection conn; if (!connection(settings,secrets,conn)) return R::failure(unavailable());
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
        Connection conn;if(!connection(settings,secrets,conn))return R::failure(unavailable());
        auto created=persistence::mysql::MySqlHistoryRetentionRepository::connect(conn.config,conn.password);
        return created?R::success(created.takeValue()):R::failure(created.error());
    };
}
HistoryQueryHttpApi::ExportAuditor createMySqlHistoryExportAuditor(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets) {
    return [settings,secrets=std::move(secrets)](const identity::audit::AuditEvent &event) {
        Connection conn; if (!connection(settings,secrets,conn)) return false;
        auto repository=persistence::mysql::MySqlAuditRepository::connect(conn.config,conn.password);
        return repository && bool(repository.value()->append(event));
    };
}
HistoryQueryHttpApi::RetentionTaskFactory createMySqlHistoryRetentionTaskBackend(
    const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets){
    return [settings,secrets=std::move(secrets)]()->persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>{
        using R=persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>;
        Connection conn;if(!connection(settings,secrets,conn))return R::failure(unavailable());
        auto created=persistence::mysql::MySqlRetentionTaskRepository::connect(conn.config,conn.password);
        return created?R::success(created.takeValue()):R::failure(created.error());
    };
}
}
