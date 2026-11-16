#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlForwardingRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "../infrastructure/ForwardingPersistencePrivate.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError error(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}
DbError sqlError(QString message, const QSqlError &source, QString diagnostic)
{
    bool numeric = false;
    const auto code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062)
        return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message), QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return {DbErrorCode::Timeout, std::move(message), QStringLiteral("QMYSQL:%1").arg(code), true};
    if (source.type() == QSqlError::ConnectionError)
        return {DbErrorCode::Unavailable, std::move(message), std::move(diagnostic), true};
    return error(DbErrorCode::Internal, std::move(message), std::move(diagnostic));
}
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
QByteArray digest(QByteArrayView bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}
const QString selectConfiguration = QStringLiteral(
    "SELECT r.project_id,d.revision_id,d.row_version,d.configuration_json "
    "FROM project_forwarding_configs d JOIN project_revisions r ON r.revision_id=d.revision_id ");
const QString selectOperation = QStringLiteral(
    "SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,"
    "saved_config_row_version,saved_revision_row_version,created_at "
    "FROM project_forwarding_operations ");
DbResult<project::ForwardingConfigurationRecord> readConfiguration(const QSqlQuery &query)
{
    using Result = DbResult<project::ForwardingConfigurationRecord>;
    project::ForwardingConfigurationRecord record;
    record.projectId = query.value(0).toString();
    record.revisionId = query.value(1).toString();
    record.rowVersion = query.value(2).toULongLong();
    record.configurationJson = query.value(3).toByteArray();
    record.sha256 = digest(record.configurationJson);
    if (!record.rowVersion || !project::validateForwardingConfigurationRecord(record))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库转发配置无效"), QStringLiteral("MYSQL_FORWARDING_CONFIGURATION_INVALID")));
    return Result::success(std::move(record));
}
DbResult<project::ForwardingOperationRecord> readOperation(const QSqlQuery &query)
{
    using Result = DbResult<project::ForwardingOperationRecord>;
    project::ForwardingOperationRecord operation;
    operation.projectId = query.value(0).toString();
    operation.revisionId = query.value(1).toString();
    operation.operationId = query.value(2).toString();
    operation.actorUserId = query.value(3).toString();
    operation.requestSha256 = QByteArray::fromHex(query.value(4).toByteArray());
    operation.contentSha256 = QByteArray::fromHex(query.value(5).toByteArray());
    operation.configurationRowVersion = query.value(6).toULongLong();
    operation.revisionRowVersion = query.value(7).toULongLong();
    operation.createdAtUtc = query.value(8).toDateTime();
    operation.createdAtUtc.setTimeZone(QTimeZone::UTC);
    if (!project::validateForwardingOperationRecord(operation))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("数据库转发操作回执无效"), QStringLiteral("MYSQL_FORWARDING_OPERATION_INVALID")));
    return Result::success(std::move(operation));
}
QByteArray requestDigest(const project::ForwardingConfigurationRecord &record, quint64 configurationVersion,
                        quint64 revisionVersion, QStringView operationId, QStringView actorUserId)
{
    const QJsonObject request{
        {"projectId", record.projectId}, {"revisionId", record.revisionId},
        {"operationId", operationId.toString()}, {"actorUserId", actorUserId.toString()},
        {"contentSha256", QString::fromLatin1(record.sha256.toHex())},
        {"expectedConfigurationRowVersion", QString::number(configurationVersion)},
        {"expectedRevisionRowVersion", QString::number(revisionVersion)}};
    return digest(QJsonDocument(request).toJson(QJsonDocument::Compact));
}
} // namespace

class MySqlForwardingRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = QSqlDatabase(); removeMySqlDatabase(connectionName); }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};
MySqlForwardingRepository::MySqlForwardingRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlForwardingRepository::~MySqlForwardingRepository() = default;

DbResult<std::unique_ptr<MySqlForwardingRepository>> MySqlForwardingRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlForwardingRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("MySQL 转发仓储连接参数不完整"), QStringLiteral("MYSQL_FORWARDING_CONFIG_INCOMPLETE")));
    auto impl = std::make_unique<Impl>(QStringLiteral("powercommscada-forwarding-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->database = registerMySqlDatabase(impl->connectionName);
    impl->database.setHostName(config.host); impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    // Reconnecting during COMMIT could acknowledge a new empty transaction
    // while the original transaction was lost. Operation verification must use
    // an explicitly fresh connection after reporting the result as unknown.
    impl->database.setConnectOptions(config.connectOptions + QStringLiteral(";MYSQL_OPT_RECONNECT=FALSE"));
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 转发仓储"), impl->database.lastError(), QStringLiteral("MYSQL_FORWARDING_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置转发仓储 UTC 时区"), timezone.lastError(), QStringLiteral("MYSQL_FORWARDING_TIMEZONE_FAILED")));
    if (!timezone.exec(QStringLiteral("SET SESSION innodb_lock_wait_timeout=5")))
        return Result::failure(sqlError(QStringLiteral("无法设置转发仓储有界锁等待"), timezone.lastError(), QStringLiteral("MYSQL_FORWARDING_LOCK_TIMEOUT_FAILED")));
    return Result::success(std::unique_ptr<MySqlForwardingRepository>(new MySqlForwardingRepository(std::move(impl))));
}

DbResult<std::optional<project::ForwardingConfigurationRecord>> MySqlForwardingRepository::find(
    QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<std::optional<project::ForwardingConfigurationRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-forwarding-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(revisionId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("转发配置查询标识无效"), QStringLiteral("FORWARDING_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectConfiguration + QStringLiteral("WHERE r.project_id=? AND d.revision_id=? LIMIT 1"));
    query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取转发配置"), query.lastError(), QStringLiteral("MYSQL_FORWARDING_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readConfiguration(query); if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}
DbResult<std::optional<project::ForwardingConfigurationRecord>> MySqlForwardingRepository::findPublished(QStringView projectId)
{
    using Result = DbResult<std::optional<project::ForwardingConfigurationRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-forwarding-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("已发布转发配置查询标识无效"), QStringLiteral("FORWARDING_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectConfiguration + QStringLiteral("JOIN projects p ON p.project_id=r.project_id AND p.active_revision_id=r.revision_id "
        "WHERE p.project_id=? AND p.project_status='active' AND r.revision_status='published' LIMIT 1"));
    query.addBindValue(projectId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取已发布转发配置"), query.lastError(), QStringLiteral("MYSQL_FORWARDING_PUBLISHED_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readConfiguration(query); if (!record) return Result::failure(record.error());
    return Result::success(record.takeValue());
}
DbResult<std::optional<project::ForwardingOperationRecord>> MySqlForwardingRepository::findOperation(
    QStringView projectId, QStringView operationId)
{
    using Result = DbResult<std::optional<project::ForwardingOperationRecord>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-forwarding-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!id(projectId) || !id(operationId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("转发操作查询标识无效"), QStringLiteral("FORWARDING_OPERATION_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectOperation + QStringLiteral("WHERE project_id=? AND operation_id=? LIMIT 1"));
    query.addBindValue(projectId.toString()); query.addBindValue(operationId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法查证转发操作"), query.lastError(), QStringLiteral("MYSQL_FORWARDING_OPERATION_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto operation = readOperation(query); if (!operation) return Result::failure(operation.error());
    return Result::success(operation.takeValue());
}

DbResult<project::ForwardingSaveResult> MySqlForwardingRepository::saveDraft(
    const project::ForwardingConfigurationRecord &candidate, quint64 expectedConfigurationRowVersion,
    quint64 expectedRevisionRowVersion, QStringView operationId, QStringView actorUserId, std::function<bool()> authorize)
{
    using Result = DbResult<project::ForwardingSaveResult>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-forwarding-repository"));
    if (!thread) return Result::failure(thread.error());
    project::ForwardingConfiguration configuration;
    if (!project::validateForwardingConfigurationRecord(candidate)
        || !project::decodeForwardingConfiguration(candidate.configurationJson, &configuration)
        || !id(operationId) || !id(actorUserId) || !expectedRevisionRowVersion
        || expectedRevisionRowVersion == std::numeric_limits<quint64>::max()
        || expectedConfigurationRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("转发配置或并发版本参数无效"), QStringLiteral("FORWARDING_SAVE_INVALID")));
    auto canonical = candidate;
    canonical.configurationJson = project::encodeForwardingConfiguration(configuration);
    canonical.sha256 = digest(canonical.configurationJson);
    QDeadlineTimer budget(project::forwardingBudgetMillis(configuration));
    const auto requestSha = requestDigest(canonical, expectedConfigurationRowVersion, expectedRevisionRowVersion, operationId, actorUserId);
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始转发配置事务"), m_impl->database.lastError(), QStringLiteral("MYSQL_FORWARDING_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) { m_impl->database.rollback(); return Result::failure(std::move(failure)); };
    // All configuration writers share this lock order. The operation lookup is
    // inside the project lock, so concurrent retries cannot apply twice.
    QSqlQuery project(m_impl->database);
    project.prepare(QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR UPDATE"));
    project.addBindValue(candidate.projectId);
    if (!project.exec()) return fail(sqlError(QStringLiteral("无法锁定转发工程"), project.lastError(), QStringLiteral("MYSQL_FORWARDING_PROJECT_LOCK_FAILED")));
    if (!project.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND")));
    const auto active = project.value(0).toString(); const auto projectStatus = project.value(1).toString();
    project.finish();
    auto prior = findOperation(candidate.projectId, operationId);
    if (!prior) return fail(prior.error());
    if (prior.value()) {
        if (prior.value()->requestSha256 != requestSha || prior.value()->actorUserId != actorUserId)
            return fail(error(DbErrorCode::Conflict, QStringLiteral("操作 ID 已被不同内容或操作者使用"), QStringLiteral("FORWARDING_OPERATION_CONFLICT")));
        if (authorize && !authorize())
            return fail(error(DbErrorCode::PermissionDenied, QStringLiteral("当前转发编辑授权已失效"), QStringLiteral("FORWARDING_AUTHORIZATION_REVOKED")));
        m_impl->database.rollback();
        const auto &receipt = *prior.value();
        return Result::success({receipt.projectId, receipt.revisionId, receipt.operationId,
            receipt.configurationRowVersion, receipt.revisionRowVersion, receipt.contentSha256, true});
    }
    if (projectStatus != u"active" && projectStatus != u"pending_activation")
        return fail(error(DbErrorCode::Conflict, QStringLiteral("工程已停用，不能保存转发草稿"), QStringLiteral("FORWARDING_PROJECT_UNAVAILABLE")));
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral("SELECT project_id,based_on_revision_id,revision_status,row_version FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(candidate.revisionId);
    if (!revision.exec()) return fail(sqlError(QStringLiteral("无法锁定转发草稿"), revision.lastError(), QStringLiteral("MYSQL_FORWARDING_REVISION_LOCK_FAILED")));
    if (!revision.next()) return fail(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"), QStringLiteral("PROJECT_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != candidate.projectId)
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("转发配置修订不属于该工程"), QStringLiteral("FORWARDING_PROJECT_MISMATCH")));
    if (revision.value(1).toString() != active || revision.value(2).toString() != u"draft"
        || revision.value(3).toULongLong() != expectedRevisionRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("修订已变化、不是当前基线草稿或已经发布"), QStringLiteral("FORWARDING_REVISION_CONFLICT")));
    revision.finish();
    QSqlQuery current(m_impl->database);
    current.prepare(QStringLiteral("SELECT row_version,configuration_json FROM project_forwarding_configs WHERE revision_id=? FOR UPDATE"));
    current.addBindValue(candidate.revisionId);
    if (!current.exec()) return fail(sqlError(QStringLiteral("无法锁定转发配置"), current.lastError(), QStringLiteral("MYSQL_FORWARDING_CONFIGURATION_LOCK_FAILED")));
    const bool hasCurrent = current.next();
    const auto actualConfigurationVersion = hasCurrent ? current.value(0).toULongLong() : quint64(0);
    project::ForwardingConfiguration previous;
    if (hasCurrent && (!project::decodeForwardingConfiguration(current.value(1).toByteArray(), &previous)
        || previous.projectId != candidate.projectId))
        return fail(error(DbErrorCode::InvalidData, QStringLiteral("原转发配置损坏，不能覆盖"), QStringLiteral("MYSQL_FORWARDING_CONFIGURATION_INVALID")));
    current.finish();
    if (actualConfigurationVersion != expectedConfigurationRowVersion)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("转发配置已被修改，请重新读取"), QStringLiteral("FORWARDING_CONFIGURATION_CONFLICT")));
    const auto references = validateForwardingConfigurationReferences(m_impl->database,
        candidate.projectId, candidate.revisionId, configuration);
    if (!references) return fail(references.error());
    if (budget.hasExpired())
        return fail(error(DbErrorCode::Timeout, QStringLiteral("转发保存超过任务预算，配置已回滚"), QStringLiteral("FORWARDING_SAVE_TIMEOUT")));
    QSqlQuery write(m_impl->database);
    if (!expectedConfigurationRowVersion)
        write.prepare(QStringLiteral("INSERT INTO project_forwarding_configs (configuration_json,revision_id,row_version) VALUES (?,?,1)"));
    else
        write.prepare(QStringLiteral("UPDATE project_forwarding_configs SET configuration_json=?,row_version=row_version+1 WHERE revision_id=? AND row_version=?"));
    write.addBindValue(canonical.configurationJson); write.addBindValue(candidate.revisionId);
    if (expectedConfigurationRowVersion) write.addBindValue(QVariant::fromValue(expectedConfigurationRowVersion));
    if (!write.exec()) return fail(sqlError(QStringLiteral("无法保存转发配置"), write.lastError(), QStringLiteral("MYSQL_FORWARDING_WRITE_FAILED")));
    if (write.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("转发配置版本已变化"), QStringLiteral("FORWARDING_CONFIGURATION_CONFLICT")));
    write.finish();
    QSqlQuery bump(m_impl->database);
    bump.prepare(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND row_version=? AND revision_status='draft'"));
    bump.addBindValue(candidate.revisionId); bump.addBindValue(QVariant::fromValue(expectedRevisionRowVersion));
    if (!bump.exec()) return fail(sqlError(QStringLiteral("无法更新转发草稿版本"), bump.lastError(), QStringLiteral("MYSQL_FORWARDING_REVISION_BUMP_FAILED")));
    if (bump.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("草稿版本已变化"), QStringLiteral("FORWARDING_REVISION_CONFLICT")));
    bump.finish();
    QSqlQuery audit(m_impl->database);
    audit.prepare(QStringLiteral("INSERT INTO project_forwarding_operations "
        "(project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,"
        "saved_config_row_version,saved_revision_row_version,created_at) VALUES (?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))"));
    audit.addBindValue(candidate.projectId); audit.addBindValue(candidate.revisionId); audit.addBindValue(operationId.toString());
    audit.addBindValue(actorUserId.toString()); audit.addBindValue(requestSha.toHex()); audit.addBindValue(canonical.sha256.toHex());
    audit.addBindValue(QVariant::fromValue(expectedConfigurationRowVersion + 1));
    audit.addBindValue(QVariant::fromValue(expectedRevisionRowVersion + 1));
    if (!audit.exec()) return fail(sqlError(QStringLiteral("无法保存转发操作审计，配置已回滚"), audit.lastError(), QStringLiteral("MYSQL_FORWARDING_AUDIT_WRITE_FAILED")));
    audit.finish();
    // Read the server timestamp before committing, avoiding a second query that
    // could turn an acknowledged commit into an unnecessarily unknown result.
    auto receipt = findOperation(candidate.projectId, operationId);
    if (!receipt) return fail(receipt.error());
    if (!receipt.value()) return fail(error(DbErrorCode::Internal, QStringLiteral("事务中的转发操作回执缺失"), QStringLiteral("MYSQL_FORWARDING_OPERATION_MISSING")));
    if (budget.hasExpired())
        return fail(error(DbErrorCode::Timeout, QStringLiteral("转发保存超过任务预算，配置已回滚"), QStringLiteral("FORWARDING_SAVE_TIMEOUT")));
    if (authorize && !authorize())
        return fail(error(DbErrorCode::PermissionDenied, QStringLiteral("当前转发编辑授权已失效，配置已回滚"), QStringLiteral("FORWARDING_AUTHORIZATION_REVOKED")));
    if (!m_impl->database.commit()) {
        // QMYSQL can report a lost COMMIT acknowledgement as StatementError
        // (notably native 2006/2013/2055). Neither its category nor a subsequent
        // successful ROLLBACK proves that COMMIT did not reach the server.
        // Close this session so a later same-connection read cannot mistake an
        // uncommitted receipt for proof; verification uses a fresh connection.
        m_impl->database.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("转发保存结果未知，请按原 operationId 重新连接查证"),
            QStringLiteral("MYSQL_FORWARDING_COMMIT_FAILED")));
    }
    const auto &stored = *receipt.value();
    return Result::success({stored.projectId, stored.revisionId, stored.operationId,
        stored.configurationRowVersion, stored.revisionRowVersion, stored.contentSha256, false});
}
} // namespace powercommscada::persistence::mysql
