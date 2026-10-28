#include "MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"

#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/PermissionCatalog.h"

#include <QCryptographicHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {

const QString kUserId = QStringLiteral("builtin-admin");
const QString kUsername = QStringLiteral("admin");
const QString kRoleId = QStringLiteral("builtin-administrator");
const QString kProjectId = QStringLiteral("default-project");
const QString kBindingId = QStringLiteral("builtin-admin-default-project");

DbError fixedError(DbErrorCode code, QString message, QString diagnostic,
                   bool retryable = false)
{
    return DbError{code, std::move(message), std::move(diagnostic), retryable};
}

DbError sqlError(QString message, const QSqlError &error, QString fallback)
{
    const QString native = error.nativeErrorCode().trimmed();
    bool ok = false;
    const int number = native.toInt(&ok);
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
    return fixedError(code, std::move(message),
                      native.isEmpty() ? std::move(fallback)
                                       : QStringLiteral("QMYSQL:%1").arg(native),
                      retryable);
}

class ConnectionCleanup final
{
public:
    explicit ConnectionCleanup(QString connectionName)
        : m_connectionName(std::move(connectionName))
    {
    }

    ~ConnectionCleanup()
    {
        removeMySqlDatabase(m_connectionName);
    }

private:
    QString m_connectionName;
};

class NamedLock final
{
public:
    explicit NamedLock(QSqlDatabase &database)
        : m_database(database)
    {
    }

    ~NamedLock()
    {
        if (!m_acquired)
            return;
        QSqlQuery release(m_database);
        release.prepare(QStringLiteral("SELECT RELEASE_LOCK(?)"));
        release.addBindValue(m_name);
        release.exec();
    }

    DbResult<void> acquire(const QString &name)
    {
        m_name = name;
        QSqlQuery query(m_database);
        query.prepare(QStringLiteral("SELECT GET_LOCK(?, 10)"));
        query.addBindValue(m_name);
        if (!query.exec() || !query.next()) {
            return DbResult<void>::failure(sqlError(
                QStringLiteral("无法获取默认管理员初始化锁"), query.lastError(),
                QStringLiteral("MYSQL_BOOTSTRAP_LOCK_FAILED")));
        }
        if (query.value(0).toInt() != 1) {
            return DbResult<void>::failure(fixedError(
                DbErrorCode::Timeout,
                QStringLiteral("等待默认管理员初始化锁超时"),
                QStringLiteral("MYSQL_BOOTSTRAP_LOCK_TIMEOUT"), true));
        }
        m_acquired = true;
        return DbResult<void>::success();
    }

private:
    QSqlDatabase &m_database;
    QString m_name;
    bool m_acquired = false;
};

bool execPrepared(QSqlDatabase database, QString sql,
                  const QList<QVariant> &values, DbError *error,
                  QString message, QString diagnostic)
{
    QSqlQuery query(database);
    query.prepare(std::move(sql));
    for (const QVariant &value : values)
        query.addBindValue(value);
    if (query.exec())
        return true;
    if (error)
        *error = sqlError(std::move(message), query.lastError(),
                          std::move(diagnostic));
    return false;
}

}  // namespace

DbResult<DefaultAdministratorBootstrapReport>
MySqlDefaultAdministratorBootstrap::ensure(
    const MySqlProbeConfig &config, QStringView databasePassword,
    const identity::StoredPasswordHash &passwordHash)
{
    identity::LoginIdentityRecord candidate;
    candidate.user.userId = kUserId;
    candidate.user.username = kUsername;
    candidate.user.normalizedUsername = identity::normalizeUsername(kUsername);
    candidate.user.displayName = QStringLiteral("系统管理员");
    candidate.user.authzVersion = 2;
    candidate.password = passwordHash;
    QString validation;
    if (!identity::validateLoginIdentityRecord(candidate, &validation)) {
        return DbResult<DefaultAdministratorBootstrapReport>::failure(
            fixedError(DbErrorCode::InvalidData,
                       QStringLiteral("默认管理员记录无效：%1").arg(validation),
                       QStringLiteral("DEFAULT_ADMIN_RECORD_INVALID")));
    }
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<DefaultAdministratorBootstrapReport>::failure(
            fixedError(DbErrorCode::Unavailable,
                       QStringLiteral("Qt QMYSQL 驱动不可用"),
                       QStringLiteral("QMYSQL_DRIVER_MISSING")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-default-admin-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        ConnectionCleanup cleanup(connectionName);
        QSqlDatabase database = registerMySqlDatabase(connectionName);
        database.setHostName(config.host);
        database.setPort(config.port);
        database.setDatabaseName(config.databaseName);
        database.setConnectOptions(config.connectOptions);
        if (!database.open(config.username, databasePassword.toString())) {
            const DbError error = sqlError(
                QStringLiteral("无法连接 MySQL 默认管理员初始化仓储"),
                database.lastError(),
                QStringLiteral("MYSQL_BOOTSTRAP_CONNECT_FAILED"));
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }
        QSqlQuery timezone(database);
        if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
            const DbError error = sqlError(
                QStringLiteral("无法设置默认管理员初始化会话时区"),
                timezone.lastError(),
                QStringLiteral("MYSQL_BOOTSTRAP_TIMEZONE_FAILED"));
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }

        NamedLock lock(database);
        const QString databaseLockSuffix = QString::fromLatin1(
            QCryptographicHash::hash(config.databaseName.toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex()
                .left(32));
        const auto locked = lock.acquire(
            QStringLiteral("powercommscada:bootstrap:%1")
                .arg(databaseLockSuffix));
        if (!locked) {
            const DbError error = locked.error();
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }

        QSqlQuery existingAdministrator(database);
        existingAdministrator.prepare(QStringLiteral(
            "SELECT user_id FROM iam_users WHERE username_normalized=? LIMIT 1"));
        existingAdministrator.addBindValue(identity::normalizeUsername(kUsername));
        if (!existingAdministrator.exec()) {
            const DbError error = sqlError(
                QStringLiteral("无法检查默认管理员是否存在"),
                existingAdministrator.lastError(),
                QStringLiteral("MYSQL_BOOTSTRAP_ADMIN_CHECK_FAILED"));
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }
        if (existingAdministrator.next()) {
            DefaultAdministratorBootstrapReport report;
            return DbResult<DefaultAdministratorBootstrapReport>::success(report);
        }

        if (!database.transaction()) {
            const DbError error = sqlError(
                QStringLiteral("无法开始默认管理员初始化事务"),
                database.lastError(),
                QStringLiteral("MYSQL_BOOTSTRAP_TRANSACTION_BEGIN_FAILED"));
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }

        DbError writeError;
        bool written = execPrepared(
            database,
            QStringLiteral(
                "INSERT INTO projects "
                "(project_id, name, project_status, active_revision_id, row_version, created_at, updated_at) "
                "VALUES (?, ?, 'pending_activation', NULL, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6)) "
                "ON DUPLICATE KEY UPDATE project_id=VALUES(project_id)"),
            {kProjectId, QStringLiteral("默认工程")}, &writeError,
            QStringLiteral("无法创建默认工程"),
            QStringLiteral("MYSQL_BOOTSTRAP_PROJECT_CREATE_FAILED"));
        if (written) {
            written = execPrepared(
                database,
                QStringLiteral(
                    "INSERT INTO iam_roles "
                    "(role_id, role_name, enabled, row_version, created_at, updated_at) "
                    "VALUES (?, ?, 1, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6)) "
                    "ON DUPLICATE KEY UPDATE role_name=VALUES(role_name), enabled=1, "
                    "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6)"),
                {kRoleId, QStringLiteral("系统管理员")}, &writeError,
                QStringLiteral("无法创建默认管理员角色"),
                QStringLiteral("MYSQL_BOOTSTRAP_ROLE_CREATE_FAILED"));
        }

        QStringList permissions = identity::PermissionCatalog::knownPermissions().values();
        std::sort(permissions.begin(), permissions.end());
        for (const QString &permission : permissions) {
            if (!written)
                break;
            written = execPrepared(
                database,
                QStringLiteral(
                    "INSERT INTO iam_role_permissions "
                    "(role_id, permission_key, created_at) VALUES (?, ?, UTC_TIMESTAMP(6)) "
                    "ON DUPLICATE KEY UPDATE permission_key=VALUES(permission_key)"),
                {kRoleId, permission}, &writeError,
                QStringLiteral("无法写入默认管理员权限"),
                QStringLiteral("MYSQL_BOOTSTRAP_PERMISSION_CREATE_FAILED"));
        }

        if (written) {
            written = execPrepared(
                database,
                QStringLiteral(
                    "INSERT INTO iam_users "
                    "(user_id, username, username_normalized, display_name, enabled, "
                    "password_change_required, authz_version, row_version, created_at, updated_at) "
                    "VALUES (?, ?, ?, ?, 1, 0, 2, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"),
                {kUserId, kUsername, candidate.user.normalizedUsername,
                 candidate.user.displayName},
                &writeError, QStringLiteral("无法创建默认管理员用户"),
                QStringLiteral("MYSQL_BOOTSTRAP_USER_CREATE_FAILED"));
        }
        if (written) {
            written = execPrepared(
                database,
                QStringLiteral(
                    "INSERT INTO iam_password_credentials "
                    "(user_id, algorithm, format_version, iterations, salt, derived_key, "
                    "pepper_ref, created_at, updated_at) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"),
                {kUserId, passwordHash.algorithm, passwordHash.formatVersion,
                 passwordHash.iterations, passwordHash.salt,
                 passwordHash.derivedKey, passwordHash.pepperRef},
                &writeError, QStringLiteral("无法创建默认管理员密码凭据"),
                QStringLiteral("MYSQL_BOOTSTRAP_CREDENTIAL_CREATE_FAILED"));
        }
        if (written) {
            written = execPrepared(
                database,
                QStringLiteral(
                    "INSERT INTO iam_subject_role_scope_bindings "
                    "(binding_id, subject_type, subject_id, role_id, project_id, scope_type, "
                    "scope_id, valid_from, valid_until, enabled, row_version, created_at, updated_at) "
                    "VALUES (?, 'human_user', ?, ?, ?, 'project', ?, NULL, NULL, 1, 1, "
                    "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"),
                {kBindingId, kUserId, kRoleId, kProjectId, kProjectId},
                &writeError, QStringLiteral("无法创建默认管理员授权绑定"),
                QStringLiteral("MYSQL_BOOTSTRAP_BINDING_CREATE_FAILED"));
        }

        for (const QString &permission : permissions) {
            if (!written) break;
            written = execPrepared(database,QStringLiteral(
                "INSERT INTO iam_role_delegable_permissions(role_id,permission_key,created_at) VALUES(?,?,UTC_TIMESTAMP(6)) "
                "ON DUPLICATE KEY UPDATE permission_key=VALUES(permission_key)"),
                {kRoleId,permission},&writeError,QStringLiteral("无法登记初始化授权上限"),
                QStringLiteral("MYSQL_BOOTSTRAP_DELEGATION_CREATE_FAILED"));
        }
        if (written) written = execPrepared(database,QStringLiteral(
            "INSERT INTO iam_project_users(project_id,user_id) VALUES(?,?)"),{kProjectId,kUserId},
            &writeError,QStringLiteral("无法登记管理员工程成员"),QStringLiteral("MYSQL_BOOTSTRAP_MEMBER_CREATE_FAILED"));
        if (written) written = execPrepared(database,QStringLiteral(
            "INSERT IGNORE INTO iam_project_roles(project_id,role_id) VALUES(?,?)"),{kProjectId,kRoleId},
            &writeError,QStringLiteral("无法登记管理员角色归属"),QStringLiteral("MYSQL_BOOTSTRAP_ROLE_DIRECTORY_FAILED"));
        if (written) {
            identity::audit::AuditEvent event;event.projectId=kProjectId;event.actorId=QStringLiteral("installation");
            event.action=QStringLiteral("identity.bootstrap");event.subjectType=QStringLiteral("human_user");
            event.subjectId=kUserId;event.outcome=QStringLiteral("success");event.occurredAtUtc=QDateTime::currentDateTimeUtc();
            event.context.sourceId=QStringLiteral("installation");event.context.reasonCode=QStringLiteral("INITIAL_ADMINISTRATOR_SETUP");
            event.details.insert(QStringLiteral("passwordChangeRequired"),false);
            const auto saved=appendAuditWithinTransaction(database,event);
            if (!saved) { written=false;writeError=saved.error(); }
        }

        if (!written) {
            database.rollback();
            return DbResult<DefaultAdministratorBootstrapReport>::failure(
                writeError);
        }
        if (!database.commit()) {
            const QSqlError commitFailure = database.lastError();
            const QString native = commitFailure.nativeErrorCode().trimmed();
            const bool unknown = commitFailure.type() == QSqlError::ConnectionError
                || native == QStringLiteral("2006") || native == QStringLiteral("2013")
                || native == QStringLiteral("2055");
            if (!unknown)
                database.rollback();
            const DbError error = fixedError(
                unknown
                    ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
                unknown
                    ? QStringLiteral("默认管理员初始化提交结果未知，需按稳定 ID 查证")
                    : QStringLiteral("无法提交默认管理员初始化事务"),
                commitFailure.nativeErrorCode().isEmpty()
                    ? QStringLiteral("MYSQL_BOOTSTRAP_COMMIT_FAILED")
                    : QStringLiteral("QMYSQL:%1")
                          .arg(commitFailure.nativeErrorCode()));
            return DbResult<DefaultAdministratorBootstrapReport>::failure(error);
        }

        DefaultAdministratorBootstrapReport report;
        report.created = true;
        report.userId = kUserId;
        report.projectId = kProjectId;
        return DbResult<DefaultAdministratorBootstrapReport>::success(report);
    }
}

}  // namespace powercommscada::persistence::mysql
