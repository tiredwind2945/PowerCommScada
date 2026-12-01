#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QSqlDatabase>
#include <QCryptographicHash>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <QScopeGuard>
#include <limits>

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

DbResult<void> MySqlProjectRepository::rebuild(const project::ProjectRebuildRequest &request,
                                               const project::ProjectRebuildActor &actor,
                                               const QString &localNodeId)
{
    using Result = DbResult<void>;
    using Rebuild = project::ProjectRebuildRequest;
    const auto failure = [](DbErrorCode code, const QString &diagnostic) {
        return Result::failure({code, QStringLiteral("工程重建未完成"), diagnostic, false});
    };
    const auto thread = m_impl->verifyThread();
    if (!thread) return thread;
    if (!Rebuild::parse(request.toJson()) || !Rebuild::isIdentifier(localNodeId)
        || !Rebuild::isIdentifier(actor.userId) || !Rebuild::isIdentifier(actor.sessionId)
        || !actor.authzVersion || request.projectRowVersion == std::numeric_limits<quint64>::max())
        return failure(DbErrorCode::InvalidData, "REBUILD_REQUEST_INVALID");

    auto &db = m_impl->database;
    if (!db.transaction()) return failure(DbErrorCode::Unavailable, "REBUILD_TRANSACTION_FAILED");
    const auto rollback = qScopeGuard([&]{db.rollback();});
    QSqlQuery query(db);
    const auto execute = [&query](const QString &sql, const QVariantList &values = {}) {
        query.finish();
        if (!query.prepare(sql)) return false;
        for (const auto &value : values) query.addBindValue(value);
        return query.exec();
    };
    const auto sqlFailure = [&query] {
        return Result::failure(sqlError(QStringLiteral("无法清理工程配置"), query.lastError(), "REBUILD_STORAGE_FAILED"));
    };
    const auto &id = request.projectId;
    const auto auditId = QStringLiteral("project-rebuild-")
        + QString::fromLatin1(QCryptographicHash::hash(id.toUtf8() + '/' + request.operationId.toUtf8(),
                                                     QCryptographicHash::Sha256).toHex().left(48));
    if (!execute("SELECT project_id,project_status,active_revision_id,row_version FROM projects ORDER BY project_id LIMIT 2 FOR UPDATE"))
        return sqlFailure();
    if (!query.next() || query.value(0).toString() != id)
        return failure(DbErrorCode::Conflict, "REBUILD_SINGLE_PROJECT_REQUIRED");
    const auto status = query.value(1).toString();
    const auto activeRevision = query.value(2).toString();
    const auto rowVersion = query.value(3).toULongLong();
    if (query.next()) return failure(DbErrorCode::Conflict, "REBUILD_SINGLE_PROJECT_REQUIRED");
    if (status == u"pending_activation" && activeRevision.isEmpty() && rowVersion == request.projectRowVersion + 1) {
        if (!execute("SELECT 1 FROM iam_administration_audit WHERE audit_id=? AND project_id=? "
                     "AND request_id=? AND actor_id=? AND action='project.rebuild' LIMIT 1",
                     {auditId, id, request.operationId, actor.userId}))
            return sqlFailure();
        if (query.next()) return Result::success();
    }
    if ((status != u"active" && status != u"pending_activation") || activeRevision != request.activeRevisionId
        || rowVersion != request.projectRowVersion)
        return failure(DbErrorCode::Conflict, "REBUILD_PROJECT_CHANGED");

    if (!execute("SELECT u.authz_version FROM iam_users u JOIN iam_sessions s ON s.user_id=u.user_id "
                 "JOIN iam_project_users m ON m.user_id=u.user_id AND m.project_id=? "
                 "WHERE u.user_id=? AND s.session_id=? AND u.enabled=1 AND u.password_change_required=0 "
                 "AND s.authz_version_at_issue=u.authz_version AND s.revoked_at IS NULL "
                 "AND s.idle_expires_at>UTC_TIMESTAMP(6) AND s.absolute_expires_at>UTC_TIMESTAMP(6) FOR UPDATE",
                 {id, actor.userId, actor.sessionId}))
        return sqlFailure();
    if (!query.next() || query.value(0).toULongLong() != actor.authzVersion)
        return failure(DbErrorCode::PermissionDenied, "REBUILD_AUTHORIZATION_CHANGED");
    if (!execute("SELECT b.binding_id FROM iam_subject_role_scope_bindings b "
                 "JOIN iam_roles r ON r.role_id=b.role_id AND r.enabled=1 "
                 "JOIN iam_role_permissions p ON p.role_id=b.role_id AND p.permission_key='deployment.manage' "
                 "WHERE b.project_id=? AND b.subject_type='human_user' AND b.subject_id=? AND b.enabled=1 "
                 "AND b.scope_type='project' AND b.scope_id=? "
                 "AND (b.valid_from IS NULL OR b.valid_from<=UTC_TIMESTAMP(6)) "
                 "AND (b.valid_until IS NULL OR b.valid_until>UTC_TIMESTAMP(6)) LIMIT 1 FOR UPDATE",
                 {id, actor.userId, id}))
        return sqlFailure();
    if (!query.next()) return failure(DbErrorCode::PermissionDenied, "REBUILD_AUTHORIZATION_CHANGED");

    const auto requireNone = [&execute, &query, &sqlFailure, &failure](
            const QString &sql, const QVariantList &values, const QString &code) {
        if (!execute(sql, values)) return sqlFailure();
        return query.next() ? failure(DbErrorCode::Conflict, code) : Result::success();
    };
    auto check = requireNone("SELECT 1 FROM forward_node_project_grants WHERE project_id=? AND node_id<>? AND enabled=1 "
                             "UNION ALL SELECT 1 FROM project_publication_tasks WHERE project_id=? AND node_id<>? "
                             "AND task_status NOT IN ('pending_authorization','rejected','expired') LIMIT 1",
                             {id,localNodeId,id,localNodeId}, "REBUILD_EXTERNAL_NODE");
    if (!check) return check;
    check = requireNone("SELECT 1 FROM control_commands WHERE project_id=? AND archived=0 AND command_status "
                        "IN ('awaiting_approval','ready','dispatching','sent','result_unknown') "
                        "UNION ALL SELECT 1 FROM project_publication_tasks WHERE project_id=? AND task_status "
                        "IN ('preparing','prepared','activating','node_applied_pending_commit','actual_unknown') "
                        "UNION ALL SELECT 1 FROM project_publication_batches WHERE project_id=? AND batch_status "
                        "IN ('applying','blocked','committed_waiting_ready') "
                        "UNION ALL SELECT 1 FROM project_scope_security_heads WHERE project_id=? "
                        "AND pending_publication_id IS NOT NULL LIMIT 1",
                        {id,id,id,id}, "REBUILD_OPERATION_UNRESOLVED");
    if (!check) return check;

    // Delete mutable settings and publication artifacts before their parent
    // revisions. Published revision IDs and their immutable security graphs
    // remain available to authorize historical evidence.
    const QStringList projectRows{
        "project_publication_batch_operations", "project_scope_plans",
        "project_engineering_inspections", "project_engineering_staged_rows",
        "project_engineering_staging_tasks", "history_automatic_cleanup",
        "alarm_runtime_states", "realtime_point_checkpoints", "realtime_partition_checkpoints",
    };
    for (const auto &table : projectRows)
        if (!execute("DELETE FROM " + table + " WHERE project_id=?", {id})) return sqlFailure();

    if (!execute("DELETE n FROM project_publication_batch_nodes n "
                 "JOIN project_publication_batches b ON b.batch_id=n.batch_id WHERE b.project_id=?", {id})
        || !execute("DELETE FROM project_publication_batches WHERE project_id=?", {id})
        || !execute("DELETE b FROM project_publication_bundle_bindings b "
                    "JOIN project_publication_tasks t ON t.publication_id=b.publication_id WHERE t.project_id=?", {id})
        || !execute("DELETE FROM project_publication_tasks WHERE project_id=?", {id}))
        return sqlFailure();

    const QStringList revisionRows{
        "project_runtime_bundle_blocks", "project_runtime_bundles", "project_node_runtime_artifacts",
        "project_engineering_setups", "project_engineering_point_baselines",
        "project_channels", "logical_points", "project_point_assignments", "project_point_assignment_sets",
        "project_control_items", "project_control_targets", "project_screen_scenes",
        "project_equipment_directories", "project_forwarding_configs", "project_calculation_configs",
    };
    for (const auto &table : revisionRows)
        if (!execute("DELETE item FROM " + table + " item JOIN project_revisions rev "
                     "ON rev.revision_id=item.revision_id WHERE rev.project_id=?", {id})) return sqlFailure();

    // Historical alarms validate against their original rule and graph. Keep
    // only definitions that still serve as evidence for a retained record.
    if (!execute("DELETE a FROM project_alarm_rules a JOIN project_revisions r ON r.revision_id=a.revision_id "
                 "WHERE r.project_id=? AND NOT EXISTS(SELECT 1 FROM alarm_transitions t "
                 "WHERE t.config_revision=a.revision_id AND t.rule_id=a.rule_id) "
                 "AND NOT EXISTS(SELECT 1 FROM alarm_recovery_checkpoints c "
                 "WHERE c.config_revision=a.revision_id AND c.rule_id=a.rule_id)", {id}))
        return sqlFailure();
    const QStringList draftReceipts{
        "project_engineering_operations", "project_equipment_operations", "project_forwarding_operations",
        "project_control_operations", "project_screen_operations", "project_calculation_operations",
        "project_scope_operations",
    };
    for (const auto &table : draftReceipts)
        if (!execute("DELETE item FROM " + table + " item JOIN project_revisions rev "
                     "ON rev.revision_id=item.revision_id WHERE rev.project_id=? AND rev.revision_status='draft'", {id}))
            return sqlFailure();

    if (!execute("DELETE FROM project_revisions WHERE project_id=? AND revision_status='draft'", {id})
        || !execute("UPDATE projects SET name=?,project_status='pending_activation',active_revision_id=NULL,"
                    "row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE project_id=?",
                    {QStringLiteral("默认工程"), id})
        || query.numRowsAffected() != 1)
        return sqlFailure();

    identity::audit::AuditEvent event;
    event.projectId = id;
    event.actorId = actor.userId;
    event.action = "project.rebuild";
    event.subjectType = "project";
    event.subjectId = id;
    event.outcome = "success";
    event.moduleId = "project";
    event.occurredAtUtc = QDateTime::currentDateTimeUtc();
    event.context.requestId = request.operationId;
    event.context.sessionId = actor.sessionId;
    event.context.authzVersion = actor.authzVersion;
    event.context.configRevision = request.activeRevisionId;
    identity::audit::PreparedAuditEvent auditRecord;
    if (!identity::audit::AuditWriter::prepare(event, &auditRecord, nullptr, auditId))
        return failure(DbErrorCode::InvalidData, "REBUILD_AUDIT_INVALID");
    const auto audit = appendPreparedAuditWithinTransaction(db, auditRecord);
    if (!audit) return Result::failure(audit.error());
    if (!db.commit()) return failure(DbErrorCode::CommitResultUnknown, "REBUILD_COMMIT_UNKNOWN");
    return Result::success();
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
