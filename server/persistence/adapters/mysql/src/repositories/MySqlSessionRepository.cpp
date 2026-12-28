#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/MySqlIdentityConnectionRecovery.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <utility>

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

DbError fixedError(DbErrorCode code, QString message, QString diagnostic)
{
    return DbError{code, std::move(message), std::move(diagnostic), false};
}

bool utc(const QDateTime &value)
{
    return value.isValid() && value.timeSpec() == Qt::UTC;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

bool validReason(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

QDateTime optionalUtcDateTime(const QVariant &value)
{
    return value.isNull() ? QDateTime{} : utcDateTime(value);
}

DbResult<identity::SessionRecord> sessionFromCurrentRow(const QSqlQuery &query)
{
    identity::SessionRecord result;
    result.sessionId = query.value(0).toString();
    result.userId = query.value(1).toString();
    result.tokenHash = query.value(2).toByteArray();
    result.authzVersionAtIssue = query.value(3).toULongLong();
    result.createdAtUtc = utcDateTime(query.value(4));
    result.lastActivityAtUtc = utcDateTime(query.value(5));
    result.idleExpiresAtUtc = utcDateTime(query.value(6));
    result.absoluteExpiresAtUtc = utcDateTime(query.value(7));
    result.revokedAtUtc = optionalUtcDateTime(query.value(8));
    result.revokeReason = query.value(9).toString();
    result.rowVersion = query.value(10).toULongLong();

    QString validation;
    if (!identity::validateSessionRecord(result, &validation)) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::InvalidData,
            QStringLiteral("数据库会话记录校验失败：%1").arg(validation),
            QStringLiteral("MYSQL_SESSION_RECORD_INVALID")));
    }
    return DbResult<identity::SessionRecord>::success(std::move(result));
}

QString sessionColumns()
{
    return QStringLiteral(
        "session_id, user_id, token_hash, authz_version_at_issue, created_at, "
        "last_activity_at, idle_expires_at, absolute_expires_at, revoked_at, "
        "revoke_reason, row_version");
}

}  // namespace

class MySqlSessionRepository::Impl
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
        const auto access = owner.verifyAccess(QStringLiteral("mysql-session-repository"));
        return access ? recovery.prepare(database) : access;
    }

    MySqlIdentityConnectionRecovery recovery;
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlSessionRepository::MySqlSessionRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

MySqlSessionRepository::~MySqlSessionRepository() = default;

DbResult<void> MySqlSessionRepository::enableConnectionRecovery(
    std::function<std::optional<QString>()> resolvePassword)
{
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-session-repository"));
    return access ? m_impl->recovery.enable(m_impl->database, std::move(resolvePassword)) : access;
}


DbResult<std::unique_ptr<MySqlSessionRepository>> MySqlSessionRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<std::unique_ptr<MySqlSessionRepository>>::failure(fixedError(
            DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty()) {
        return DbResult<std::unique_ptr<MySqlSessionRepository>>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("MySQL 会话仓储连接参数不完整"),
            QStringLiteral("MYSQL_SESSION_CONFIG_INCOMPLETE")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-session-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(connectionName);
    impl->database = registerMySqlDatabase(connectionName);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) {
        return DbResult<std::unique_ptr<MySqlSessionRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 会话仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_SESSION_CONNECT_FAILED")));
    }
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
        return DbResult<std::unique_ptr<MySqlSessionRepository>>::failure(sqlError(
            QStringLiteral("无法把 MySQL 会话仓储连接设置为 UTC"),
            timezone.lastError(), QStringLiteral("MYSQL_SESSION_TIMEZONE_FAILED")));
    }
    return DbResult<std::unique_ptr<MySqlSessionRepository>>::success(
        std::unique_ptr<MySqlSessionRepository>(
            new MySqlSessionRepository(std::move(impl))));
}

DbResult<identity::SessionRecord> MySqlSessionRepository::create(
    const identity::SessionRecord &candidate)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::SessionRecord>::failure(thread.error());

    identity::SessionRecord session = candidate;
    session.rowVersion = 1;
    QString validation;
    if (session.revokedAtUtc.isValid()
        || !identity::validateSessionRecord(session, &validation)) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::InvalidData,
            session.revokedAtUtc.isValid()
                ? QStringLiteral("不能创建已撤销的会话")
                : validation,
            QStringLiteral("SESSION_CREATE_INVALID")));
    }

    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral(
        "INSERT INTO iam_sessions (session_id, user_id, token_hash, "
        "authz_version_at_issue, created_at, last_activity_at, idle_expires_at, "
        "absolute_expires_at, revoked_at, revoke_reason, row_version) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    insert.addBindValue(session.sessionId);
    insert.addBindValue(session.userId);
    insert.addBindValue(session.tokenHash);
    insert.addBindValue(QVariant::fromValue(session.authzVersionAtIssue));
    insert.addBindValue(session.createdAtUtc);
    insert.addBindValue(session.lastActivityAtUtc);
    insert.addBindValue(session.idleExpiresAtUtc);
    insert.addBindValue(session.absoluteExpiresAtUtc);
    insert.addBindValue(session.revokedAtUtc.isValid()
                            ? QVariant(session.revokedAtUtc)
                            : QVariant(QMetaType::fromType<QDateTime>()));
    insert.addBindValue(session.revokedAtUtc.isValid()
                            ? QVariant(session.revokeReason)
                            : QVariant(QMetaType::fromType<QString>()));
    insert.addBindValue(QVariant::fromValue(session.rowVersion));
    if (!insert.exec()) {
        return DbResult<identity::SessionRecord>::failure(sqlError(
            QStringLiteral("无法创建会话"), insert.lastError(),
            QStringLiteral("MYSQL_SESSION_CREATE_FAILED")));
    }

    const auto created = findBySessionId(session.sessionId);
    if (!created)
        return DbResult<identity::SessionRecord>::failure(created.error());
    if (!created.value().has_value()) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::CommitResultUnknown, QStringLiteral("会话写入后无法确认结果"),
            QStringLiteral("MYSQL_SESSION_CREATE_RESULT_UNKNOWN")));
    }
    return DbResult<identity::SessionRecord>::success(*created.value());
}

DbResult<std::optional<identity::SessionRecord>> MySqlSessionRepository::findById(QStringView sessionId)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread) return DbResult<std::optional<identity::SessionRecord>>::failure(thread.error());
    const auto uuid = QUuid::fromString(sessionId);
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != sessionId)
        return DbResult<std::optional<identity::SessionRecord>>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("会话 ID 必须为稳定 UUID"), QStringLiteral("SESSION_ID_INVALID")));
    return findBySessionId(sessionId);
}

DbResult<std::optional<identity::SessionRecord>>
MySqlSessionRepository::findByTokenHash(QByteArrayView tokenHash)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-session-repository"));
    if (!thread)
        return DbResult<std::optional<identity::SessionRecord>>::failure(thread.error());
    if (tokenHash.size() != 32) {
        return DbResult<std::optional<identity::SessionRecord>>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("会话令牌摘要长度无效"),
            QStringLiteral("SESSION_TOKEN_HASH_INVALID")));
    }

    const auto readError = [](const QSqlError &error) {
        return sqlError(QStringLiteral("无法按令牌摘要读取会话"), error,
                        QStringLiteral("MYSQL_SESSION_READ_FAILED"));
    };
    auto selected = m_impl->recovery.select(
        m_impl->database, QStringLiteral("SELECT %1 FROM iam_sessions WHERE token_hash=?")
                              .arg(sessionColumns()),
        QByteArray(tokenHash.data(), tokenHash.size()), readError);
    if (!selected)
        return DbResult<std::optional<identity::SessionRecord>>::failure(selected.error());
    auto query = selected.takeValue();
    if (!query.next()) {
        if (query.lastError().isValid())
            return DbResult<std::optional<identity::SessionRecord>>::failure(readError(query.lastError()));
        return DbResult<std::optional<identity::SessionRecord>>::success(std::nullopt);
    }
    auto decoded = sessionFromCurrentRow(query);
    if (!decoded)
        return DbResult<std::optional<identity::SessionRecord>>::failure(decoded.error());
    return DbResult<std::optional<identity::SessionRecord>>::success(decoded.takeValue());
}

DbResult<identity::SessionRecord> MySqlSessionRepository::recordActivity(
    QStringView sessionId, quint64 expectedRowVersion,
    const QDateTime &activityUtc, const QDateTime &idleExpiresAtUtc)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::SessionRecord>::failure(thread.error());
    if (!stableId(sessionId) || expectedRowVersion == 0 || !utc(activityUtc)
        || !utc(idleExpiresAtUtc) || idleExpiresAtUtc <= activityUtc) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("会话活动续期参数无效"),
            QStringLiteral("SESSION_ACTIVITY_INVALID")));
    }

    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE iam_sessions SET last_activity_at=?, idle_expires_at=?, "
        "absolute_expires_at=GREATEST(absolute_expires_at, ?), "
        "row_version=row_version+1 WHERE session_id=? AND row_version=? "
        "AND revoked_at IS NULL AND last_activity_at<=? "
        "AND idle_expires_at>? AND absolute_expires_at>?"));
    update.addBindValue(activityUtc);
    update.addBindValue(idleExpiresAtUtc);
    update.addBindValue(idleExpiresAtUtc);
    update.addBindValue(sessionId.toString());
    update.addBindValue(QVariant::fromValue(expectedRowVersion));
    update.addBindValue(activityUtc);
    update.addBindValue(activityUtc);
    update.addBindValue(activityUtc);
    if (!update.exec()) {
        return DbResult<identity::SessionRecord>::failure(sqlError(
            QStringLiteral("无法更新会话活动时间"), update.lastError(),
            QStringLiteral("MYSQL_SESSION_ACTIVITY_FAILED")));
    }
    if (update.numRowsAffected() != 1) {
        const auto current = findBySessionId(sessionId);
        if (!current)
            return DbResult<identity::SessionRecord>::failure(current.error());
        if (!current.value().has_value()) {
            return DbResult<identity::SessionRecord>::failure(fixedError(
                DbErrorCode::NotFound, QStringLiteral("会话不存在"),
                QStringLiteral("SESSION_NOT_FOUND")));
        }
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::Conflict,
            QStringLiteral("会话已变化、已撤销或已过期，不能续期"),
            QStringLiteral("SESSION_ACTIVITY_CONFLICT")));
    }

    const auto current = findBySessionId(sessionId);
    if (!current)
        return DbResult<identity::SessionRecord>::failure(current.error());
    if (!current.value().has_value()) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::CommitResultUnknown, QStringLiteral("会话续期后无法确认结果"),
            QStringLiteral("MYSQL_SESSION_ACTIVITY_RESULT_UNKNOWN")));
    }
    return DbResult<identity::SessionRecord>::success(*current.value());
}

DbResult<identity::SessionRecord> MySqlSessionRepository::revokeByTokenHash(
    QByteArrayView tokenHash, const QDateTime &revokedAtUtc, QStringView reason)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::SessionRecord>::failure(thread.error());
    if (tokenHash.size() != 32 || !utc(revokedAtUtc) || !validReason(reason)) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("会话撤销参数无效"),
            QStringLiteral("SESSION_REVOKE_INVALID")));
    }

    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE iam_sessions SET revoked_at=?, revoke_reason=?, "
        "row_version=row_version+1 WHERE token_hash=? AND revoked_at IS NULL "
        "AND created_at<=?"));
    update.addBindValue(revokedAtUtc);
    update.addBindValue(reason.toString());
    update.addBindValue(QByteArray(tokenHash.data(), tokenHash.size()));
    update.addBindValue(revokedAtUtc);
    if (!update.exec()) {
        return DbResult<identity::SessionRecord>::failure(sqlError(
            QStringLiteral("无法撤销会话"), update.lastError(),
            QStringLiteral("MYSQL_SESSION_REVOKE_FAILED")));
    }

    const auto current = findByTokenHash(tokenHash);
    if (!current)
        return DbResult<identity::SessionRecord>::failure(current.error());
    if (!current.value().has_value()) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("会话不存在"),
            QStringLiteral("SESSION_NOT_FOUND")));
    }
    if (!current.value()->revokedAtUtc.isValid()) {
        return DbResult<identity::SessionRecord>::failure(fixedError(
            DbErrorCode::Conflict, QStringLiteral("会话创建时间晚于撤销时间"),
            QStringLiteral("SESSION_REVOKE_TIME_CONFLICT")));
    }
    return DbResult<identity::SessionRecord>::success(*current.value());
}

DbResult<quint64> MySqlSessionRepository::revokeAllForUser(
    QStringView userId, const QDateTime &revokedAtUtc, QStringView reason)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<quint64>::failure(thread.error());
    if (!stableId(userId) || !utc(revokedAtUtc) || !validReason(reason)) {
        return DbResult<quint64>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("用户会话批量撤销参数无效"),
            QStringLiteral("SESSION_REVOKE_ALL_INVALID")));
    }

    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE iam_sessions SET revoked_at=?, revoke_reason=?, "
        "row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL "
        "AND created_at<=?"));
    update.addBindValue(revokedAtUtc);
    update.addBindValue(reason.toString());
    update.addBindValue(userId.toString());
    update.addBindValue(revokedAtUtc);
    if (!update.exec()) {
        return DbResult<quint64>::failure(sqlError(
            QStringLiteral("无法批量撤销用户会话"), update.lastError(),
            QStringLiteral("MYSQL_SESSION_REVOKE_ALL_FAILED")));
    }
    return DbResult<quint64>::success(
        static_cast<quint64>(std::max<qint64>(0, update.numRowsAffected())));
}

DbResult<std::optional<identity::SessionRecord>>
MySqlSessionRepository::findBySessionId(QStringView sessionId)
{
    if (!stableId(sessionId)) {
        return DbResult<std::optional<identity::SessionRecord>>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("sessionId 无效"),
            QStringLiteral("SESSION_ID_INVALID")));
    }
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral("SELECT %1 FROM iam_sessions WHERE session_id=?")
                      .arg(sessionColumns()));
    query.addBindValue(sessionId.toString());
    if (!query.exec()) {
        return DbResult<std::optional<identity::SessionRecord>>::failure(sqlError(
            QStringLiteral("无法按 ID 读取会话"), query.lastError(),
            QStringLiteral("MYSQL_SESSION_READ_FAILED")));
    }
    if (!query.next())
        return DbResult<std::optional<identity::SessionRecord>>::success(std::nullopt);
    auto decoded = sessionFromCurrentRow(query);
    if (!decoded)
        return DbResult<std::optional<identity::SessionRecord>>::failure(decoded.error());
    return DbResult<std::optional<identity::SessionRecord>>::success(decoded.takeValue());
}

}  // namespace powercommscada::persistence::mysql
