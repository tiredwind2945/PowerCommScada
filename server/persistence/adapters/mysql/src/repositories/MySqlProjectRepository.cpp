#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <QScopeGuard>

namespace powercommscada::persistence::mysql {
namespace {

DbError sqlError(const QString &message, const QSqlError &error,
                 QString fallbackCode)
{
    const QString nativeCode = error.nativeErrorCode().trimmed();
    bool ok = false;
    const int number = nativeCode.toInt(&ok);
    DbErrorCode code = DbErrorCode::Internal;
    bool retryable = false;
    if (ok && number == 1062) {
        code = DbErrorCode::Conflict;
    } else if (ok && (number == 1044 || number == 1045 || number == 1142)) {
        code = DbErrorCode::PermissionDenied;
    } else if (ok && (number == 1205 || number == 1213)) {
        code = DbErrorCode::Timeout;
        retryable = true;
    } else if (error.type() == QSqlError::ConnectionError) {
        code = DbErrorCode::Unavailable;
        retryable = true;
    }
    return DbError{
        code,
        message,
        nativeCode.isEmpty() ? std::move(fallbackCode)
                             : QStringLiteral("QMYSQL:%1").arg(nativeCode),
        retryable,
    };
}

DbError validationError(QString message, QString diagnostic)
{
    return DbError{DbErrorCode::InvalidData, std::move(message),
                   std::move(diagnostic), false};
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

DbResult<project::Project> projectFromCurrentRow(const QSqlQuery &query)
{
    project::Project result;
    result.projectId = query.value(0).toString();
    result.name = query.value(1).toString();
    if (!project::parseProjectStatus(query.value(2).toString(), &result.status)) {
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::InvalidData,
            QStringLiteral("数据库包含未知工程状态"),
            QStringLiteral("MYSQL_PROJECT_STATUS_UNKNOWN"),
            false,
        });
    }
    result.activeRevisionId = query.value(3).toString();
    result.rowVersion = query.value(4).toULongLong();
    result.createdAtUtc = utcDateTime(query.value(5));
    result.updatedAtUtc = utcDateTime(query.value(6));
    if (!result.createdAtUtc.isValid() || !result.updatedAtUtc.isValid()
        || result.updatedAtUtc < result.createdAtUtc) {
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::InvalidData,
            QStringLiteral("数据库工程记录时间无效"),
            QStringLiteral("MYSQL_PROJECT_TIMESTAMP_INVALID"),
            false,
        });
    }

    QString error;
    if (!project::validateProject(result, &error)) {
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::InvalidData,
            QStringLiteral("数据库工程记录校验失败：%1").arg(error),
            QStringLiteral("MYSQL_PROJECT_RECORD_INVALID"),
            false,
        });
    }
    return DbResult<project::Project>::success(std::move(result));
}

}  // namespace

class MySqlProjectRepository::Impl
{
public:
    explicit Impl(QString connectionName)
        : connectionName(std::move(connectionName))
    {
    }

    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        removeMySqlDatabase(connectionName);
    }

    DbResult<void> verifyThread() const
    {
        return owner.verifyAccess(QStringLiteral("mysql-project-repository"));
    }

    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlProjectRepository::MySqlProjectRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

MySqlProjectRepository::~MySqlProjectRepository() = default;

DbResult<bool> MySqlProjectRepository::withUnconfiguredInstance(const std::function<void()> &action)
{
    const auto thread=m_impl->verifyThread();
    if(!thread)return DbResult<bool>::failure(thread.error());
    auto &db=m_impl->database;
    QSqlQuery setup(db);
    if(!setup.exec("SET SESSION innodb_lock_wait_timeout=2")
        ||!setup.exec("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")||!db.transaction())
        return DbResult<bool>::failure(sqlError(QStringLiteral("无法核验工程配置状态"),db.lastError(),"BUSINESS_PROJECT_GUARD_BEGIN"));
    const auto rollback=qScopeGuard([&]{db.rollback();});
    // Lock existing parents and the insertion gap before checking children.
    // Draft creation and engineering writes already lock their project parent.
    QSqlQuery projects(db);
    if(!projects.exec("SELECT project_status,active_revision_id FROM projects ORDER BY project_id LIMIT 2 FOR UPDATE"))
        return DbResult<bool>::failure(sqlError(QStringLiteral("无法锁定工程状态"),projects.lastError(),"BUSINESS_PROJECT_GUARD_LOCK"));
    int count=0;
    while(projects.next()){
        if(++count>1||projects.value(0).toString()!=u"pending_activation"||!projects.value(1).isNull())
            return DbResult<bool>::success(false);
    }
    projects.finish();
    QSqlQuery revisions(db);
    if(!revisions.exec("SELECT revision_id FROM project_revisions ORDER BY revision_id LIMIT 1 FOR UPDATE"))
        return DbResult<bool>::failure(sqlError(QStringLiteral("无法核验工程修订"),revisions.lastError(),"BUSINESS_REVISION_GUARD_LOCK"));
    if(revisions.next())return DbResult<bool>::success(false);
    revisions.finish();
    action();
    return DbResult<bool>::success(true);
}

DbResult<std::unique_ptr<MySqlProjectRepository>> MySqlProjectRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<std::unique_ptr<MySqlProjectRepository>>::failure(DbError{
            DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING"),
            false,
        });
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty()) {
        return DbResult<std::unique_ptr<MySqlProjectRepository>>::failure(
            validationError(QStringLiteral("MySQL Repository 连接参数不完整"),
                            QStringLiteral("MYSQL_REPOSITORY_CONFIG_INCOMPLETE")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-project-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(connectionName);
    impl->database = registerMySqlDatabase(connectionName);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) {
        return DbResult<std::unique_ptr<MySqlProjectRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 工程仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_PROJECT_CONNECT_FAILED")));
    }
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
        return DbResult<std::unique_ptr<MySqlProjectRepository>>::failure(sqlError(
            QStringLiteral("无法把 MySQL 工程仓储会话设置为 UTC"), timezone.lastError(),
            QStringLiteral("MYSQL_PROJECT_TIMEZONE_FAILED")));
    }

    return DbResult<std::unique_ptr<MySqlProjectRepository>>::success(
        std::unique_ptr<MySqlProjectRepository>(
            new MySqlProjectRepository(std::move(impl))));
}

DbResult<project::Project> MySqlProjectRepository::create(
    const project::Project &candidate)
{
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<project::Project>::failure(thread.error());

    project::Project normalized = candidate;
    normalized.name = normalized.name.trimmed();
    normalized.rowVersion = 1;
    QString validation;
    if (!project::validateProject(normalized, &validation)) {
        return DbResult<project::Project>::failure(validationError(
            validation, QStringLiteral("PROJECT_CREATE_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "INSERT INTO projects "
        "(project_id, name, project_status, active_revision_id, row_version, "
        "created_at, updated_at) VALUES (?, ?, ?, NULLIF(?, ''), 1, "
        "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    query.addBindValue(normalized.projectId);
    query.addBindValue(normalized.name);
    query.addBindValue(project::projectStatusName(normalized.status));
    query.addBindValue(normalized.activeRevisionId);
    if (!query.exec()) {
        return DbResult<project::Project>::failure(sqlError(
            QStringLiteral("无法创建工程"), query.lastError(),
            QStringLiteral("MYSQL_PROJECT_CREATE_FAILED")));
    }

    const auto created = findById(normalized.projectId);
    if (!created)
        return DbResult<project::Project>::failure(created.error());
    if (!created.value().has_value()) {
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::CommitResultUnknown,
            QStringLiteral("工程写入后无法确认结果"),
            QStringLiteral("MYSQL_PROJECT_CREATE_RESULT_UNKNOWN"),
            false,
        });
    }
    return DbResult<project::Project>::success(*created.value());
}

DbResult<std::optional<project::Project>> MySqlProjectRepository::findById(
    QStringView projectId)
{
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<std::optional<project::Project>>::failure(thread.error());

    project::Project validationCandidate;
    validationCandidate.projectId = projectId.toString();
    validationCandidate.name = QStringLiteral("validation");
    QString validation;
    if (!project::validateProject(validationCandidate, &validation)) {
        return DbResult<std::optional<project::Project>>::failure(validationError(
            validation, QStringLiteral("PROJECT_ID_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT project_id, name, project_status, active_revision_id, row_version, "
        "created_at, updated_at FROM projects WHERE project_id=?"));
    query.addBindValue(projectId.toString());
    if (!query.exec()) {
        return DbResult<std::optional<project::Project>>::failure(sqlError(
            QStringLiteral("无法读取工程"), query.lastError(),
            QStringLiteral("MYSQL_PROJECT_READ_FAILED")));
    }
    if (!query.next())
        return DbResult<std::optional<project::Project>>::success(std::nullopt);

    auto decoded = projectFromCurrentRow(query);
    if (!decoded)
        return DbResult<std::optional<project::Project>>::failure(decoded.error());
    return DbResult<std::optional<project::Project>>::success(decoded.takeValue());
}

DbResult<project::Project> MySqlProjectRepository::rename(
    QStringView projectId, quint64 expectedRowVersion, QStringView newName)
{
    const auto thread = m_impl->verifyThread();
    if (!thread)
        return DbResult<project::Project>::failure(thread.error());

    project::Project validationCandidate;
    validationCandidate.projectId = projectId.toString();
    validationCandidate.name = newName.toString().trimmed();
    validationCandidate.rowVersion = expectedRowVersion;
    QString validation;
    if (!project::validateProject(validationCandidate, &validation)) {
        return DbResult<project::Project>::failure(validationError(
            validation, QStringLiteral("PROJECT_RENAME_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "UPDATE projects SET name=?, row_version=row_version+1, "
        "updated_at=UTC_TIMESTAMP(6) WHERE project_id=? AND row_version=?"));
    query.addBindValue(validationCandidate.name);
    query.addBindValue(validationCandidate.projectId);
    query.addBindValue(QVariant::fromValue(expectedRowVersion));
    if (!query.exec()) {
        return DbResult<project::Project>::failure(sqlError(
            QStringLiteral("无法更新工程名称"), query.lastError(),
            QStringLiteral("MYSQL_PROJECT_RENAME_FAILED")));
    }
    if (query.numRowsAffected() != 1) {
        const auto existing = findById(projectId);
        if (!existing)
            return DbResult<project::Project>::failure(existing.error());
        if (!existing.value().has_value()) {
            return DbResult<project::Project>::failure(DbError{
                DbErrorCode::NotFound,
                QStringLiteral("工程不存在"),
                QStringLiteral("PROJECT_NOT_FOUND"),
                false,
            });
        }
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::Conflict,
            QStringLiteral("工程已被其他操作修改，请刷新后重试"),
            QStringLiteral("PROJECT_ROW_VERSION_CONFLICT"),
            false,
        });
    }

    const auto updated = findById(projectId);
    if (!updated)
        return DbResult<project::Project>::failure(updated.error());
    if (!updated.value().has_value()) {
        return DbResult<project::Project>::failure(DbError{
            DbErrorCode::CommitResultUnknown,
            QStringLiteral("工程更新后无法确认结果"),
            QStringLiteral("MYSQL_PROJECT_RENAME_RESULT_UNKNOWN"),
            false,
        });
    }
    return DbResult<project::Project>::success(*updated.value());
}

}  // namespace powercommscada::persistence::mysql
