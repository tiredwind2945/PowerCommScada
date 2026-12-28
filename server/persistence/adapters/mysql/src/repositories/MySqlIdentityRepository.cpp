#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/MySqlIdentityConnectionRecovery.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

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
    } else if (isIdentityConnectionLost(error)) {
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

DbResult<identity::LoginIdentityRecord> identityFromCurrentRow(const QSqlQuery &query)
{
    identity::LoginIdentityRecord result;
    result.user.userId = query.value(0).toString();
    result.user.username = query.value(1).toString();
    result.user.normalizedUsername = query.value(2).toString();
    result.user.displayName = query.value(3).toString();
    result.user.enabled = query.value(4).toInt() == 1;
    result.user.passwordChangeRequired = query.value(5).toInt() == 1;
    result.user.authzVersion = query.value(6).toULongLong();
    result.user.rowVersion = query.value(7).toULongLong();
    result.user.createdAtUtc = utcDateTime(query.value(8));
    result.user.updatedAtUtc = utcDateTime(query.value(9));
    result.password.algorithm = query.value(10).toString();
    result.password.formatVersion = query.value(11).toInt();
    result.password.iterations = query.value(12).toInt();
    result.password.salt = query.value(13).toByteArray();
    result.password.derivedKey = query.value(14).toByteArray();
    result.password.pepperRef = query.value(15).toString();

    QString validation;
    if (!identity::validateLoginIdentityRecord(result, &validation)) {
        return DbResult<identity::LoginIdentityRecord>::failure(DbError{
            DbErrorCode::InvalidData,
            QStringLiteral("数据库身份记录校验失败：%1").arg(validation),
            QStringLiteral("MYSQL_IDENTITY_RECORD_INVALID"),
            false,
        });
    }
    return DbResult<identity::LoginIdentityRecord>::success(std::move(result));
}

}  // namespace

class MySqlIdentityRepository::Impl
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

    DbResult<void> prepareConnection()
    {
        const auto access = owner.verifyAccess(QStringLiteral("mysql-identity-repository"));
        return access ? recovery.prepare(database) : access;
    }

    MySqlIdentityConnectionRecovery recovery;
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlIdentityRepository::MySqlIdentityRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

MySqlIdentityRepository::~MySqlIdentityRepository() = default;

DbResult<void> MySqlIdentityRepository::enableConnectionRecovery(
    std::function<std::optional<QString>()> resolvePassword)
{
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-identity-repository"));
    return access ? m_impl->recovery.enable(m_impl->database, std::move(resolvePassword)) : access;
}


DbResult<std::unique_ptr<MySqlIdentityRepository>> MySqlIdentityRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<std::unique_ptr<MySqlIdentityRepository>>::failure(DbError{
            DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING"),
            false,
        });
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty()) {
        return DbResult<std::unique_ptr<MySqlIdentityRepository>>::failure(
            validationError(QStringLiteral("MySQL 身份仓储连接参数不完整"),
                            QStringLiteral("MYSQL_IDENTITY_CONFIG_INCOMPLETE")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-identity-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(connectionName);
    impl->database = registerMySqlDatabase(connectionName);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) {
        return DbResult<std::unique_ptr<MySqlIdentityRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 身份仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_IDENTITY_CONNECT_FAILED")));
    }
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
        return DbResult<std::unique_ptr<MySqlIdentityRepository>>::failure(sqlError(
            QStringLiteral("无法把 MySQL 身份仓储会话设置为 UTC"), timezone.lastError(),
            QStringLiteral("MYSQL_IDENTITY_TIMEZONE_FAILED")));
    }

    return DbResult<std::unique_ptr<MySqlIdentityRepository>>::success(
        std::unique_ptr<MySqlIdentityRepository>(
            new MySqlIdentityRepository(std::move(impl))));
}

DbResult<identity::LoginIdentityRecord> MySqlIdentityRepository::create(
    const identity::LoginIdentityRecord &candidate)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::LoginIdentityRecord>::failure(thread.error());

    identity::LoginIdentityRecord normalized = candidate;
    normalized.user.username = normalized.user.username.trimmed();
    normalized.user.normalizedUsername =
        identity::normalizeUsername(normalized.user.username);
    normalized.user.displayName = normalized.user.displayName.trimmed();
    normalized.user.rowVersion = 1;
    normalized.user.createdAtUtc = {};
    normalized.user.updatedAtUtc = {};
    QString validation;
    if (!identity::validateLoginIdentityRecord(normalized, &validation)) {
        return DbResult<identity::LoginIdentityRecord>::failure(validationError(
            validation, QStringLiteral("IDENTITY_CREATE_INVALID")));
    }

    if (!m_impl->database.transaction()) {
        return DbResult<identity::LoginIdentityRecord>::failure(sqlError(
            QStringLiteral("无法开始创建身份事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_IDENTITY_TRANSACTION_BEGIN_FAILED")));
    }

    QSqlQuery user(m_impl->database);
    user.prepare(QStringLiteral(
        "INSERT INTO iam_users "
        "(user_id, username, username_normalized, display_name, enabled, "
        "password_change_required, authz_version, row_version, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    user.addBindValue(normalized.user.userId);
    user.addBindValue(normalized.user.username);
    user.addBindValue(normalized.user.normalizedUsername);
    user.addBindValue(normalized.user.displayName);
    user.addBindValue(normalized.user.enabled ? 1 : 0);
    user.addBindValue(normalized.user.passwordChangeRequired ? 1 : 0);
    user.addBindValue(QVariant::fromValue(normalized.user.authzVersion));
    if (!user.exec()) {
        const DbError error = sqlError(QStringLiteral("无法创建用户"), user.lastError(),
                                       QStringLiteral("MYSQL_IDENTITY_USER_CREATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::LoginIdentityRecord>::failure(error);
    }

    QSqlQuery credential(m_impl->database);
    credential.prepare(QStringLiteral(
        "INSERT INTO iam_password_credentials "
        "(user_id, algorithm, format_version, iterations, salt, derived_key, "
        "pepper_ref, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    credential.addBindValue(normalized.user.userId);
    credential.addBindValue(normalized.password.algorithm);
    credential.addBindValue(normalized.password.formatVersion);
    credential.addBindValue(normalized.password.iterations);
    credential.addBindValue(normalized.password.salt);
    credential.addBindValue(normalized.password.derivedKey);
    credential.addBindValue(normalized.password.pepperRef);
    if (!credential.exec()) {
        const DbError error = sqlError(
            QStringLiteral("无法创建密码凭据"), credential.lastError(),
            QStringLiteral("MYSQL_IDENTITY_CREDENTIAL_CREATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::LoginIdentityRecord>::failure(error);
    }

    if (!m_impl->database.commit()) {
        const QSqlError commitError = m_impl->database.lastError();
        const bool unknown = isIdentityConnectionLost(commitError);
        if (!unknown)
            m_impl->database.rollback();
        return DbResult<identity::LoginIdentityRecord>::failure(DbError{
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("身份提交结果未知，必须按 userId 查证")
                    : QStringLiteral("无法提交创建身份事务"),
            commitError.nativeErrorCode().isEmpty()
                ? QStringLiteral("MYSQL_IDENTITY_COMMIT_FAILED")
                : QStringLiteral("QMYSQL:%1").arg(commitError.nativeErrorCode()),
            false,
        });
    }

    const auto created = findById(normalized.user.userId);
    if (!created)
        return DbResult<identity::LoginIdentityRecord>::failure(created.error());
    if (!created.value().has_value()) {
        return DbResult<identity::LoginIdentityRecord>::failure(DbError{
            DbErrorCode::CommitResultUnknown,
            QStringLiteral("身份写入后无法确认结果"),
            QStringLiteral("MYSQL_IDENTITY_CREATE_RESULT_UNKNOWN"),
            false,
        });
    }
    return DbResult<identity::LoginIdentityRecord>::success(*created.value());
}

DbResult<std::optional<identity::LoginIdentityRecord>>
MySqlIdentityRepository::findForLogin(QStringView username)
{
    const QString normalized = identity::normalizeUsername(username);
    if (normalized.isEmpty() || normalized.size() > 128) {
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(
            validationError(QStringLiteral("登录用户名无效"),
                            QStringLiteral("IDENTITY_USERNAME_INVALID")));
    }
    return findOne(QStringLiteral("username_normalized"), normalized);
}

DbResult<std::optional<identity::LoginIdentityRecord>>
MySqlIdentityRepository::findById(QStringView userId)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    const QString id = userId.toString();
    if (!idPattern.match(id).hasMatch()) {
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(
            validationError(QStringLiteral("userId 无效"),
                            QStringLiteral("IDENTITY_USER_ID_INVALID")));
    }
    return findOne(QStringLiteral("user_id"), id);
}

DbResult<std::optional<identity::LoginIdentityRecord>>
MySqlIdentityRepository::findOne(QStringView column, const QString &value)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-identity-repository"));
    if (!thread) {
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(
            thread.error());
    }
    if (column != QStringLiteral("user_id")
        && column != QStringLiteral("username_normalized")) {
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(
            validationError(QStringLiteral("身份查询字段无效"),
                            QStringLiteral("IDENTITY_QUERY_COLUMN_INVALID")));
    }

    const auto readError = [](const QSqlError &error) {
        return sqlError(QStringLiteral("无法读取身份记录"), error,
                        QStringLiteral("MYSQL_IDENTITY_READ_FAILED"));
    };
    auto selected = m_impl->recovery.select(m_impl->database, QStringLiteral(
                      "SELECT u.user_id, u.username, u.username_normalized, "
                      "u.display_name, u.enabled, u.password_change_required, "
                      "u.authz_version, u.row_version, u.created_at, u.updated_at, "
                      "c.algorithm, c.format_version, c.iterations, c.salt, "
                      "c.derived_key, c.pepper_ref "
                      "FROM iam_users u JOIN iam_password_credentials c "
                      "ON c.user_id=u.user_id WHERE u.%1=?")
                      .arg(column), value, readError);
    if (!selected)
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(selected.error());
    auto query = selected.takeValue();
    if (!query.next()) {
        if (query.lastError().isValid())
            return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(readError(query.lastError()));
        return DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            std::nullopt);
    }

    auto decoded = identityFromCurrentRow(query);
    if (!decoded) {
        return DbResult<std::optional<identity::LoginIdentityRecord>>::failure(
            decoded.error());
    }
    return DbResult<std::optional<identity::LoginIdentityRecord>>::success(
        decoded.takeValue());
}

DbResult<void> MySqlIdentityRepository::changePassword(
    QStringView userId, quint64 expectedRowVersion,
    const identity::StoredPasswordHash &password, const QDateTime &nowUtc)
{
    return changePasswordAudited(userId,expectedRowVersion,password,nowUtc,{});
}

DbResult<void> MySqlIdentityRepository::changePasswordAudited(
    QStringView userId, quint64 expectedRowVersion,
    const identity::StoredPasswordHash &password, const QDateTime &nowUtc,
    const identity::audit::AuditContext &context)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<void>::failure(thread.error());
    if (userId.isEmpty() || expectedRowVersion == 0
        || !nowUtc.isValid() || nowUtc.timeSpec() != Qt::UTC
        || !identity::PasswordHasher{}.supports(password)) {
        return DbResult<void>::failure(validationError(
            QStringLiteral("改密参数无效"),
            QStringLiteral("IDENTITY_PASSWORD_CHANGE_INVALID")));
    }
    if (!m_impl->database.transaction()) {
        return DbResult<void>::failure(sqlError(
            QStringLiteral("无法开始改密事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_PASSWORD_CHANGE_BEGIN_FAILED")));
    }
    QSqlQuery user(m_impl->database);
    user.prepare(QStringLiteral(
        "UPDATE iam_users SET authz_version=authz_version+1, "
        "row_version=row_version+1, password_change_required=0, "
        "updated_at=UTC_TIMESTAMP(6) WHERE user_id=? AND row_version=? AND enabled=1"));
    user.addBindValue(userId.toString());
    user.addBindValue(QVariant::fromValue(expectedRowVersion));
    if (!user.exec()) {
        const DbError error = sqlError(QStringLiteral("无法更新用户版本"),
                                       user.lastError(),
                                       QStringLiteral("MYSQL_PASSWORD_USER_UPDATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<void>::failure(error);
    }
    if (user.numRowsAffected() != 1) {
        m_impl->database.rollback();
        return DbResult<void>::failure(DbError{
            DbErrorCode::Conflict, QStringLiteral("用户状态已变化，请重试"),
            QStringLiteral("IDENTITY_PASSWORD_VERSION_CONFLICT"), false});
    }
    QSqlQuery credential(m_impl->database);
    credential.prepare(QStringLiteral(
        "UPDATE iam_password_credentials SET algorithm=?, format_version=?, "
        "iterations=?, salt=?, derived_key=?, pepper_ref=?, "
        "updated_at=UTC_TIMESTAMP(6) WHERE user_id=?"));
    credential.addBindValue(password.algorithm);
    credential.addBindValue(password.formatVersion);
    credential.addBindValue(password.iterations);
    credential.addBindValue(password.salt);
    credential.addBindValue(password.derivedKey);
    credential.addBindValue(password.pepperRef);
    credential.addBindValue(userId.toString());
    if (!credential.exec() || credential.numRowsAffected() != 1) {
        const DbError error = credential.lastError().isValid()
            ? sqlError(QStringLiteral("无法更新密码摘要"), credential.lastError(),
                       QStringLiteral("MYSQL_PASSWORD_CREDENTIAL_UPDATE_FAILED"))
            : DbError{DbErrorCode::InvalidData,
                      QStringLiteral("密码凭据不存在"),
                      QStringLiteral("MYSQL_PASSWORD_CREDENTIAL_MISSING"), false};
        m_impl->database.rollback();
        return DbResult<void>::failure(error);
    }
    QSqlQuery sessions(m_impl->database);
    sessions.prepare(QStringLiteral(
        "UPDATE iam_sessions SET revoked_at=?, revoke_reason='password_changed', "
        "row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL"));
    sessions.addBindValue(nowUtc);
    sessions.addBindValue(userId.toString());
    if (!sessions.exec()) {
        const DbError error = sqlError(QStringLiteral("无法撤销用户会话"),
                                       sessions.lastError(),
                                       QStringLiteral("MYSQL_PASSWORD_SESSIONS_REVOKE_FAILED"));
        m_impl->database.rollback();
        return DbResult<void>::failure(error);
    }
    QSqlQuery memberships(m_impl->database);
    memberships.prepare(QStringLiteral("SELECT project_id FROM iam_project_users WHERE user_id=?"));
    memberships.addBindValue(userId.toString());
    if (!memberships.exec()) {
        m_impl->database.rollback();return DbResult<void>::failure(sqlError(QStringLiteral("无法读取改密审计范围"),memberships.lastError(),QStringLiteral("MYSQL_PASSWORD_AUDIT_SCOPE_FAILED")));
    }
    QStringList projectIds;while(memberships.next())projectIds.push_back(memberships.value(0).toString());
    if(projectIds.isEmpty())projectIds.push_back(QString{});
    for(const auto &projectId:projectIds) {
        identity::audit::AuditEvent event;event.projectId=projectId;event.actorId=userId.toString();
        event.action=QStringLiteral("identity.password.change");event.subjectType=QStringLiteral("human_user");
        event.subjectId=userId.toString();event.outcome=QStringLiteral("success");event.occurredAtUtc=nowUtc;
        event.context=context;if(event.context.reasonCode.isEmpty())event.context.reasonCode=QStringLiteral("PASSWORD_CHANGED");
        const auto saved=appendAuditWithinTransaction(m_impl->database,event);
        if(!saved){m_impl->database.rollback();return DbResult<void>::failure(saved.error());}
    }
    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        const bool unknown = isIdentityConnectionLost(error);
        if (!unknown)
            m_impl->database.rollback();
        return DbResult<void>::failure(DbError{
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("改密提交结果未知，请重新登录核查")
                    : QStringLiteral("无法提交改密事务"),
            QStringLiteral("MYSQL_PASSWORD_CHANGE_COMMIT_FAILED"), false});
    }
    return DbResult<void>::success();
}

}  // namespace powercommscada::persistence::mysql
