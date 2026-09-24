#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError error(DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}

DbError sqlError(QString message, const QSqlError &source, QString fallback)
{
    bool numeric = false;
    const int code = source.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062)
        return error(DbErrorCode::Conflict, std::move(message), QStringLiteral("QMYSQL:1062"));
    if (numeric && (code == 1044 || code == 1045 || code == 1142))
        return error(DbErrorCode::PermissionDenied, std::move(message),
                     QStringLiteral("QMYSQL:%1").arg(code));
    if (numeric && (code == 1205 || code == 1213))
        return {DbErrorCode::Timeout, std::move(message),
                QStringLiteral("QMYSQL:%1").arg(code), true};
    if (source.type() == QSqlError::ConnectionError)
        return {DbErrorCode::Unavailable, std::move(message),
                source.nativeErrorCode().isEmpty()
                    ? std::move(fallback)
                    : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()), true};
    return error(DbErrorCode::Internal, std::move(message),
                 source.nativeErrorCode().isEmpty()
                     ? std::move(fallback)
                     : QStringLiteral("QMYSQL:%1").arg(source.nativeErrorCode()));
}

bool validId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

} // namespace

class MySqlPublicationTaskRepository::Impl
{
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        QSqlDatabase::removeDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlPublicationTaskRepository::MySqlPublicationTaskRepository(
    std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlPublicationTaskRepository::~MySqlPublicationTaskRepository() = default;

DbResult<std::unique_ptr<MySqlPublicationTaskRepository>>
MySqlPublicationTaskRepository::connect(const MySqlProbeConfig &config,
                                        QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlPublicationTaskRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("MySQL 发布任务仓储连接参数不完整"),
            QStringLiteral("MYSQL_PUBLICATION_TASK_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-publication-task-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 发布任务仓储"),
            impl->database.lastError(), QStringLiteral("MYSQL_PUBLICATION_TASK_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置发布任务仓储 UTC 时区"),
            timezone.lastError(), QStringLiteral("MYSQL_PUBLICATION_TASK_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlPublicationTaskRepository>(
        new MySqlPublicationTaskRepository(std::move(impl))));
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::createPending(
    QStringView publicationId, const project::NodeRuntimeArtifact &artifact,
    QStringView initiatedBy, QStringView expectedActualRevision,
    bool activationRequired)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId) || !validId(initiatedBy)
        || (!expectedActualRevision.isEmpty() && !validId(expectedActualRevision))
        || !project::validateNodeRuntimeArtifact(artifact))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务参数或节点工件无效"),
            QStringLiteral("PUBLICATION_TASK_INPUT_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布任务事务"),
            m_impl->database.lastError(), QStringLiteral("PUBLICATION_TASK_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral(
        "SELECT project_id, revision_status, row_version FROM project_revisions "
        "WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(artifact.revisionId);
    if (!revision.exec())
        return fail(sqlError(QStringLiteral("无法锁定发布来源修订"), revision.lastError(),
            QStringLiteral("PUBLICATION_TASK_REVISION_READ_FAILED")));
    if (!revision.next())
        return fail(error(DbErrorCode::NotFound, QStringLiteral("发布来源修订不存在"),
            QStringLiteral("PUBLICATION_TASK_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != artifact.projectId
        || revision.value(1).toString() != QStringLiteral("draft")
        || revision.value(2).toULongLong() != artifact.sourceRowVersion)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("发布来源草稿已变化"),
            QStringLiteral("PUBLICATION_TASK_SOURCE_CONFLICT")));
    revision.finish();
    QSqlQuery storedArtifact(m_impl->database);
    storedArtifact.prepare(QStringLiteral(
        "SELECT source_row_version, model_sha256, row_version "
        "FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=? FOR UPDATE"));
    storedArtifact.addBindValue(artifact.revisionId);
    storedArtifact.addBindValue(artifact.nodeId);
    if (!storedArtifact.exec())
        return fail(sqlError(QStringLiteral("无法锁定节点工件"), storedArtifact.lastError(),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_READ_FAILED")));
    if (!storedArtifact.next()
        || storedArtifact.value(0).toULongLong() != artifact.sourceRowVersion
        || storedArtifact.value(1).toString().toLatin1() != artifact.modelSha256
        || storedArtifact.value(2).toULongLong() != artifact.rowVersion)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("节点工件已变化或不存在"),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_CONFLICT")));
    storedArtifact.finish();
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral(
        "INSERT INTO project_publication_tasks "
        "(publication_id, project_id, revision_id, node_id, initiated_by, "
        "expected_actual_revision, source_row_version, artifact_row_version, "
        "model_sha256, activation_required, task_status, row_version, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, COALESCE(?, ''), ?, ?, ?, ?, 'pending_authorization', 1, "
        "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    insert.addBindValue(publicationId.toString());
    insert.addBindValue(artifact.projectId);
    insert.addBindValue(artifact.revisionId);
    insert.addBindValue(artifact.nodeId);
    insert.addBindValue(initiatedBy.toString());
    insert.addBindValue(expectedActualRevision.toString());
    insert.addBindValue(QVariant::fromValue(artifact.sourceRowVersion));
    insert.addBindValue(QVariant::fromValue(artifact.rowVersion));
    insert.addBindValue(QString::fromLatin1(artifact.modelSha256));
    insert.addBindValue(activationRequired);
    if (!insert.exec())
        return fail(sqlError(QStringLiteral("无法保存发布任务"), insert.lastError(),
            QStringLiteral("PUBLICATION_TASK_INSERT_FAILED")));
    insert.finish();
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return Result::failure(error(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("发布任务提交结果未知，请按任务 ID 查证")
                    : QStringLiteral("无法提交发布任务事务"),
            QStringLiteral("PUBLICATION_TASK_COMMIT_FAILED")));
    }
    const auto stored = find(publicationId);
    if (!stored) return Result::failure(stored.error());
    if (!stored.value())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("提交后无法确认发布任务"),
            QStringLiteral("PUBLICATION_TASK_RESULT_UNKNOWN")));
    return Result::success(*stored.value());
}

DbResult<std::optional<project::PublicationTask>>
MySqlPublicationTaskRepository::find(QStringView publicationId)
{
    using Result = DbResult<std::optional<project::PublicationTask>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务 ID 无效"), QStringLiteral("PUBLICATION_TASK_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT publication_id, project_id, revision_id, node_id, initiated_by, "
        "expected_actual_revision, source_row_version, artifact_row_version, "
        "model_sha256, activation_required, task_status, row_version, created_at, updated_at "
        "FROM project_publication_tasks WHERE publication_id=?"));
    query.addBindValue(publicationId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取发布任务"),
            query.lastError(), QStringLiteral("PUBLICATION_TASK_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    project::PublicationTask task;
    task.publicationId = query.value(0).toString();
    task.projectId = query.value(1).toString();
    task.revisionId = query.value(2).toString();
    task.nodeId = query.value(3).toString();
    task.initiatedBy = query.value(4).toString();
    task.expectedActualRevision = query.value(5).toString();
    task.sourceRowVersion = query.value(6).toULongLong();
    task.artifactRowVersion = query.value(7).toULongLong();
    task.modelSha256 = query.value(8).toString().toLatin1();
    task.activationRequired = query.value(9).toBool();
    if (!project::parsePublicationTaskStatus(query.value(10).toString(), &task.status))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务状态无效"), QStringLiteral("PUBLICATION_TASK_STATUS_INVALID")));
    task.rowVersion = query.value(11).toULongLong();
    task.createdAtUtc = utcDateTime(query.value(12));
    task.updatedAtUtc = utcDateTime(query.value(13));
    if (!project::validatePublicationTask(task))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务记录无效"), QStringLiteral("PUBLICATION_TASK_RECORD_INVALID")));
    return Result::success(std::move(task));
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadCurrentSource(
    QStringView publicationId, project::PublicationTaskStatus expectedStatus)
{
    using Result = DbResult<project::CurrentPublicationSource>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId)
        || (expectedStatus != project::PublicationTaskStatus::PendingAuthorization
            && expectedStatus != project::PublicationTaskStatus::Preparing
            && expectedStatus != project::PublicationTaskStatus::Prepared
            && expectedStatus != project::PublicationTaskStatus::Activating))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务 ID 无效"),
            QStringLiteral("PUBLICATION_SOURCE_QUERY_INVALID")));
    // A single InnoDB consistent statement binds the task, draft and artifact.
    // The caller must repeat this read immediately before every node send.
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT t.publication_id, t.project_id, t.revision_id, t.node_id, "
        "t.initiated_by, t.expected_actual_revision, t.source_row_version, "
        "t.artifact_row_version, t.model_sha256, t.activation_required, "
        "t.task_status, t.row_version, t.created_at, t.updated_at, "
        "p.project_status, p.row_version, r.project_id, r.revision_status, "
        "r.row_version, a.source_row_version, a.model_json, a.model_sha256, "
        "a.row_version, a.created_at, a.updated_at "
        "FROM project_publication_tasks t "
        "JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id "
        "JOIN project_node_runtime_artifacts a "
        "ON a.revision_id=t.revision_id AND a.node_id=t.node_id "
        "WHERE t.publication_id=?"));
    query.addBindValue(publicationId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取发布任务来源"),
            query.lastError(), QStringLiteral("PUBLICATION_SOURCE_READ_FAILED")));
    if (!query.next())
        return Result::failure(error(DbErrorCode::NotFound,
            QStringLiteral("发布任务或来源不存在"),
            QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    project::CurrentPublicationSource source;
    auto &task = source.task;
    task.publicationId = query.value(0).toString();
    task.projectId = query.value(1).toString();
    task.revisionId = query.value(2).toString();
    task.nodeId = query.value(3).toString();
    task.initiatedBy = query.value(4).toString();
    task.expectedActualRevision = query.value(5).toString();
    task.sourceRowVersion = query.value(6).toULongLong();
    task.artifactRowVersion = query.value(7).toULongLong();
    task.modelSha256 = query.value(8).toString().toLatin1();
    task.activationRequired = query.value(9).toBool();
    if (!project::parsePublicationTaskStatus(query.value(10).toString(),
                                             &task.status))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务状态无效"),
            QStringLiteral("PUBLICATION_SOURCE_STATUS_INVALID")));
    task.rowVersion = query.value(11).toULongLong();
    task.createdAtUtc = utcDateTime(query.value(12));
    task.updatedAtUtc = utcDateTime(query.value(13));
    source.projectRowVersion = query.value(15).toULongLong();
    source.revisionRowVersion = query.value(18).toULongLong();
    auto &artifact = source.artifact;
    artifact.projectId = task.projectId;
    artifact.revisionId = task.revisionId;
    artifact.nodeId = task.nodeId;
    artifact.sourceRowVersion = query.value(19).toULongLong();
    artifact.modelJson = query.value(20).toByteArray();
    artifact.modelSha256 = query.value(21).toString().toLatin1();
    artifact.rowVersion = query.value(22).toULongLong();
    artifact.createdAtUtc = utcDateTime(query.value(23));
    artifact.updatedAtUtc = utcDateTime(query.value(24));
    if (!project::validatePublicationTask(task)
        || !project::validateNodeRuntimeArtifact(artifact)
        || source.projectRowVersion == 0 || source.revisionRowVersion == 0)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务或节点工件记录无效"),
            QStringLiteral("PUBLICATION_SOURCE_RECORD_INVALID")));
    if (task.status != expectedStatus
        || (query.value(14).toString() != QStringLiteral("active")
            && query.value(14).toString() != QStringLiteral("pending_activation"))
        || (!task.activationRequired
            && query.value(14).toString() != QStringLiteral("active"))
        || query.value(16).toString() != task.projectId
        || query.value(17).toString() != QStringLiteral("draft")
        || task.sourceRowVersion != source.revisionRowVersion
        || task.sourceRowVersion != artifact.sourceRowVersion
        || task.artifactRowVersion != artifact.rowVersion
        || task.modelSha256 != artifact.modelSha256)
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("发布任务来源、工程状态或版本已变化"),
            QStringLiteral("PUBLICATION_SOURCE_CONFLICT")));
    return Result::success(std::move(source));
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::expire(
    QStringView publicationId, quint64 expectedTaskRowVersion)
{
    return transition(publicationId,
        project::PublicationTaskStatus::PendingAuthorization,
        project::PublicationTaskStatus::Expired, expectedTaskRowVersion);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::transition(
    QStringView publicationId, project::PublicationTaskStatus expectedStatus,
    project::PublicationTaskStatus nextStatus, quint64 expectedTaskRowVersion)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId) || expectedTaskRowVersion == 0
        || expectedTaskRowVersion == std::numeric_limits<quint64>::max()
        || !project::canTransitionPublicationTask(expectedStatus, nextStatus))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务状态转换参数无效"),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_INPUT_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布任务状态事务"),
            m_impl->database.lastError(),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE project_publication_tasks SET task_status=?, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE publication_id=? AND task_status=? AND row_version=?"));
    update.addBindValue(project::publicationTaskStatusName(nextStatus));
    update.addBindValue(publicationId.toString());
    update.addBindValue(project::publicationTaskStatusName(expectedStatus));
    update.addBindValue(QVariant::fromValue(expectedTaskRowVersion));
    if (!update.exec())
        return fail(sqlError(QStringLiteral("无法转换发布任务状态"),
            update.lastError(), QStringLiteral("PUBLICATION_TASK_TRANSITION_FAILED")));
    if (update.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("发布任务状态或行版本已变化"),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_CONFLICT")));
    update.finish();
    const auto stored = find(publicationId);
    if (!stored) return fail(stored.error());
    if (!stored.value())
        return fail(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("更新后无法确认发布任务"),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_RESULT_UNKNOWN")));
    if (!m_impl->database.commit())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("无法确认发布任务状态提交结果"),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_COMMIT_UNKNOWN")));
    return Result::success(*stored.value());
}

} // namespace powercommscada::persistence::mysql
