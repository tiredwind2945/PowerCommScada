#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "../infrastructure/ForwardingPersistencePrivate.h"
#include "../infrastructure/ForwardingArtifactPrivate.h"
#include "../infrastructure/PublicationNodeOwnershipPrivate.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include "../infrastructure/RuntimeBundlePrivate.h"
#include <QCryptographicHash>
#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "../infrastructure/AutomaticHistoryPublicationPrivate.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/project/PublicationBatch.h"

#include "powercommscada/persistence/ThreadBoundResource.h"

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
DbResult<void> appendPublicationAudit(QSqlDatabase &database,const project::PublicationTask &task,
    QStringView action,QStringView fromState={},identity::audit::AuditContext context={})
{
    identity::audit::AuditEvent event;event.projectId=task.projectId;event.actorId=task.initiatedBy;
    event.action=action.toString();event.subjectType=QStringLiteral("publication_task");event.subjectId=task.publicationId;
    event.outcome=QStringLiteral("success");event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.moduleId=QStringLiteral("project");
    event.context=std::move(context);event.context.taskId=task.publicationId;event.context.configRevision=task.revisionId;
    if(event.context.sourceId.isEmpty())event.context.sourceId=QStringLiteral("publication.repository");
    if(event.context.reasonCode.isEmpty())event.context.reasonCode=QStringLiteral("SYSTEM_TASK_TRANSITION");
    event.details={{"taskState",project::publicationTaskStatusName(task.status)},{"nodeId",task.nodeId},{"rowVersion",QString::number(task.rowVersion)}};
    if(!fromState.isEmpty())event.details.insert(QStringLiteral("fromState"),fromState.toString());
    auto saved=appendAuditWithinTransaction(database,event);
    return saved?DbResult<void>::success():DbResult<void>::failure(saved.error());
}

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

// The caller must hold the project row lock, shared by creation and every
// transition. Pending tasks are inert; any task already sent to a node must be
// settled before another independent publication can be started.
DbResult<void> ensureNoUnsettledPublication(QSqlDatabase &database,
    QStringView projectId, QStringView exceptPublication = {})
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "SELECT t.publication_id, t.task_status FROM project_publication_tasks t "
        "LEFT JOIN project_publication_batch_nodes other_batch "
        "ON other_batch.publication_id=t.publication_id "
        "LEFT JOIN project_publication_batch_nodes own_batch "
        "ON own_batch.publication_id=? "
        "WHERE t.project_id=? AND t.publication_id<>? "
        "AND t.task_status IN ('preparing','prepared','activating',"
        "'node_applied_pending_commit','actual_unknown') "
        "AND (other_batch.batch_id IS NULL OR own_batch.batch_id IS NULL "
        "OR other_batch.batch_id<>own_batch.batch_id) "
        "ORDER BY t.created_at, t.publication_id LIMIT 1 FOR UPDATE"));
    const QString excluded = exceptPublication.isEmpty() ? QStringLiteral("") : exceptPublication.toString();
    query.addBindValue(excluded);
    query.addBindValue(projectId.toString());
    query.addBindValue(excluded);
    if (!query.exec())
        return DbResult<void>::failure(sqlError(QStringLiteral("无法核对未完成发布任务"),
            query.lastError(), QStringLiteral("PUBLICATION_UNSETTLED_READ_FAILED")));
    if (query.next()) {
        if (!validId(query.value(0).toString()))
            return DbResult<void>::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("未完成发布任务记录无效"),
                QStringLiteral("PUBLICATION_UNSETTLED_INVALID")));
        return DbResult<void>::failure(error(DbErrorCode::Conflict,
            QStringLiteral("工程已有未完成发布任务 %1（%2），请先查询并核查原任务。")
                .arg(query.value(0).toString(), query.value(1).toString()),
            QStringLiteral("PUBLICATION_UNSETTLED_TASK/") + query.value(0).toString()));
    }
    return DbResult<void>::success();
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
        removeMySqlDatabase(connectionName);
    }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
    struct PublicationAuthorization {
        equipment::ScopeAuthorization actor;
        QByteArray pumpObservationModelDigest;
    };
    QHash<QString,PublicationAuthorization> authorizations;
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
    impl->database = registerMySqlDatabase(name);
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

void MySqlPublicationTaskRepository::rememberPumpObservationCapability(QStringView publicationId, QByteArrayView modelDigest)
{
    auto authorization = m_impl->authorizations.find(publicationId.toString());
    if (authorization != m_impl->authorizations.end())
        authorization->pumpObservationModelDigest = modelDigest.toByteArray();
}

void MySqlPublicationTaskRepository::rememberScopeAuthorization(QStringView publicationId,const identity::CurrentSessionResult &session)
{
    if (!session.succeeded()) return;
    equipment::ScopeAuthorization actor;
    actor.actorUserId=session.success->user.userId;
    actor.sessionId=session.success->session.sessionId;
    actor.authzVersion=session.success->user.authzVersion;
    actor.publicationAllowed=true; // SQL rechecks current same-binding authority.
    m_impl->authorizations.insert(publicationId.toString(),{std::move(actor),{}});
}

DbResult<project::PublicationRecoverySummary>
MySqlPublicationTaskRepository::reconcileInterrupted()
{
    using Result = DbResult<project::PublicationRecoverySummary>;
    const auto thread=m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if(!thread)return Result::failure(thread.error());
    if(!m_impl->database.transaction())return Result::failure(sqlError(QStringLiteral("无法开始发布恢复事务"),m_impl->database.lastError(),QStringLiteral("PUBLICATION_RECOVERY_BEGIN_FAILED")));
    const auto fail=[this](DbError failure)->Result{m_impl->database.rollback();return Result::failure(std::move(failure));};
    QSqlQuery rows(m_impl->database);
    if(!rows.exec(QStringLiteral("SELECT publication_id,project_id,revision_id,node_id,initiated_by,task_status,row_version FROM project_publication_tasks WHERE task_status IN ('preparing','prepared','activating','node_applied_pending_commit') ORDER BY publication_id LIMIT 10001 FOR UPDATE")))
        return fail(sqlError(QStringLiteral("无法锁定中断任务"),rows.lastError(),QStringLiteral("PUBLICATION_RECOVERY_READ_FAILED")));
    QVector<project::PublicationTask> tasks;
    while(rows.next()) {
        project::PublicationTask task;task.publicationId=rows.value(0).toString();task.projectId=rows.value(1).toString();task.revisionId=rows.value(2).toString();task.nodeId=rows.value(3).toString();task.initiatedBy=rows.value(4).toString();task.rowVersion=rows.value(6).toULongLong();
        if(!project::parsePublicationTaskStatus(rows.value(5).toString(),&task.status)||!task.rowVersion||task.rowVersion==std::numeric_limits<quint64>::max())
            return fail(error(DbErrorCode::InvalidData,QStringLiteral("中断任务版本无效"),QStringLiteral("PUBLICATION_RECOVERY_RECORD_INVALID")));
        tasks.push_back(task);
    }
    rows.finish();
    if(tasks.size()>10000)return fail(error(DbErrorCode::Unavailable,QStringLiteral("中断任务超过单次恢复容量，需受控维护"),QStringLiteral("PUBLICATION_RECOVERY_CAPACITY_EXCEEDED")));
    project::PublicationRecoverySummary summary;
    for(auto &task:tasks) {
        const auto previous=project::publicationTaskStatusName(task.status);
        const bool beforeActivation=task.status==project::PublicationTaskStatus::Preparing||task.status==project::PublicationTaskStatus::Prepared;
        task.status=beforeActivation?project::PublicationTaskStatus::Failed:project::PublicationTaskStatus::ActualUnknown;
        QSqlQuery update(m_impl->database);update.prepare(QStringLiteral("UPDATE project_publication_tasks SET task_status=?,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE publication_id=? AND task_status=? AND row_version=?"));
        update.addBindValue(project::publicationTaskStatusName(task.status));update.addBindValue(task.publicationId);update.addBindValue(previous);update.addBindValue(QVariant::fromValue(task.rowVersion));
        if(!update.exec())return fail(sqlError(QStringLiteral("无法恢复中断任务"),update.lastError(),QStringLiteral("PUBLICATION_RECOVERY_UPDATE_FAILED")));
        if(update.numRowsAffected()!=1)return fail(error(DbErrorCode::Conflict,QStringLiteral("中断任务已变化"),QStringLiteral("PUBLICATION_RECOVERY_CONFLICT")));
        ++task.rowVersion;
        identity::audit::AuditContext context;context.reasonCode=QStringLiteral("INTERRUPTED_TASK_RECOVERY");
        const auto saved=appendPublicationAudit(m_impl->database,task,u"project.publication.recovery",previous,context);
        if(!saved)return fail(saved.error());
        if(beforeActivation)++summary.failedBeforeActivation;else ++summary.actualUnknownAfterActivation;
    }
    if(!m_impl->database.commit())return Result::failure(error(DbErrorCode::CommitResultUnknown,QStringLiteral("发布恢复提交结果未知"),QStringLiteral("PUBLICATION_RECOVERY_COMMIT_UNKNOWN")));
    return Result::success(summary);
}

DbResult<QHash<QString,QString>> MySqlPublicationTaskRepository::activeRevisions(const QSet<QString> &ids){return readActiveRevisions(ids,false);}
DbResult<QHash<QString,QString>> MySqlPublicationTaskRepository::activeRevisionsForPartitionRuntime(const QSet<QString> &ids){return readActiveRevisions(ids,true);}
DbResult<QVector<project::PublicationTask>> MySqlPublicationTaskRepository::committedPartitionTasks(const QSet<QString> &ids){
    using R=DbResult<QVector<project::PublicationTask>>;QVector<project::PublicationTask> tasks;
    const auto thread=m_impl->owner.verifyAccess(u"mysql-publication-task-repository");if(!thread)return R::failure(thread.error());
    if(ids.size()>256)return R::failure(error(DbErrorCode::CapacityExceeded,{},"PARTITION_STARTUP_CAPACITY"));
    for(const auto &id:ids){QSqlQuery q(m_impl->database);
        q.prepare("SELECT b.node_id,t.publication_id FROM projects p JOIN project_runtime_bundles b ON b.revision_id=p.active_revision_id LEFT JOIN project_publication_tasks t ON t.project_id=p.project_id AND t.revision_id=b.revision_id AND t.node_id=b.node_id AND t.artifact_format='bundle_v1' AND t.task_status='completed' AND t.model_sha256=b.manifest_sha256 WHERE p.project_id=? AND p.project_status='active' ORDER BY b.node_id,t.publication_id LIMIT 17");q.addBindValue(id);
        if(!q.exec())return R::failure(sqlError({},q.lastError(),"PARTITION_STARTUP_READ"));
        QStringList publications;QSet<QString> nodes;
        while(q.next()){if(q.value(1).isNull()||nodes.contains(q.value(0).toString())||tasks.size()+publications.size()>=16)return R::failure(error(DbErrorCode::InvalidData,{},"PARTITION_STARTUP_TASK_INVALID"));nodes.insert(q.value(0).toString());publications.append(q.value(1).toString());}
        if(q.lastError().isValid())return R::failure(sqlError({},q.lastError(),"PARTITION_STARTUP_READ"));q.finish();
        for(const auto &publication:publications){const auto found=find(publication);if(!found)return R::failure(found.error());if(!found.value())return R::failure(error(DbErrorCode::Conflict,{},"PARTITION_STARTUP_TASK_CHANGED"));tasks.append(*found.value());}
    }
    return R::success(std::move(tasks));
}

DbResult<QHash<QString, QString>>
MySqlPublicationTaskRepository::readActiveRevisions(
    const QSet<QString> &projectIds,bool partitionRuntime)
{
    using Result = DbResult<QHash<QString, QString>>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (projectIds.size() > 16 * 1024)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("登记工程数量超限"),
            QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_LIMIT")));
    for (const QString &id : projectIds)
        if (!validId(id))
            return Result::failure(error(DbErrorCode::InvalidData,
                QStringLiteral("登记工程 ID 无效"),
                QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_INPUT_INVALID")));
    if (projectIds.isEmpty()) return Result::success({});
    QSqlQuery isolation(m_impl->database);
    if (!isolation.exec(QStringLiteral(
            "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")))
        return Result::failure(sqlError(
            QStringLiteral("无法设置工程版本读取隔离级别"),
            isolation.lastError(),
            QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_ISOLATION_FAILED")));
    isolation.finish();
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(
            QStringLiteral("无法开始工程版本读取事务"),
            m_impl->database.lastError(),
            QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    QStringList ids = projectIds.values();
    std::sort(ids.begin(), ids.end());
    QHash<QString, QString> revisions;
    constexpr qsizetype batchSize = 256;
    for (qsizetype offset = 0; offset < ids.size(); offset += batchSize) {
        const qsizetype count = std::min(batchSize, ids.size() - offset);
        QStringList placeholders;
        placeholders.reserve(count);
        for (qsizetype index = 0; index < count; ++index)
            placeholders.append(QStringLiteral("?"));
        QSqlQuery query(m_impl->database);
        query.prepare(QStringLiteral(
            "SELECT p.project_id, p.project_status, p.active_revision_id, "
            "r.project_id, r.revision_status, "
            "EXISTS(SELECT 1 FROM project_runtime_bundles b WHERE b.revision_id=p.active_revision_id) "
            "FROM projects p LEFT JOIN project_revisions r "
            "ON r.revision_id=p.active_revision_id "
            "WHERE p.project_id IN (%1)")
            .arg(placeholders.join(u',')));
        for (qsizetype index = 0; index < count; ++index)
            query.addBindValue(ids.at(offset + index));
        if (!query.exec())
            return fail(sqlError(QStringLiteral("无法读取工程生效版本"),
                query.lastError(),
                QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_READ_FAILED")));
        while (query.next()) {
            const QString projectId = query.value(0).toString();
            const QString status = query.value(1).toString();
            const QString revisionId = query.value(2).toString();
            const QString revisionProjectId = query.value(3).toString();
            const QString revisionStatus = query.value(4).toString();
            if (!projectIds.contains(projectId)
                || (status != QStringLiteral("active")
                    && status != QStringLiteral("pending_activation")
                    && status != QStringLiteral("disabled"))
                || (!revisionId.isEmpty() && !validId(revisionId))
                || (status == QStringLiteral("active")
                    && (revisionId.isEmpty()
                        || revisionProjectId != projectId
                        || revisionStatus != QStringLiteral("published"))))
                return fail(error(DbErrorCode::InvalidData,
                    QStringLiteral("工程生效版本记录无效"),
                    QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_RECORD_INVALID")));
            // The production startup path can currently install only a legacy
            // node snapshot. Refuse to reopen a published bundle as if it were
            // legacy until committed-plan assembly and readiness are wired.
            if (!partitionRuntime && status == QStringLiteral("active") && query.value(5).toBool())
                return fail(error(DbErrorCode::Unavailable,
                    QStringLiteral("已发布分块工程的运行装配尚未开放"),
                    QStringLiteral("PUBLICATION_ACTIVE_BUNDLE_NOT_READY")));
            if (status == QStringLiteral("active") && !revisionId.isEmpty())
                revisions.insert(projectId, revisionId);
        }
        query.finish();
    }
    if (!m_impl->database.commit())
        return Result::failure(sqlError(
            QStringLiteral("无法完成工程版本读取事务"),
            m_impl->database.lastError(),
            QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_COMMIT_FAILED")));
    return Result::success(std::move(revisions));
}

DbResult<project::PublicationSourceSummary>
MySqlPublicationTaskRepository::publicationSource(
    QStringView projectId, QStringView revisionId, QStringView nodeId)
{
    using Result = DbResult<project::PublicationSourceSummary>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(projectId) || !validId(revisionId) || !validId(nodeId))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布来源标识无效"),
            QStringLiteral("PUBLICATION_SOURCE_INPUT_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT p.project_status, COALESCE(p.active_revision_id, ''), "
        "r.revision_status, r.row_version, a.source_row_version, "
        "a.row_version, active.project_id, active.revision_status, r.based_on_revision_id "
        "FROM (SELECT revision_id,node_id,source_row_version,row_version FROM project_node_runtime_artifacts "
        "UNION ALL SELECT revision_id,node_id,source_row_version,row_version FROM project_runtime_bundles) a "
        "JOIN project_revisions r ON r.revision_id=a.revision_id "
        "JOIN projects p ON p.project_id=r.project_id "
        "LEFT JOIN project_revisions active ON active.revision_id=p.active_revision_id "
        "WHERE p.project_id=? AND r.revision_id=? AND a.node_id=?"));
    query.addBindValue(projectId.toString());
    query.addBindValue(revisionId.toString());
    query.addBindValue(nodeId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取发布来源"),
            query.lastError(), QStringLiteral("PUBLICATION_SOURCE_READ_FAILED")));
    if (!query.next())
        return Result::failure(error(DbErrorCode::NotFound,
            QStringLiteral("发布来源不存在"),
            QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    const QString activeRevision = query.value(1).toString();
    const quint64 revisionVersion = query.value(3).toULongLong();
    const quint64 artifactSourceVersion = query.value(4).toULongLong();
    const quint64 artifactVersion = query.value(5).toULongLong();
    const QString projectStatus = query.value(0).toString();
    const bool activationRequired = projectStatus == QStringLiteral("pending_activation");
    const bool valid = !((projectStatus != QStringLiteral("active") && !activationRequired)
        || (activationRequired ? !activeRevision.isEmpty() : activeRevision.isEmpty())
        || query.value(2).toString() != QStringLiteral("draft")
        || revisionVersion == 0 || artifactVersion == 0
        || revisionVersion != artifactSourceVersion
        || (!activationRequired && (query.value(6).toString() != projectId
            || query.value(7).toString() != QStringLiteral("published")
            || query.value(8).toString() != activeRevision)));
    if (!valid || query.next())
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("发布来源或工程基线已变化"),
            QStringLiteral("PUBLICATION_SOURCE_CONFLICT")));
    return Result::success({projectId.toString(), revisionId.toString(),
        nodeId.toString(), revisionVersion, artifactVersion, activeRevision,
        activationRequired});
}

DbResult<project::PublicationTask>
MySqlPublicationTaskRepository::createPendingFromStored(
    const project::PublicationTaskCreationRequest &request,
    QStringView initiatedBy)
{
    return createPendingFromStoredImpl(request,initiatedBy,true);
}

DbResult<project::PublicationTask>
MySqlPublicationTaskRepository::createPendingFromStoredForDispatch(
    const project::PublicationTaskCreationRequest &request, QStringView initiatedBy)
{
    const auto &context = request.auditContext;
    if (context.sessionId.isEmpty() || !context.authzVersion)
        return createPendingFromStoredImpl(request,initiatedBy,false);
    equipment::ScopeAuthorization actor;
    actor.actorUserId = initiatedBy.toString();
    actor.sessionId = context.sessionId;
    actor.authzVersion = context.authzVersion;
    actor.publicationAllowed = true;
    return createPendingFromStoredImpl(request,initiatedBy,false,nullptr,&actor);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::createPendingAuthorizedBounded(
    const project::PublicationTaskCreationRequest &request,
    const identity::CurrentSessionResult &session,
    const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
{
    // Reuse the aggregate publication's same-binding/fresh-session predicate;
    // the SQL check below is authoritative after potentially slow validation.
    if (!project::publicationBatchAuthorized(session, request.projectId, request.activationRequired))
        return DbResult<project::PublicationTask>::failure(error(DbErrorCode::PermissionDenied,
            QStringLiteral("当前会话无权创建发布任务"), QStringLiteral("PUBLICATION_CREATE_PERMISSION_DENIED")));
    equipment::ScopeAuthorization actor;
    actor.actorUserId = session.success->user.userId;
    actor.sessionId = session.success->session.sessionId;
    actor.authzVersion = session.success->user.authzVersion;
    actor.publicationAllowed = true;
    auto audited = request;
    audited.auditContext.sessionId = actor.sessionId;
    audited.auditContext.authzVersion = actor.authzVersion;
    return createPendingFromStoredImpl(audited, actor.actorUserId, true, &budget, &actor);
}

DbResult<project::PublicationTask>
MySqlPublicationTaskRepository::createPendingFromStoredImpl(
    const project::PublicationTaskCreationRequest &request,
    QStringView initiatedBy, bool allowBundle,
    const PowerComm::ForwardWire::RuntimeBundleBudget *budget,
    const equipment::ScopeAuthorization *actor)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(request.publicationId) || !validId(request.projectId)
        || !validId(request.revisionId) || !validId(request.nodeId)
        || !validId(initiatedBy)
        || (!request.expectedActualRevision.isEmpty()
            && !validId(request.expectedActualRevision))
        || request.sourceRowVersion == 0 || request.artifactRowVersion == 0)
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务创建参数无效"),
            QStringLiteral("PUBLICATION_TASK_CREATE_INPUT_INVALID")));
    QSqlQuery bundleExists(m_impl->database);
    bundleExists.prepare(QStringLiteral("SELECT (SELECT COUNT(*) FROM project_runtime_bundles WHERE revision_id=? AND node_id=?), (SELECT COUNT(*) FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=?)"));
    bundleExists.addBindValue(request.revisionId);bundleExists.addBindValue(request.nodeId);bundleExists.addBindValue(request.revisionId);bundleExists.addBindValue(request.nodeId);
    if(!bundleExists.exec()||!bundleExists.next())return Result::failure(sqlError(QStringLiteral("无法核对工件格式"),bundleExists.lastError(),QStringLiteral("PUBLICATION_FORMAT_READ")));
    const bool hasBundle=bundleExists.value(0).toLongLong()!=0,hasLegacy=bundleExists.value(1).toLongLong()!=0;bundleExists.finish();
    if(hasBundle&&hasLegacy)return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("发布工件格式冲突"),QStringLiteral("PUBLICATION_FORMAT_CONFLICT")));
    if(hasBundle){
        // The old entry has no budget or commit-time authorization boundary.
        if(!allowBundle)return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("分块实时发布尚未开放"),QStringLiteral("PUBLICATION_BUNDLE_NOT_READY")));
        auto lease = budget ? budget->tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes)
                            : std::shared_ptr<const PowerComm::ForwardWire::RuntimeBundleLease>{};
        if (budget && !lease)
            return Result::failure(error(DbErrorCode::CapacityExceeded,
                QStringLiteral("分块发布工作内存预算不足"), QStringLiteral("PUBLICATION_BUNDLE_BUDGET_EXHAUSTED")));
        QSqlQuery isolation(m_impl->database);
        if(!isolation.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))||!m_impl->database.transaction())
            return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("无法开始工件快照"),QStringLiteral("PUBLICATION_BUNDLE_BEGIN")));
        const auto bundle=readRuntimeBundle(m_impl->database,request.revisionId,request.nodeId);
        if(!bundle){m_impl->database.rollback();return Result::failure(bundle.error());}
        if(!bundle.value()){m_impl->database.rollback();return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("分块工件已变化"),QStringLiteral("PUBLICATION_BUNDLE_CONFLICT")));}
        if(!m_impl->database.commit())return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("无法完成工件快照"),QStringLiteral("PUBLICATION_BUNDLE_END")));
        const auto &b=*bundle.value();const auto &manifest=b.bundle.manifest;
        if(manifest.projectId!=request.projectId||manifest.sourceRowVersion!=request.sourceRowVersion||b.rowVersion!=request.artifactRowVersion)
            return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("发布节点工件或草稿版本已变化"),QStringLiteral("PUBLICATION_TASK_ARTIFACT_CONFLICT")));
        project::NodeRuntimeArtifact identity;
        identity.projectId=manifest.projectId;identity.revisionId=manifest.revisionId;identity.nodeId=manifest.nodeId;
        identity.sourceRowVersion=manifest.sourceRowVersion;identity.rowVersion=b.rowVersion;
        identity.modelSha256=QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),QCryptographicHash::Sha256).toHex();
        return createPendingAudited(request.publicationId,identity,initiatedBy,request.expectedActualRevision,request.activationRequired,request.auditContext,&b,actor);
    }
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.project_id, a.revision_id, a.node_id, a.source_row_version, "
        "a.model_json, a.model_sha256, a.row_version, a.created_at, a.updated_at "
        "FROM project_node_runtime_artifacts a "
        "JOIN project_revisions r ON r.revision_id=a.revision_id "
        "WHERE a.revision_id=? AND a.node_id=? AND r.project_id=?"));
    query.addBindValue(request.revisionId);
    query.addBindValue(request.nodeId);
    query.addBindValue(request.projectId);
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取发布节点工件"),
            query.lastError(), QStringLiteral("PUBLICATION_TASK_ARTIFACT_READ_FAILED")));
    if (!query.next())
        return Result::failure(error(DbErrorCode::NotFound,
            QStringLiteral("发布节点工件不存在"),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_NOT_FOUND")));
    project::NodeRuntimeArtifact artifact;
    artifact.projectId = query.value(0).toString();
    artifact.revisionId = query.value(1).toString();
    artifact.nodeId = query.value(2).toString();
    artifact.sourceRowVersion = query.value(3).toULongLong();
    artifact.modelJson = query.value(4).toByteArray();
    artifact.modelSha256 = query.value(5).toString().toLatin1();
    artifact.rowVersion = query.value(6).toULongLong();
    artifact.createdAtUtc = utcDateTime(query.value(7));
    artifact.updatedAtUtc = utcDateTime(query.value(8));
    query.finish();
    if (artifact.projectId != request.projectId
        || artifact.sourceRowVersion != request.sourceRowVersion
        || artifact.rowVersion != request.artifactRowVersion)
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("发布节点工件或草稿版本已变化"),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_CONFLICT")));
    return createPendingAudited(request.publicationId, artifact, initiatedBy,
                         request.expectedActualRevision,
                         request.activationRequired,request.auditContext,nullptr,actor);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::createPending(
    QStringView publicationId, const project::NodeRuntimeArtifact &artifact,
    QStringView initiatedBy, QStringView expectedActualRevision,
    bool activationRequired)
{
    return createPendingAudited(publicationId,artifact,initiatedBy,expectedActualRevision,activationRequired,{});
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::createPendingAudited(
    QStringView publicationId,const project::NodeRuntimeArtifact &artifact,QStringView initiatedBy,
    QStringView expectedActualRevision,bool activationRequired,const identity::audit::AuditContext &context,
    const project::RuntimeBundleArtifact *bundle, const equipment::ScopeAuthorization *actor)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId) || !validId(initiatedBy)
        || (!expectedActualRevision.isEmpty() && !validId(expectedActualRevision))
        || (!bundle && !project::validateNodeRuntimeArtifact(artifact)))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务参数或节点工件无效"),
            QStringLiteral("PUBLICATION_TASK_INPUT_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布任务事务"),
            m_impl->database.lastError(), QStringLiteral("PUBLICATION_TASK_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        if (!m_impl->database.rollback()) m_impl->database.close();
        return Result::failure(std::move(failure));
    };
    QSqlQuery projectRow(m_impl->database);
    projectRow.prepare(QStringLiteral(
        "SELECT p.project_status, COALESCE(p.active_revision_id, ''), "
        "active.project_id, active.revision_status "
        "FROM projects p LEFT JOIN project_revisions active "
        "ON active.revision_id=p.active_revision_id "
        "WHERE p.project_id=? FOR UPDATE"));
    projectRow.addBindValue(artifact.projectId);
    if (!projectRow.exec())
        return fail(sqlError(QStringLiteral("无法锁定发布工程"),
            projectRow.lastError(),
            QStringLiteral("PUBLICATION_TASK_PROJECT_READ_FAILED")));
    if (!projectRow.next())
        return fail(error(DbErrorCode::NotFound,
            QStringLiteral("发布工程不存在"),
            QStringLiteral("PUBLICATION_TASK_PROJECT_NOT_FOUND")));
    const QString projectStatus = projectRow.value(0).toString();
    const QString activeRevision = projectRow.value(1).toString();
    const bool projectValid = projectStatus == QStringLiteral("active")
        ? !activeRevision.isEmpty()
            && projectRow.value(2).toString() == artifact.projectId
            && projectRow.value(3).toString() == QStringLiteral("published")
        : projectStatus == QStringLiteral("pending_activation")
            && activeRevision.isEmpty();
    projectRow.finish();
    if (!projectValid || activeRevision != expectedActualRevision
        || (projectStatus == QStringLiteral("pending_activation")
            && !activationRequired))
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("发布工程状态或生效版本已变化"),
            QStringLiteral("PUBLICATION_TASK_PROJECT_CONFLICT")));
    const auto unsettled = ensureNoUnsettledPublication(m_impl->database, artifact.projectId);
    if (!unsettled) return fail(unsettled.error());
    QSqlQuery batchBusy(m_impl->database);batchBusy.prepare(QStringLiteral("SELECT batch_id FROM project_publication_batches WHERE project_id=? AND batch_status<>'ready' LIMIT 1 FOR UPDATE"));batchBusy.addBindValue(artifact.projectId);
    if(!batchBusy.exec())return fail(sqlError(QStringLiteral("无法核对工程批次"),batchBusy.lastError(),QStringLiteral("PUBLICATION_BATCH_MEMBERSHIP_FAILED")));
    if(batchBusy.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("工程存在未完成聚合发布"),QStringLiteral("PUBLICATION_BATCH_PROJECT_BUSY")));batchBusy.finish();
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral(
        "SELECT project_id, revision_status, row_version, based_on_revision_id FROM project_revisions "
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
        || revision.value(2).toULongLong() != artifact.sourceRowVersion
        || (!activeRevision.isEmpty() && revision.value(3).toString() != activeRevision))
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("发布来源草稿已变化"),
            QStringLiteral("PUBLICATION_TASK_SOURCE_CONFLICT")));
    revision.finish();
    const auto cleanupAuthorization = automatic_history::applyPublication(m_impl->database,
        artifact.projectId, artifact.revisionId, activeRevision, actor ? *actor : equipment::ScopeAuthorization{}, false);
    if (!cleanupAuthorization) return fail(cleanupAuthorization.error());
    QSqlQuery storedArtifact(m_impl->database);
    if(bundle) {
        const auto drawings = validateScreenPublication(m_impl->database, artifact.projectId, artifact.revisionId);
        if (!drawings) return fail(drawings.error());
        const auto planBytes=PowerComm::ForwardWire::encodeRuntimePartitionPlan(bundle->plan);
        const auto manifestBytes=PowerComm::ForwardWire::encodeRuntimeBundleManifest(bundle->bundle.manifest);
        storedArtifact.prepare(QStringLiteral("SELECT source_row_version,row_version,plan_bytes,plan_sha256,manifest_bytes,manifest_sha256 FROM project_runtime_bundles WHERE revision_id=? AND node_id=? FOR UPDATE"));
        storedArtifact.addBindValue(artifact.revisionId);storedArtifact.addBindValue(artifact.nodeId);
        if(!storedArtifact.exec())return fail(sqlError(QStringLiteral("无法锁定分块工件"),storedArtifact.lastError(),QStringLiteral("PUBLICATION_BUNDLE_LOCK")));
        if(!storedArtifact.next()||storedArtifact.value(0).toULongLong()!=artifact.sourceRowVersion||storedArtifact.value(1).toULongLong()!=artifact.rowVersion
            ||storedArtifact.value(2).toByteArray()!=planBytes||storedArtifact.value(3).toByteArray()!=bundle->bundle.manifest.planSha256
            ||storedArtifact.value(4).toByteArray()!=manifestBytes||storedArtifact.value(5).toByteArray()!=artifact.modelSha256)
            return fail(error(DbErrorCode::Conflict,QStringLiteral("分块工件已变化"),QStringLiteral("PUBLICATION_TASK_ARTIFACT_CONFLICT")));
        storedArtifact.finish();
        QSqlQuery legacy(m_impl->database);legacy.prepare(QStringLiteral("SELECT 1 FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=? FOR UPDATE"));legacy.addBindValue(artifact.revisionId);legacy.addBindValue(artifact.nodeId);
        if(!legacy.exec())return fail(sqlError(QStringLiteral("无法核对旧工件"),legacy.lastError(),QStringLiteral("PUBLICATION_FORMAT_READ")));
        if(legacy.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("发布工件格式冲突"),QStringLiteral("PUBLICATION_FORMAT_CONFLICT")));
    } else {
    storedArtifact.prepare(QStringLiteral(
        "SELECT source_row_version, model_sha256, row_version, model_json "
        "FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=? FOR UPDATE"));
    storedArtifact.addBindValue(artifact.revisionId);
    storedArtifact.addBindValue(artifact.nodeId);
    if (!storedArtifact.exec())
        return fail(sqlError(QStringLiteral("无法锁定节点工件"), storedArtifact.lastError(),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_READ_FAILED")));
    if (!storedArtifact.next()
        || storedArtifact.value(0).toULongLong() != artifact.sourceRowVersion
        || storedArtifact.value(1).toString().toLatin1() != artifact.modelSha256
        || storedArtifact.value(2).toULongLong() != artifact.rowVersion
        || storedArtifact.value(3).toByteArray()!=artifact.modelJson)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("节点工件已变化或不存在"),
            QStringLiteral("PUBLICATION_TASK_ARTIFACT_CONFLICT")));
    storedArtifact.finish();
    const auto forwardingArtifact=validateForwardingArtifact(m_impl->database,
        artifact.projectId,artifact.revisionId,artifact.nodeId,artifact.modelJson);
    if (!forwardingArtifact) return fail(forwardingArtifact.error());
    QSqlQuery newer(m_impl->database);newer.prepare(QStringLiteral("SELECT 1 FROM project_runtime_bundles WHERE revision_id=? AND node_id=? FOR UPDATE"));newer.addBindValue(artifact.revisionId);newer.addBindValue(artifact.nodeId);
    if(!newer.exec())return fail(sqlError(QStringLiteral("无法核对分块工件"),newer.lastError(),QStringLiteral("PUBLICATION_FORMAT_READ")));
    if(newer.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("发布工件格式冲突"),QStringLiteral("PUBLICATION_FORMAT_CONFLICT")));
    }
    const auto controlReferences = validateControlReferences(m_impl->database,artifact.projectId,artifact.revisionId);
    if (!controlReferences) return fail(controlReferences.error());
    const auto equipmentReferences = validateEquipmentReferences(m_impl->database,
        artifact.projectId, artifact.revisionId, nullptr, bundle ? PumpPublicationInput{}
            : PumpPublicationInput{artifact.nodeId, artifact.modelJson});
    if (!equipmentReferences) return fail(equipmentReferences.error());
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        artifact.projectId, artifact.revisionId);
    if (!forwardingReferences) return fail(forwardingReferences.error());
    if (actor) {
        const auto authorized = MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(
            m_impl->database, artifact.projectId, *actor, activationRequired);
        if (!authorized) return fail(authorized.error());
    }
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral(
        "INSERT INTO project_publication_tasks "
        "(publication_id, project_id, revision_id, node_id, initiated_by, "
        "expected_actual_revision, source_row_version, artifact_row_version, "
        "model_sha256, activation_required, task_status, row_version, created_at, updated_at, artifact_format, legacy_revision_id, legacy_node_id, bundle_revision_id, bundle_node_id) "
        "VALUES (?, ?, ?, ?, ?, COALESCE(?, ''), ?, ?, ?, ?, 'pending_authorization', 1, "
        "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), ?, ?, ?, ?, ?)"));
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
    insert.addBindValue(bundle?QStringLiteral("bundle_v1"):QStringLiteral("legacy"));
    insert.addBindValue(bundle?QVariant{}:QVariant(artifact.revisionId));insert.addBindValue(bundle?QVariant{}:QVariant(artifact.nodeId));
    insert.addBindValue(bundle?QVariant(artifact.revisionId):QVariant{});insert.addBindValue(bundle?QVariant(artifact.nodeId):QVariant{});
    if (!insert.exec())
        return fail(sqlError(QStringLiteral("无法保存发布任务"), insert.lastError(),
            QStringLiteral("PUBLICATION_TASK_INSERT_FAILED")));
    insert.finish();
    if(bundle){
        QSqlQuery binding(m_impl->database);binding.prepare(QStringLiteral("INSERT INTO project_publication_bundle_bindings (publication_id,manifest_sha256,plan_sha256) VALUES (?,?,?)"));
        binding.addBindValue(publicationId.toString());binding.addBindValue(QString::fromLatin1(artifact.modelSha256));binding.addBindValue(QString::fromLatin1(bundle->bundle.manifest.planSha256));
        if(!binding.exec())return fail(sqlError(QStringLiteral("无法绑定分块发布任务"),binding.lastError(),QStringLiteral("PUBLICATION_BUNDLE_BINDING_WRITE")));
    }
    project::PublicationTask auditTask;auditTask.publicationId=publicationId.toString();auditTask.projectId=artifact.projectId;
    auditTask.revisionId=artifact.revisionId;auditTask.nodeId=artifact.nodeId;auditTask.initiatedBy=initiatedBy.toString();
    auto creationContext=context;creationContext.reasonCode=QStringLiteral("PUBLICATION_TASK_CREATED");
    const auto audit=appendPublicationAudit(m_impl->database,auditTask,u"project.publication.create",{},creationContext);
    if(!audit)return fail(audit.error());
    if (actor) {
        // Session or time-bounded binding may expire even while SQL locks are
        // held. Recheck after audit, immediately before the commit boundary.
        const auto authorized = MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(
            m_impl->database, artifact.projectId, *actor, activationRequired);
        if (!authorized) return fail(authorized.error());
    }
    if (!m_impl->database.commit()) {
        // A lost COMMIT reply may be reported as StatementError by QMYSQL.
        // Retire the connection and require lookup by stable publication ID.
        m_impl->database.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("发布任务提交结果未知，请按任务 ID 查证"),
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
        "model_sha256, activation_required, task_status, row_version, created_at, updated_at, artifact_format "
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
    task.artifactFormat = query.value(14).toString();
    if (!project::validatePublicationTask(task))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务记录无效"), QStringLiteral("PUBLICATION_TASK_RECORD_INVALID")));
    return Result::success(std::move(task));
}

DbResult<std::optional<project::PublicationTask>>
MySqlPublicationTaskRepository::findCurrent(QStringView projectId)
{
    using Result = DbResult<std::optional<project::PublicationTask>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(projectId)) return Result::failure(error(DbErrorCode::InvalidData,
        QStringLiteral("工程 ID 无效"), QStringLiteral("PUBLICATION_TASK_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT publication_id FROM project_publication_tasks WHERE project_id=? "
        "ORDER BY CASE WHEN task_status IN ('preparing','prepared','activating',"
        "'node_applied_pending_commit','actual_unknown') THEN 0 ELSE 1 END, "
        "created_at DESC, publication_id DESC LIMIT 1"));
    query.addBindValue(projectId.toString());
    if (!query.exec()) return Result::failure(sqlError(QStringLiteral("无法读取原发布任务"),
        query.lastError(), QStringLiteral("PUBLICATION_TASK_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    const QString publicationId = query.value(0).toString();
    query.finish();
    return find(publicationId);
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadReconciliationSourceBounded(
    QStringView publicationId, const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
{
    const auto task=find(publicationId);
    if(!task)return DbResult<project::CurrentPublicationSource>::failure(task.error());
    if(task.value() && task.value()->artifactFormat==QStringLiteral("legacy"))
        return loadLegacyReconciliationSource(publicationId);
    // Reserve before reading the format, so a concurrent format change cannot
    // race a metadata probe and lead to an unbudgeted bundle load. Legacy
    // sources release the reservation as soon as the read completes.
    return loadCurrentSourceBounded(publicationId,project::PublicationTaskStatus::ActualUnknown,budget);
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadLegacyReconciliationSource(QStringView publicationId)
{
    using Result=DbResult<project::CurrentPublicationSource>;
    const auto stored=find(publicationId);if(!stored)return Result::failure(stored.error());
    if(!stored.value() || stored.value()->artifactFormat!=QStringLiteral("legacy")
        || stored.value()->status!=project::PublicationTaskStatus::ActualUnknown)
        return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("单体核查来源无效"),QStringLiteral("PUBLICATION_RECONCILE_SOURCE_INVALID")));
    const auto &task=*stored.value();
    QSqlQuery q(m_impl->database);q.prepare(QStringLiteral("SELECT row_version FROM projects WHERE project_id=?"));q.addBindValue(task.projectId);
    if(!q.exec())return Result::failure(sqlError(QStringLiteral("无法读取核查工程"),q.lastError(),QStringLiteral("PUBLICATION_RECONCILE_PROJECT_READ")));
    if(!q.next())return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("核查工程不存在"),QStringLiteral("PUBLICATION_RECONCILE_PROJECT_MISSING")));
    const auto projectVersion=q.value(0).toULongLong();q.finish();
    project::PublicationLegacyStamp stamp{task.publicationId,task.status,task.rowVersion,projectVersion,
        task.sourceRowVersion,task.artifactRowVersion,task.modelSha256};
    const auto checked=verifyLegacyStamp(stamp);if(!checked)return Result::failure(checked.error());
    project::CurrentPublicationSource source;source.task=task;source.projectRowVersion=projectVersion;
    source.revisionRowVersion=task.sourceRowVersion;source.reconciliationMetadataOnly=true;
    source.artifact.projectId=task.projectId;source.artifact.revisionId=task.revisionId;source.artifact.nodeId=task.nodeId;
    source.artifact.sourceRowVersion=task.sourceRowVersion;source.artifact.rowVersion=task.artifactRowVersion;
    source.artifact.modelSha256=task.modelSha256;
    const auto pump = pumpStatisticsRequested(m_impl->database,task.revisionId);
    if (!pump) return Result::failure(pump.error());
    source.requiresPumpObservationV2 = pump.value();
    return Result::success(std::move(source));
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadCommittedBundleBounded(
    QStringView publicationId,
    const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
{
    using Result = DbResult<project::CurrentPublicationSource>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId))
        return Result::failure(error(DbErrorCode::InvalidData, QStringLiteral("发布任务 ID 无效"),
                                     QStringLiteral("PUBLICATION_SOURCE_QUERY_INVALID")));
    auto lease = budget.tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
    if (!lease)
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("分块发布工作内存预算不足"),
                                     QStringLiteral("PUBLICATION_BUNDLE_BUDGET_EXHAUSTED")));
    QSqlQuery isolation(m_impl->database);
    if (!isolation.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !m_impl->database.transaction())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("无法开始已发布工件快照"),
                                     QStringLiteral("PUBLICATION_COMMITTED_BUNDLE_BEGIN")));
    const auto fail = [&](DbError e) { m_impl->database.rollback(); return Result::failure(std::move(e)); };
    const auto stored = find(publicationId);
    if (!stored) return fail(stored.error());
    if (!stored.value()) return fail(error(DbErrorCode::NotFound, QStringLiteral("发布任务不存在"),
                                           QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    project::CurrentPublicationSource source;
    source.task = *stored.value();
    const auto &task = source.task;
    QSqlQuery q(m_impl->database);
    q.prepare(QStringLiteral(
        "SELECT p.project_status,p.row_version,p.active_revision_id,r.project_id,r.revision_status,r.row_version,"
        "binding.manifest_sha256,binding.plan_sha256,"
        "(SELECT COUNT(*) FROM project_node_runtime_artifacts a WHERE a.revision_id=t.revision_id AND a.node_id=t.node_id) "
        "FROM project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id "
        "JOIN project_publication_bundle_bindings binding ON binding.publication_id=t.publication_id "
        "WHERE t.publication_id=?"));
    q.addBindValue(publicationId.toString());
    if (!q.exec()) return fail(sqlError(QStringLiteral("无法读取已发布工件来源"), q.lastError(),
                                        QStringLiteral("PUBLICATION_COMMITTED_BUNDLE_READ")));
    if (!q.next()) return fail(error(DbErrorCode::Conflict, QStringLiteral("已发布工件关联缺失"),
                                     QStringLiteral("PUBLICATION_BUNDLE_BINDING_MISSING")));
    source.projectRowVersion = q.value(1).toULongLong();
    source.revisionRowVersion = q.value(5).toULongLong();
    const auto manifestDigest = q.value(6).toByteArray();
    const auto planDigest = q.value(7).toByteArray();
    const bool valid = project::validatePublicationTask(task)
        && task.status == project::PublicationTaskStatus::Completed
        && task.artifactFormat == QStringLiteral("bundle_v1")
        && q.value(0).toString() == QStringLiteral("active")
        && q.value(2).toString() == task.revisionId
        && q.value(3).toString() == task.projectId
        && q.value(4).toString() == QStringLiteral("published")
        && source.projectRowVersion != 0 && task.sourceRowVersion != std::numeric_limits<quint64>::max()
        && source.revisionRowVersion == task.sourceRowVersion + 1
        && manifestDigest == task.modelSha256 && q.value(8).toLongLong() == 0;
    q.finish();
    if (!valid) return fail(error(DbErrorCode::Conflict, QStringLiteral("已发布工件来源或版本已变化"),
                                  QStringLiteral("PUBLICATION_COMMITTED_BUNDLE_CONFLICT")));
    auto loaded = readRuntimeBundle(m_impl->database, task.revisionId, task.nodeId);
    if (!loaded) return fail(loaded.error());
    if (!loaded.value()) return fail(error(DbErrorCode::Conflict, QStringLiteral("分块工件不存在"),
                                           QStringLiteral("PUBLICATION_BUNDLE_MISSING")));
    auto bundle = *loaded.value();
    const auto &manifest = bundle.bundle.manifest;
    if (manifest.projectId != task.projectId || manifest.revisionId != task.revisionId
        || manifest.nodeId != task.nodeId || manifest.sourceRowVersion != task.sourceRowVersion
        || bundle.rowVersion != task.artifactRowVersion || manifest.planSha256 != planDigest
        || QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),
                                    QCryptographicHash::Sha256).toHex() != manifestDigest)
        return fail(error(DbErrorCode::Conflict, QStringLiteral("已发布工件与任务不一致"),
                          QStringLiteral("PUBLICATION_BUNDLE_CONFLICT")));
    bundle.publicationLease = std::move(lease);
    source.runtimeBundle = std::move(bundle);
    if (!m_impl->database.commit())
        return Result::failure(error(DbErrorCode::Unavailable, QStringLiteral("无法结束已发布工件快照"),
                                     QStringLiteral("PUBLICATION_COMMITTED_BUNDLE_END")));
    return Result::success(std::move(source));
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadCurrentLegacyDispatchSource(
    QStringView publicationId, project::PublicationTaskStatus expectedStatus)
{
    using Result = DbResult<project::CurrentPublicationSource>;
    const auto task = find(publicationId);
    if (!task) return Result::failure(task.error());
    if (task.value() && task.value()->artifactFormat == QStringLiteral("bundle_v1"))
        return Result::failure(error(DbErrorCode::Unavailable,
            QStringLiteral("分块实时发布尚未开放"),
            QStringLiteral("PUBLICATION_BUNDLE_NOT_READY")));
    return loadCurrentSource(publicationId, expectedStatus);
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadCurrentSourceBounded(
    QStringView publicationId, project::PublicationTaskStatus expectedStatus,
    const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
{
    using Result = DbResult<project::CurrentPublicationSource>;
    // Reserve the entire supported working budget before even examining the
    // source format. This intentionally permits only one such load at once;
    // do not replace it with encoded block size without accounting for the
    // decoded model and all transient copies.
    auto lease = budget.tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
    if (!lease)
        return Result::failure(error(DbErrorCode::Unavailable,
            QStringLiteral("分块发布工作内存预算不足"),
            QStringLiteral("PUBLICATION_BUNDLE_BUDGET_EXHAUSTED")));
    auto loaded = loadCurrentSource(publicationId, expectedStatus);
    if (!loaded) return loaded;
    auto source = loaded.value();
    if (source.runtimeBundle)
        source.runtimeBundle->publicationLease = std::move(lease);
    return Result::success(std::move(source));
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
            && expectedStatus != project::PublicationTaskStatus::Activating
            && expectedStatus != project::PublicationTaskStatus::ActualUnknown))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布任务 ID 无效"),
            QStringLiteral("PUBLICATION_SOURCE_QUERY_INVALID")));
    QSqlQuery format(m_impl->database);format.prepare(QStringLiteral("SELECT t.artifact_format,b.publication_id FROM project_publication_tasks t LEFT JOIN project_publication_bundle_bindings b ON b.publication_id=t.publication_id WHERE t.publication_id=?"));format.addBindValue(publicationId.toString());
    if(!format.exec())return Result::failure(sqlError(QStringLiteral("无法读取发布工件格式"),format.lastError(),QStringLiteral("PUBLICATION_FORMAT_READ")));
    if(!format.next())return Result::failure(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    const QString artifactFormat=format.value(0).toString();const bool bindingExists=!format.value(1).isNull();format.finish();
    if((artifactFormat==QStringLiteral("bundle_v1"))!=bindingExists || (artifactFormat!=QStringLiteral("bundle_v1")&&artifactFormat!=QStringLiteral("legacy")))
        return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("发布工件格式关联缺失或错误"),QStringLiteral("PUBLICATION_BUNDLE_BINDING_MISSING")));
    const bool bundleFormat=artifactFormat==QStringLiteral("bundle_v1");
    if(bundleFormat)return loadCurrentBundleSource(publicationId,expectedStatus);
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
        "a.row_version, a.created_at, a.updated_at, "
        "COALESCE(p.active_revision_id, ''), active.project_id, "
        "active.revision_status, EXISTS(SELECT 1 FROM project_forwarding_configs f WHERE f.revision_id=t.revision_id "
        "AND JSON_LENGTH(JSON_EXTRACT(CONVERT(f.configuration_json USING utf8mb4),'$.controlMappings'))>0) "
        "FROM project_publication_tasks t "
        "JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id "
        "JOIN project_node_runtime_artifacts a "
        "ON a.revision_id=t.revision_id AND a.node_id=t.node_id "
        "LEFT JOIN project_revisions active "
        "ON active.revision_id=p.active_revision_id "
        "WHERE t.publication_id=?"));
    query.addBindValue(publicationId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取发布任务来源"),
            query.lastError(), QStringLiteral("PUBLICATION_SOURCE_READ_FAILED")));
    if (!query.next())
        return Result::failure(error(DbErrorCode::NotFound,
            QStringLiteral("发布任务或来源不存在"),
            QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    if(expectedStatus==project::PublicationTaskStatus::PendingAuthorization&&query.value(28).toBool())
        return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("遥控遥调映射需要分区工件发布"),
            QStringLiteral("PUBLICATION_NODE_IEC104_CONTROL_INVENTORY_REQUIRED")));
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
        || query.value(25).toString() != task.expectedActualRevision
        || (query.value(14).toString() == QStringLiteral("active")
            && (query.value(25).toString().isEmpty()
                || query.value(26).toString() != task.projectId
                || query.value(27).toString() != QStringLiteral("published")))
        || (query.value(14).toString() == QStringLiteral("pending_activation")
            && (!query.value(25).toString().isEmpty()
                || !task.activationRequired))
        || query.value(16).toString() != task.projectId
        || query.value(17).toString() != QStringLiteral("draft")
        || task.sourceRowVersion != source.revisionRowVersion
        || task.sourceRowVersion != artifact.sourceRowVersion
        || task.artifactRowVersion != artifact.rowVersion
        || task.modelSha256 != artifact.modelSha256)
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("发布任务来源、工程状态或版本已变化"),
            QStringLiteral("PUBLICATION_SOURCE_CONFLICT")));
    const auto pump = pumpStatisticsRequested(m_impl->database,task.revisionId);
    if (!pump) return Result::failure(pump.error());
    source.requiresPumpObservationV2 = pump.value();
    return Result::success(std::move(source));
}

DbResult<project::CurrentPublicationSource> MySqlPublicationTaskRepository::loadCurrentBundleSource(
    QStringView publicationId, project::PublicationTaskStatus expectedStatus)
{
    using Result=DbResult<project::CurrentPublicationSource>;
    QSqlQuery isolation(m_impl->database);
    if(!isolation.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))||!m_impl->database.transaction())
        return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("无法开始发布快照"),QStringLiteral("PUBLICATION_BUNDLE_BEGIN")));
    const auto fail=[&](DbError e){m_impl->database.rollback();return Result::failure(std::move(e));};
    const auto stored=find(publicationId);if(!stored)return fail(stored.error());
    if(!stored.value())return fail(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    project::CurrentPublicationSource source;source.task=*stored.value();const auto &task=source.task;
    QSqlQuery q(m_impl->database);q.prepare(QStringLiteral(
        "SELECT p.project_status,p.row_version,COALESCE(p.active_revision_id,''),active.project_id,active.revision_status,"
        "r.project_id,r.revision_status,r.row_version,b.manifest_sha256,b.plan_sha256,"
        "(SELECT COUNT(*) FROM project_node_runtime_artifacts a WHERE a.revision_id=t.revision_id AND a.node_id=t.node_id) "
        "FROM project_publication_tasks t JOIN projects p ON p.project_id=t.project_id JOIN project_revisions r ON r.revision_id=t.revision_id "
        "JOIN project_publication_bundle_bindings b ON b.publication_id=t.publication_id LEFT JOIN project_revisions active ON active.revision_id=p.active_revision_id WHERE t.publication_id=?"));
    q.addBindValue(publicationId.toString());
    if(!q.exec())return fail(sqlError(QStringLiteral("无法读取发布来源"),q.lastError(),QStringLiteral("PUBLICATION_SOURCE_READ_FAILED")));
    if(!q.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("分块发布关联缺失"),QStringLiteral("PUBLICATION_BUNDLE_BINDING_MISSING")));
    source.projectRowVersion=q.value(1).toULongLong();source.revisionRowVersion=q.value(7).toULongLong();
    const auto boundManifest=q.value(8).toByteArray(),boundPlan=q.value(9).toByteArray();
    const QString status=q.value(0).toString(),active=q.value(2).toString();
    const bool valid=project::validatePublicationTask(task)&&task.artifactFormat==QStringLiteral("bundle_v1")&&task.status==expectedStatus&&source.projectRowVersion&&source.revisionRowVersion
        &&((status==QStringLiteral("pending_activation")&&task.activationRequired&&active.isEmpty())
            ||(status==QStringLiteral("active")&&!active.isEmpty()&&q.value(3).toString()==task.projectId&&q.value(4).toString()==QStringLiteral("published")))
        &&active==task.expectedActualRevision&&q.value(5).toString()==task.projectId&&q.value(6).toString()==QStringLiteral("draft")
        &&source.revisionRowVersion==task.sourceRowVersion&&boundManifest==task.modelSha256&&q.value(10).toLongLong()==0;
    q.finish();
    if(!valid)return fail(error(DbErrorCode::Conflict,QStringLiteral("发布任务来源或版本已变化"),QStringLiteral("PUBLICATION_SOURCE_CONFLICT")));
    auto loaded=readRuntimeBundle(m_impl->database,task.revisionId,task.nodeId);
    if(!loaded)return fail(loaded.error());
    if(!loaded.value())return fail(error(DbErrorCode::Conflict,QStringLiteral("分块工件不存在"),QStringLiteral("PUBLICATION_BUNDLE_MISSING")));
    const auto &b=*loaded.value();const auto &manifest=b.bundle.manifest;
    if(manifest.projectId!=task.projectId||manifest.sourceRowVersion!=task.sourceRowVersion||b.rowVersion!=task.artifactRowVersion
        ||manifest.planSha256!=boundPlan||QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),QCryptographicHash::Sha256).toHex()!=boundManifest)
        return fail(error(DbErrorCode::Conflict,QStringLiteral("分块工件与任务不一致"),QStringLiteral("PUBLICATION_BUNDLE_CONFLICT")));
    source.runtimeBundle=std::move(*loaded.value());
    if(!m_impl->database.commit())return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("无法结束发布快照"),QStringLiteral("PUBLICATION_BUNDLE_END")));
    return Result::success(std::move(source));
}

DbResult<void> MySqlPublicationTaskRepository::verifyCommittedBundleStamp(const project::PublicationCommittedBundleStamp &stamp)
{
    using Result=DbResult<void>;
    const auto thread=m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if(!thread)return Result::failure(thread.error());
    static const QRegularExpression sha(QStringLiteral("^[0-9a-f]{64}$"));
    if(!validId(stamp.publicationId)||!stamp.taskRowVersion||!stamp.projectRowVersion||!stamp.revisionRowVersion
        ||!stamp.sourceRowVersion||!stamp.artifactRowVersion
        ||stamp.sourceRowVersion==std::numeric_limits<quint64>::max()
        ||stamp.revisionRowVersion!=stamp.sourceRowVersion+1
        ||!sha.match(QString::fromLatin1(stamp.manifestSha256)).hasMatch()
        ||!sha.match(QString::fromLatin1(stamp.planSha256)).hasMatch())
        return Result::failure(error(DbErrorCode::InvalidData,QStringLiteral("已发布工件版本戳无效"),QStringLiteral("PUBLICATION_COMMITTED_STAMP_INVALID")));
    QSqlQuery q(m_impl->database);
    q.prepare(QStringLiteral(
        "SELECT 1 FROM project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id AND r.project_id=t.project_id "
        "JOIN project_runtime_bundles b ON b.revision_id=t.revision_id AND b.node_id=t.node_id AND b.project_id=t.project_id "
        "JOIN project_publication_bundle_bindings binding ON binding.publication_id=t.publication_id "
        "WHERE t.publication_id=? AND t.artifact_format='bundle_v1' AND t.task_status='completed' AND t.row_version=? "
        "AND p.project_status='active' AND p.active_revision_id=t.revision_id AND p.row_version=? "
        "AND r.revision_status='published' AND r.row_version=? AND t.source_row_version=? AND b.source_row_version=? "
        "AND t.artifact_row_version=? AND b.row_version=? AND t.model_sha256=? AND b.manifest_sha256=? "
        "AND binding.manifest_sha256=? AND b.plan_sha256=? AND binding.plan_sha256=? "
        "AND NOT EXISTS(SELECT 1 FROM project_node_runtime_artifacts a WHERE a.revision_id=t.revision_id AND a.node_id=t.node_id)"));
    q.addBindValue(stamp.publicationId);q.addBindValue(QVariant::fromValue(stamp.taskRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.projectRowVersion));q.addBindValue(QVariant::fromValue(stamp.revisionRowVersion));
    for(int i=0;i<2;++i)q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));
    for(int i=0;i<2;++i)q.addBindValue(QVariant::fromValue(stamp.artifactRowVersion));
    for(int i=0;i<3;++i)q.addBindValue(QString::fromLatin1(stamp.manifestSha256));
    for(int i=0;i<2;++i)q.addBindValue(QString::fromLatin1(stamp.planSha256));
    if(!q.exec())return Result::failure(sqlError(QStringLiteral("无法核查已发布工件版本"),q.lastError(),QStringLiteral("PUBLICATION_COMMITTED_STAMP_READ")));
    if(!q.next())return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("已发布工件来源已变化"),QStringLiteral("PUBLICATION_COMMITTED_STAMP_CHANGED")));
    return Result::success();
}

DbResult<void> MySqlPublicationTaskRepository::verifyBundleStamp(const project::PublicationBundleStamp &stamp)
{
    using Result=DbResult<void>;
    const auto thread=m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));if(!thread)return Result::failure(thread.error());
    static const QRegularExpression sha(QStringLiteral("^[0-9a-f]{64}$"));
    if(!validId(stamp.publicationId)||!stamp.taskRowVersion||!stamp.projectRowVersion||!stamp.sourceRowVersion||!stamp.artifactRowVersion
        ||!sha.match(QString::fromLatin1(stamp.manifestSha256)).hasMatch()||!sha.match(QString::fromLatin1(stamp.planSha256)).hasMatch()
        ||(stamp.taskStatus!=project::PublicationTaskStatus::PendingAuthorization&&stamp.taskStatus!=project::PublicationTaskStatus::Preparing
           &&stamp.taskStatus!=project::PublicationTaskStatus::Prepared&&stamp.taskStatus!=project::PublicationTaskStatus::Activating
           &&stamp.taskStatus!=project::PublicationTaskStatus::ActualUnknown))
        return Result::failure(error(DbErrorCode::InvalidData,QStringLiteral("分块发布版本戳无效"),QStringLiteral("PUBLICATION_BUNDLE_STAMP_INVALID")));
    QSqlQuery q(m_impl->database);q.prepare(QStringLiteral(
        "SELECT 1 FROM project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id AND r.project_id=t.project_id "
        "JOIN project_runtime_bundles b ON b.revision_id=t.revision_id AND b.node_id=t.node_id AND b.project_id=t.project_id "
        "JOIN project_publication_bundle_bindings binding ON binding.publication_id=t.publication_id "
        "LEFT JOIN project_revisions active ON active.revision_id=p.active_revision_id "
        "WHERE t.publication_id=? AND t.artifact_format='bundle_v1' AND t.task_status=? AND t.row_version=? "
        "AND p.row_version=? AND r.revision_status='draft' AND r.row_version=? "
        "AND t.source_row_version=? AND b.source_row_version=? AND t.artifact_row_version=? AND b.row_version=? "
        "AND t.model_sha256=? AND b.manifest_sha256=? AND binding.manifest_sha256=? AND b.plan_sha256=? AND binding.plan_sha256=? "
        "AND COALESCE(p.active_revision_id,'')=t.expected_actual_revision "
        "AND ((p.project_status='pending_activation' AND t.activation_required=1 AND p.active_revision_id IS NULL) "
        "OR (p.project_status='active' AND active.project_id=t.project_id AND active.revision_status='published')) "
        "AND NOT EXISTS(SELECT 1 FROM project_node_runtime_artifacts a WHERE a.revision_id=t.revision_id AND a.node_id=t.node_id)"));
    q.addBindValue(stamp.publicationId);q.addBindValue(project::publicationTaskStatusName(stamp.taskStatus));q.addBindValue(QVariant::fromValue(stamp.taskRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.projectRowVersion));q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.artifactRowVersion));q.addBindValue(QVariant::fromValue(stamp.artifactRowVersion));
    for(int i=0;i<3;++i)q.addBindValue(QString::fromLatin1(stamp.manifestSha256));
    for(int i=0;i<2;++i)q.addBindValue(QString::fromLatin1(stamp.planSha256));
    if(!q.exec())return Result::failure(sqlError(QStringLiteral("无法核查分块发布版本"),q.lastError(),QStringLiteral("PUBLICATION_BUNDLE_STAMP_READ")));
    if(!q.next())return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("分块发布来源已变化"),QStringLiteral("PUBLICATION_BUNDLE_STAMP_CHANGED")));
    return Result::success();
}

DbResult<void> MySqlPublicationTaskRepository::verifyLegacyStamp(const project::PublicationLegacyStamp &stamp)
{
    using Result=DbResult<void>;
    const auto thread=m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));if(!thread)return Result::failure(thread.error());
    static const QRegularExpression sha(QStringLiteral("^[0-9a-f]{64}$"));
    if(!validId(stamp.publicationId)||!stamp.taskRowVersion||!stamp.projectRowVersion||!stamp.sourceRowVersion||!stamp.artifactRowVersion
        ||!sha.match(QString::fromLatin1(stamp.modelSha256)).hasMatch()
        ||(stamp.taskStatus!=project::PublicationTaskStatus::PendingAuthorization&&stamp.taskStatus!=project::PublicationTaskStatus::Preparing
           &&stamp.taskStatus!=project::PublicationTaskStatus::Prepared&&stamp.taskStatus!=project::PublicationTaskStatus::Activating
           &&stamp.taskStatus!=project::PublicationTaskStatus::ActualUnknown))
        return Result::failure(error(DbErrorCode::InvalidData,QStringLiteral("单体发布版本戳无效"),QStringLiteral("PUBLICATION_LEGACY_STAMP_INVALID")));
    QSqlQuery q(m_impl->database);q.prepare(QStringLiteral(
        "SELECT 1 FROM project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "JOIN project_revisions r ON r.revision_id=t.revision_id AND r.project_id=t.project_id "
        "JOIN project_node_runtime_artifacts a ON a.revision_id=t.revision_id AND a.node_id=t.node_id "
        "LEFT JOIN project_revisions active ON active.revision_id=p.active_revision_id "
        "WHERE t.publication_id=? AND t.artifact_format='legacy' AND t.task_status=? AND t.row_version=? "
        "AND p.row_version=? AND r.revision_status='draft' AND r.row_version=? "
        "AND t.source_row_version=? AND a.source_row_version=? AND t.artifact_row_version=? AND a.row_version=? "
        "AND t.model_sha256=? AND a.model_sha256=? AND COALESCE(p.active_revision_id,'')=t.expected_actual_revision "
        "AND ((p.project_status='pending_activation' AND t.activation_required=1 AND p.active_revision_id IS NULL) "
        "OR (p.project_status='active' AND active.project_id=t.project_id AND active.revision_status='published')) "
        "AND NOT EXISTS(SELECT 1 FROM project_publication_bundle_bindings b WHERE b.publication_id=t.publication_id)"));
    q.addBindValue(stamp.publicationId);q.addBindValue(project::publicationTaskStatusName(stamp.taskStatus));q.addBindValue(QVariant::fromValue(stamp.taskRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.projectRowVersion));q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));q.addBindValue(QVariant::fromValue(stamp.sourceRowVersion));
    q.addBindValue(QVariant::fromValue(stamp.artifactRowVersion));q.addBindValue(QVariant::fromValue(stamp.artifactRowVersion));
    q.addBindValue(QString::fromLatin1(stamp.modelSha256));q.addBindValue(QString::fromLatin1(stamp.modelSha256));
    if(!q.exec())return Result::failure(sqlError(QStringLiteral("无法核查单体发布版本"),q.lastError(),QStringLiteral("PUBLICATION_LEGACY_STAMP_READ")));
    if(!q.next())return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("单体发布来源已变化"),QStringLiteral("PUBLICATION_LEGACY_STAMP_CHANGED")));
    return Result::success();
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::cancelPendingAuthorized(
    const project::PublicationTaskCreationRequest &request, const identity::CurrentSessionResult &session)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread=m_impl->owner.verifyAccess(QStringLiteral("mysql-publication-task-repository"));
    if(!thread)return Result::failure(thread.error());
    if(!validId(request.projectId)||!validId(request.publicationId)||!validId(request.nodeId))
        return Result::failure(error(DbErrorCode::InvalidData,QStringLiteral("取消任务参数无效"),QStringLiteral("PUBLICATION_CANCEL_INVALID")));
    if(!project::publicationBatchAuthorized(session,request.projectId,false))
        return Result::failure(error(DbErrorCode::PermissionDenied,QStringLiteral("无权取消任务"),QStringLiteral("PUBLICATION_CANCEL_DENIED")));
    equipment::ScopeAuthorization actor;
    actor.actorUserId=session.success->user.userId;actor.sessionId=session.success->session.sessionId;
    actor.authzVersion=session.success->user.authzVersion;actor.publicationAllowed=true;
    if(!m_impl->database.transaction())return Result::failure(error(DbErrorCode::Unavailable,QStringLiteral("取消任务不可用"),QStringLiteral("PUBLICATION_CANCEL_BEGIN")));
    const auto fail=[this](DbError e){m_impl->database.rollback();return Result::failure(e);};
    const auto head=MySqlEquipmentScopeRepository::lockHeadInTransaction(m_impl->database,request.projectId);
    if(!head)return fail(head.error());
    auto auth=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(m_impl->database,request.projectId,actor,false);
    if(!auth)return fail(auth.error());
    const auto found=find(request.publicationId);
    if(!found)return fail(found.error());
    if(!found.value()||found.value()->projectId!=request.projectId||found.value()->nodeId!=request.nodeId)
        return fail(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_TASK_NOT_FOUND")));
    const auto task=*found.value();
    // A batch owns its member tasks; never cancel one node out of an aggregate.
    QSqlQuery membership(m_impl->database);membership.prepare(QStringLiteral("SELECT 1 FROM project_publication_batch_nodes WHERE publication_id=? LIMIT 1"));membership.addBindValue(request.publicationId);
    if(!membership.exec())return fail(sqlError(QStringLiteral("无法核查任务归属"),membership.lastError(),QStringLiteral("PUBLICATION_CANCEL_BATCH_READ")));
    if(membership.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("分区批次任务不能单独取消"),QStringLiteral("PUBLICATION_CANCEL_BATCH_MEMBER")));
    membership.finish();
    if(task.status!=project::PublicationTaskStatus::PendingAuthorization&&task.status!=project::PublicationTaskStatus::Expired)
        return fail(error(DbErrorCode::Conflict,QStringLiteral("任务已开始下发，不能取消，请查询原任务"),QStringLiteral("PUBLICATION_CANCEL_STARTED")));
    if(task.status==project::PublicationTaskStatus::PendingAuthorization){
        QSqlQuery update(m_impl->database);update.prepare(QStringLiteral("UPDATE project_publication_tasks SET task_status='expired',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE publication_id=? AND task_status='pending_authorization' AND row_version=?"));
        update.addBindValue(request.publicationId);update.addBindValue(QVariant::fromValue(task.rowVersion));
        if(!update.exec())return fail(sqlError(QStringLiteral("无法取消任务"),update.lastError(),QStringLiteral("PUBLICATION_CANCEL_WRITE")));
        if(update.numRowsAffected()!=1)return fail(error(DbErrorCode::Conflict,QStringLiteral("任务状态已变化，请重新查询"),QStringLiteral("PUBLICATION_CANCEL_CONFLICT")));
        auto auditTask=task;auditTask.status=project::PublicationTaskStatus::Expired;auditTask.rowVersion++;auditTask.initiatedBy=actor.actorUserId;
        auto context=request.auditContext;context.sessionId=actor.sessionId;context.authzVersion=actor.authzVersion;context.reasonCode=QStringLiteral("PUBLICATION_TASK_CANCELLED");
        const auto audit=appendPublicationAudit(m_impl->database,auditTask,u"project.publication.transition",QStringLiteral("pending_authorization"),context);
        if(!audit)return fail(audit.error());
    }
    auth=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(m_impl->database,request.projectId,actor,false);
    if(!auth)return fail(auth.error());
    if(!m_impl->database.commit()){m_impl->database.close();return Result::failure(error(DbErrorCode::CommitResultUnknown,QStringLiteral("取消结果待核验，请查询原任务"),QStringLiteral("PUBLICATION_CANCEL_UNKNOWN")));}
    const auto saved=find(request.publicationId);if(!saved)return Result::failure(saved.error());
    if(!saved.value())return Result::failure(error(DbErrorCode::CommitResultUnknown,QStringLiteral("取消结果待核验"),QStringLiteral("PUBLICATION_CANCEL_UNKNOWN")));
    return Result::success(*saved.value());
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
    const auto original=find(publicationId);
    if(!original)return fail(original.error());
    if(!original.value())return fail(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_SCOPE_TASK_MISSING")));
    const auto lockedHead=MySqlEquipmentScopeRepository::lockHeadInTransaction(m_impl->database,original.value()->projectId);
    if(!lockedHead)return fail(lockedHead.error());
    if (expectedStatus == project::PublicationTaskStatus::PendingAuthorization
        && nextStatus == project::PublicationTaskStatus::Preparing) {
        const auto unsettled = ensureNoUnsettledPublication(
            m_impl->database, original.value()->projectId, publicationId);
        if (!unsettled) return fail(unsettled.error());
    }
    if(nextStatus==project::PublicationTaskStatus::Activating){
        const auto task=find(publicationId);
        if(!task)return fail(task.error());
        if(!task.value())return fail(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_SCOPE_TASK_MISSING")));
        const auto actor=m_impl->authorizations.value(publicationId.toString()).actor;
        QString installationId=publicationId.toString();QSqlQuery membership(m_impl->database);
        membership.prepare(QStringLiteral("SELECT batch_id FROM project_publication_batch_nodes WHERE publication_id=?"));membership.addBindValue(publicationId.toString());
        if(!membership.exec())return fail(sqlError(QStringLiteral("无法核对批次归属"),membership.lastError(),QStringLiteral("PUBLICATION_BATCH_MEMBERSHIP_FAILED")));
        if(membership.next())installationId=membership.value(0).toString();membership.finish();
        const auto reserved=MySqlEquipmentScopeRepository::reserveLatestPlanInTransaction(m_impl->database,
            task.value()->projectId,task.value()->revisionId,installationId,[actor]{return actor;});
        if(!reserved)return fail(reserved.error());
    }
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
    if(nextStatus==project::PublicationTaskStatus::Failed||nextStatus==project::PublicationTaskStatus::Rejected){
        QSqlQuery membership(m_impl->database);membership.prepare(QStringLiteral("SELECT batch_id FROM project_publication_batch_nodes WHERE publication_id=?"));membership.addBindValue(publicationId.toString());
        if(!membership.exec())return fail(sqlError(QStringLiteral("无法核对批次归属"),membership.lastError(),QStringLiteral("PUBLICATION_BATCH_MEMBERSHIP_FAILED")));
        const bool batchMember=membership.next();membership.finish();
        if(!batchMember){const auto cleared=MySqlEquipmentScopeRepository::clearFailedInstallationInTransaction(m_impl->database,
            stored.value()->projectId,stored.value()->revisionId,publicationId,stored.value()->expectedActualRevision);
        if(!cleared)return fail(cleared.error());}
    }
    const auto audit=appendPublicationAudit(m_impl->database,*stored.value(),u"project.publication.transition",project::publicationTaskStatusName(expectedStatus));
    if(!audit)return fail(audit.error());
    if (!m_impl->database.commit())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("无法确认发布任务状态提交结果"),
            QStringLiteral("PUBLICATION_TASK_TRANSITION_COMMIT_UNKNOWN")));
    return Result::success(*stored.value());
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::commitAppliedSingleNode(
    QStringView publicationId, quint64 expectedTaskRowVersion,
    quint64 expectedProjectRowVersion, QStringView actualRevisionId)
{
    return commitApplied(publicationId, expectedTaskRowVersion, expectedProjectRowVersion,
        actualRevisionId, project::PublicationTaskStatus::NodeAppliedPendingCommit);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::commitApplied(
    QStringView publicationId, quint64 expectedTaskRowVersion,
    quint64 expectedProjectRowVersion, QStringView actualRevisionId, project::PublicationTaskStatus expectedStatus)
{
    using Result = DbResult<project::PublicationTask>;
    const auto thread = m_impl->owner.verifyAccess(
        QStringLiteral("mysql-publication-task-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(publicationId) || !validId(actualRevisionId)
        || expectedTaskRowVersion == 0 || expectedProjectRowVersion == 0
        || expectedTaskRowVersion == std::numeric_limits<quint64>::max()
        || expectedProjectRowVersion == std::numeric_limits<quint64>::max())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("发布确认参数无效"),
            QStringLiteral("PUBLICATION_COMMIT_INPUT_INVALID")));

    // Resolve the project before locking, then verify the task under the lock.
    // All project writers lock the project row before its revision rows.
    QSqlQuery lookup(m_impl->database);
    lookup.prepare(QStringLiteral(
        "SELECT project_id FROM project_publication_tasks WHERE publication_id=?"));
    lookup.addBindValue(publicationId.toString());
    if (!lookup.exec())
        return Result::failure(sqlError(QStringLiteral("无法查找发布工程"),
            lookup.lastError(), QStringLiteral("PUBLICATION_COMMIT_LOOKUP_FAILED")));
    if (!lookup.next())
        return Result::failure(error(DbErrorCode::NotFound,
            QStringLiteral("发布任务不存在"), QStringLiteral("PUBLICATION_COMMIT_NOT_FOUND")));
    const QString projectId = lookup.value(0).toString();
    lookup.finish();

    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布确认事务"),
            m_impl->database.lastError(), QStringLiteral("PUBLICATION_COMMIT_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    const auto conflict = [fail]() -> Result {
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("发布来源、节点范围或当前工程版本已变化"),
            QStringLiteral("PUBLICATION_COMMIT_CONFLICT")));
    };
    QSqlQuery projectRow(m_impl->database);
    projectRow.prepare(QStringLiteral(
        "SELECT project_status, active_revision_id, row_version FROM projects "
        "WHERE project_id=? FOR UPDATE"));
    projectRow.addBindValue(projectId);
    if (!projectRow.exec())
        return fail(sqlError(QStringLiteral("无法锁定发布工程"), projectRow.lastError(),
            QStringLiteral("PUBLICATION_COMMIT_PROJECT_READ_FAILED")));
    if (!projectRow.next()) return conflict();
    const QString projectStatus = projectRow.value(0).toString();
    const QString activeRevision = projectRow.value(1).toString();
    const quint64 projectVersion = projectRow.value(2).toULongLong();
    projectRow.finish();

    QSqlQuery taskRow(m_impl->database);
    taskRow.prepare(QStringLiteral(
        "SELECT t.project_id, t.revision_id, t.node_id, "
        "t.expected_actual_revision, t.source_row_version, "
        "t.artifact_row_version, t.model_sha256, t.activation_required, "
        "t.task_status, t.row_version, r.project_id, r.revision_status, "
        "r.row_version, COALESCE(a.source_row_version,b.source_row_version), COALESCE(a.row_version,b.row_version), "
        "COALESCE(a.model_sha256,b.manifest_sha256), COALESCE(a.model_json,b.manifest_bytes), "
        "binding.manifest_sha256,binding.plan_sha256,b.plan_bytes,b.plan_sha256,a.revision_id,b.revision_id,t.artifact_format,r.based_on_revision_id "
        "FROM project_publication_tasks t "
        "JOIN project_revisions r ON r.revision_id=t.revision_id "
        "LEFT JOIN project_node_runtime_artifacts a "
        "ON a.revision_id=t.revision_id AND a.node_id=t.node_id "
        "LEFT JOIN project_runtime_bundles b ON b.revision_id=t.revision_id AND b.node_id=t.node_id "
        "LEFT JOIN project_publication_bundle_bindings binding ON binding.publication_id=t.publication_id "
        "WHERE t.publication_id=? FOR UPDATE"));
    taskRow.addBindValue(publicationId.toString());
    if (!taskRow.exec())
        return fail(sqlError(QStringLiteral("无法锁定发布来源"), taskRow.lastError(),
            QStringLiteral("PUBLICATION_COMMIT_SOURCE_READ_FAILED")));
    if (!taskRow.next()) return conflict();
    const QString revisionId = taskRow.value(1).toString();
    const QString nodeId = taskRow.value(2).toString();
    const QString expectedActual = taskRow.value(3).toString();
    const quint64 sourceVersion = taskRow.value(4).toULongLong();
    const quint64 artifactVersion = taskRow.value(5).toULongLong();
    const QString digest = taskRow.value(6).toString();
    const QByteArray candidateModel=taskRow.value(16).toByteArray();
    const bool isBundle=!taskRow.value(17).isNull();
    const auto bindingManifest=taskRow.value(17).toByteArray(),bindingPlan=taskRow.value(18).toByteArray();
    const auto candidatePlan=taskRow.value(19).toByteArray(),storedPlan=taskRow.value(20).toByteArray();
    const bool legacyPresent=!taskRow.value(21).isNull(),bundlePresent=!taskRow.value(22).isNull();
    const bool activationRequired = taskRow.value(7).toBool();
    const bool sourceValid = taskRow.value(0).toString() == projectId
        && taskRow.value(8).toString()
               == project::publicationTaskStatusName(expectedStatus)
        && taskRow.value(9).toULongLong() == expectedTaskRowVersion
        && taskRow.value(10).toString() == projectId
        && taskRow.value(11).toString() == QStringLiteral("draft")
        && taskRow.value(12).toULongLong() == sourceVersion
        && (activeRevision.isEmpty() || taskRow.value(24).toString() == activeRevision)
        && taskRow.value(13).toULongLong() == sourceVersion
        && taskRow.value(14).toULongLong() == artifactVersion
        && taskRow.value(15).toString() == digest
        && (isBundle ? (taskRow.value(23).toString()==QStringLiteral("bundle_v1")&&bundlePresent&&!legacyPresent&&bindingManifest==digest.toLatin1()&&bindingPlan==storedPlan)
                     : (taskRow.value(23).toString()==QStringLiteral("legacy")&&legacyPresent&&!bundlePresent));
    taskRow.finish();
    if (!sourceValid || revisionId != actualRevisionId || projectVersion != expectedProjectRowVersion
        || activeRevision != expectedActual
        || (projectStatus != QStringLiteral("active")
            && projectStatus != QStringLiteral("pending_activation"))
        || (projectStatus == QStringLiteral("pending_activation")
            && (!activationRequired || !activeRevision.isEmpty())))
        return conflict();

    QSqlQuery batchMember(m_impl->database);batchMember.prepare(QStringLiteral("SELECT batch_id FROM project_publication_batch_nodes WHERE publication_id=?"));batchMember.addBindValue(publicationId.toString());
    if(!batchMember.exec())return fail(sqlError(QStringLiteral("无法核对聚合发布成员"),batchMember.lastError(),QStringLiteral("PUBLICATION_BATCH_MEMBERSHIP_FAILED")));
    if(batchMember.next())return fail(error(DbErrorCode::Conflict,QStringLiteral("聚合成员只能由原批次共同提交"),QStringLiteral("PUBLICATION_BATCH_MEMBER_REQUIRES_BATCH_COMMIT")));batchMember.finish();

    const auto nodes = authoritativePublicationNodes(m_impl->database, projectId, revisionId);
    if (!nodes) return fail(nodes.error());
    if (nodes.value().size() != 1 || !nodes.value().contains(nodeId)) return conflict();

    std::optional<statistics::Plan> pumpPlan;
    const bool witnessedV2 = m_impl->authorizations.value(publicationId.toString()).pumpObservationModelDigest == digest.toLatin1();
    const auto equipmentReferences=validateEquipmentReferences(m_impl->database,projectId,revisionId,nullptr,
        isBundle ? PumpPublicationInput{} : PumpPublicationInput{nodeId,candidateModel,witnessedV2,&pumpPlan});
    if (!equipmentReferences) return fail(equipmentReferences.error());
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        projectId, revisionId);
    if (!forwardingReferences) return fail(forwardingReferences.error());
    if (QCryptographicHash::hash(candidateModel,QCryptographicHash::Sha256).toHex()!=digest.toLatin1())return conflict();
    if(isBundle){
        const auto drawings = validateScreenPublication(m_impl->database, projectId, revisionId);
        if (!drawings) return fail(drawings.error());
        const auto manifest=PowerComm::ForwardWire::decodeRuntimeBundleManifest(candidateModel);
        const auto plan=PowerComm::ForwardWire::decodeRuntimePartitionPlan(candidatePlan);
        if(!manifest||!plan||manifest->projectId!=projectId||manifest->revisionId!=revisionId||manifest->nodeId!=nodeId
            ||manifest->sourceRowVersion!=sourceVersion||manifest->planSha256!=bindingPlan
            ||PowerComm::ForwardWire::runtimePartitionPlanDigest(*plan)!=bindingPlan)return conflict();
        QSqlQuery count(m_impl->database);count.prepare(QStringLiteral("SELECT COUNT(*) FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=?"));count.addBindValue(revisionId);count.addBindValue(nodeId);
        if(!count.exec()||!count.next()||count.value(0).toLongLong()!=manifest->blocks.size())return conflict();count.finish();
        for(qsizetype i=0;i<manifest->blocks.size();++i){
            QSqlQuery block(m_impl->database);block.prepare(QStringLiteral("SELECT CASE WHEN OCTET_LENGTH(block_bytes)<=716800 THEN block_bytes END,block_sha256 FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=?"));
            block.addBindValue(revisionId);block.addBindValue(nodeId);block.addBindValue(i);
            if(!block.exec()||!block.next()||block.value(1).toByteArray()!=manifest->blocks[i].sha256
                ||QCryptographicHash::hash(block.value(0).toByteArray(),QCryptographicHash::Sha256).toHex()!=manifest->blocks[i].sha256)return conflict();
        }
    } else {
        const auto forwardingArtifact=validateForwardingArtifact(m_impl->database,
            projectId,revisionId,nodeId,candidateModel);
        if (!forwardingArtifact) return fail(forwardingArtifact.error());
    }
    const auto controlReferences = validateControlReferences(m_impl->database,projectId,revisionId);
    if (!controlReferences) return fail(controlReferences.error());

    const auto scopePlan=MySqlEquipmentScopeRepository::lookupInstallationPlanInTransaction(
        m_impl->database,projectId,revisionId,publicationId);
    if(!scopePlan)return fail(scopePlan.error());
    if(!scopePlan.value())return conflict();
    const auto actor=m_impl->authorizations.value(publicationId.toString()).actor;
    const auto scopeInstalled=MySqlEquipmentScopeRepository::installInTransaction(m_impl->database,
        projectId,revisionId,scopePlan.value()->planId,publicationId,
        scopePlan.value()->versions.graphVersion,[actor]{return actor;});
    if(!scopeInstalled)return fail(scopeInstalled.error());

    QSqlQuery revisionUpdate(m_impl->database);
    revisionUpdate.prepare(QStringLiteral(
        "UPDATE project_revisions SET revision_status='published', "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND revision_status='draft' AND row_version=?"));
    revisionUpdate.addBindValue(revisionId);
    revisionUpdate.addBindValue(QVariant::fromValue(sourceVersion));
    if (!revisionUpdate.exec())
        return fail(sqlError(QStringLiteral("无法确认已发布修订"), revisionUpdate.lastError(),
            QStringLiteral("PUBLICATION_COMMIT_REVISION_FAILED")));
    if (revisionUpdate.numRowsAffected() != 1) return conflict();
    revisionUpdate.finish();
    if (pumpPlan) {
        const auto installed = installPublishedPumpRun(m_impl->database,*pumpPlan);
        if (!installed) return fail(installed.error());
    }

    QSqlQuery projectUpdate(m_impl->database);
    projectUpdate.prepare(QStringLiteral(
        "UPDATE projects SET project_status='active', active_revision_id=?, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE project_id=? AND row_version=? AND "
        "COALESCE(active_revision_id, '')=?"));
    projectUpdate.addBindValue(revisionId);
    projectUpdate.addBindValue(projectId);
    projectUpdate.addBindValue(QVariant::fromValue(expectedProjectRowVersion));
    projectUpdate.addBindValue(expectedActual);
    if (!projectUpdate.exec())
        return fail(sqlError(QStringLiteral("无法更新工程生效版本"), projectUpdate.lastError(),
            QStringLiteral("PUBLICATION_COMMIT_PROJECT_FAILED")));
    if (projectUpdate.numRowsAffected() != 1) return conflict();
    projectUpdate.finish();

    QSqlQuery taskUpdate(m_impl->database);
    taskUpdate.prepare(QStringLiteral(
        "UPDATE project_publication_tasks SET task_status='completed', "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) "
        "WHERE publication_id=? AND task_status=? "
        "AND row_version=?"));
    taskUpdate.addBindValue(publicationId.toString());
    taskUpdate.addBindValue(project::publicationTaskStatusName(expectedStatus));
    taskUpdate.addBindValue(QVariant::fromValue(expectedTaskRowVersion));
    if (!taskUpdate.exec())
        return fail(sqlError(QStringLiteral("无法完成发布任务"), taskUpdate.lastError(),
            QStringLiteral("PUBLICATION_COMMIT_TASK_FAILED")));
    if (taskUpdate.numRowsAffected() != 1) return conflict();
    taskUpdate.finish();
    const auto auditTask=find(publicationId);
    if(!auditTask)return fail(auditTask.error());
    if(!auditTask.value())return conflict();
    const auto audit=appendPublicationAudit(m_impl->database,*auditTask.value(),u"project.publication.applied",project::publicationTaskStatusName(expectedStatus));
    if(!audit)return fail(audit.error());

    const auto finalScopeAuthorization=MySqlEquipmentScopeRepository::validateInstallationAuthorizationInTransaction(
        m_impl->database,projectId,revisionId,publicationId,[actor]{return actor;});
    if(!finalScopeAuthorization)return fail(finalScopeAuthorization.error());
    const auto cleanupAuthorization = automatic_history::applyPublication(m_impl->database,
        projectId, revisionId, activeRevision, actor, true);
    if (!cleanupAuthorization) return fail(cleanupAuthorization.error());

    if (!m_impl->database.commit())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("发布确认结果未知，请按任务与工程版本查证"),
            QStringLiteral("PUBLICATION_COMMIT_RESULT_UNKNOWN")));
    m_impl->authorizations.remove(publicationId.toString());
    const auto stored = find(publicationId);
    if (!stored || !stored.value())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("无法核实发布确认结果"),
            QStringLiteral("PUBLICATION_COMMIT_VERIFY_UNKNOWN")));
    return Result::success(*stored.value());
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::reconcileObservedSingleNode(
    QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
    QStringView observedRevision, QStringView observedPublication, QByteArrayView observedModelSha256)
{
    return reconcileObservedSingleNodeImpl(publicationId,taskRowVersion,projectRowVersion,
        observedRevision,observedPublication,observedModelSha256,nullptr);
}

DbResult<project::CurrentPublicationSource>
MySqlPublicationTaskRepository::loadReconciliationSourceForStamp(const project::PublicationBundleStamp &stamp)
{
    using Result=DbResult<project::CurrentPublicationSource>;
    const auto task=find(stamp.publicationId);
    if(!task)return Result::failure(task.error());
    if(!task.value())return Result::failure(error(DbErrorCode::NotFound,QStringLiteral("发布任务不存在"),QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND")));
    const auto verified=verifyBundleStamp(stamp);
    if(!verified)return Result::failure(verified.error());
    project::CurrentPublicationSource result;
    result.task=*task.value();result.projectRowVersion=stamp.projectRowVersion;
    result.revisionRowVersion=stamp.sourceRowVersion;
    return Result::success(std::move(result));
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::reconcileObservedBundle(
    const project::PublicationBundleStamp &stamp,
    const PowerComm::ForwardWire::RuntimeBundleBudget &budget,
    const std::shared_ptr<const PowerComm::ForwardWire::RuntimeBundleLease> &lease,
    bool empty, QStringView observedRevision, QStringView observedPublication,
    QByteArrayView observedModelSha256)
{
    using Result=DbResult<project::PublicationTask>;
    if(stamp.taskStatus!=project::PublicationTaskStatus::ActualUnknown || !budget.owns(lease))
        return Result::failure(error(DbErrorCode::Conflict,QStringLiteral("分块发布核查凭据无效"),QStringLiteral("PUBLICATION_BUNDLE_RECONCILE_PROOF_INVALID")));
    return empty ? reconcileObservedEmptyNodeImpl(stamp.publicationId,stamp.taskRowVersion,stamp.projectRowVersion,&stamp)
        : reconcileObservedSingleNodeImpl(stamp.publicationId,stamp.taskRowVersion,stamp.projectRowVersion,
                                         observedRevision,observedPublication,observedModelSha256,&stamp);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::reconcileObservedSingleNodeImpl(
    QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
    QStringView observedRevision, QStringView observedPublication, QByteArrayView observedModelSha256,
    const project::PublicationBundleStamp *stamp)
{
    using Result = DbResult<project::PublicationTask>;
    auto source = [&]() -> DbResult<project::CurrentPublicationSource> {
        if(stamp)return loadReconciliationSourceForStamp(*stamp);
        const auto current=find(publicationId);
        if(!current)return DbResult<project::CurrentPublicationSource>::failure(current.error());
        if(current.value() && current.value()->artifactFormat==QStringLiteral("bundle_v1"))
            return loadCurrentSource(publicationId,project::PublicationTaskStatus::ActualUnknown);
        return loadLegacyReconciliationSource(publicationId);
    }();
    if (!source) return Result::failure(source.error());
    const auto &task = source.value().task;
    const auto conflict = [] {
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("节点实际配置与发布核查证据不一致"),
            QStringLiteral("PUBLICATION_RECONCILE_CONFLICT")));
    };
    if (task.rowVersion != taskRowVersion || source.value().projectRowVersion != projectRowVersion
        || observedModelSha256.size() != 64) return conflict();
    if (observedRevision == task.revisionId) {
        if (observedPublication != task.publicationId || observedModelSha256 != task.modelSha256)
            return conflict();
        return commitApplied(publicationId, taskRowVersion, projectRowVersion,
            observedRevision, project::PublicationTaskStatus::ActualUnknown);
    }
    if (task.expectedActualRevision.isEmpty() || observedRevision != task.expectedActualRevision)
        return conflict();
    // Keep the authoritative baseline CAS and its audit in one transaction.
    // Unknown never transitions on a claim of the revision name alone.
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布核查事务"),
            m_impl->database.lastError(), QStringLiteral("PUBLICATION_RECONCILE_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        if (!m_impl->database.rollback()) m_impl->database.close();
        return Result::failure(std::move(failure));
    };
    const auto lockedHead=MySqlEquipmentScopeRepository::lockHeadInTransaction(m_impl->database,task.projectId);
    if(!lockedHead)return fail(lockedHead.error());
    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "LEFT JOIN project_node_runtime_artifacts a ON a.revision_id=p.active_revision_id AND a.node_id=t.node_id "
        "LEFT JOIN project_runtime_bundles b ON b.revision_id=p.active_revision_id AND b.node_id=t.node_id "
        "SET t.task_status='failed', t.row_version=t.row_version+1, t.updated_at=UTC_TIMESTAMP(6) "
        "WHERE t.publication_id=? AND t.task_status='actual_unknown' AND t.row_version=? "
        "AND p.row_version=? AND p.active_revision_id=t.expected_actual_revision "
        "AND p.active_revision_id=? AND ((a.revision_id IS NOT NULL AND b.revision_id IS NULL AND a.model_sha256=?) "
        "OR (a.revision_id IS NULL AND b.revision_id IS NOT NULL AND b.manifest_sha256=?))"));
    update.addBindValue(publicationId.toString());
    update.addBindValue(QVariant::fromValue(taskRowVersion));
    update.addBindValue(QVariant::fromValue(projectRowVersion));
    update.addBindValue(observedRevision.toString());
    update.addBindValue(QString::fromLatin1(observedModelSha256));
    update.addBindValue(QString::fromLatin1(observedModelSha256));
    if (!update.exec()) return fail(sqlError(QStringLiteral("无法保存发布核查结果"),
        update.lastError(), QStringLiteral("PUBLICATION_RECONCILE_WRITE_FAILED")));
    if (update.numRowsAffected() != 1) return fail(conflict().error());
    update.finish();
    const auto result = find(publicationId);
    if (!result) return fail(result.error());
    if (!result.value()) return fail(error(DbErrorCode::Internal,
        QStringLiteral("无法确认发布核查结果"), QStringLiteral("PUBLICATION_RECONCILE_READ_FAILED")));
    const auto cleared=MySqlEquipmentScopeRepository::clearFailedInstallationInTransaction(m_impl->database,
        task.projectId,task.revisionId,publicationId,task.expectedActualRevision);
    if(!cleared)return fail(cleared.error());
    identity::audit::AuditContext context;
    context.reasonCode = QStringLiteral("CONFIG_STATE_CONFIRMED_PREVIOUS_REVISION");
    const auto audit = appendPublicationAudit(m_impl->database, *result.value(),
        u"project.publication.reconcile", project::publicationTaskStatusName(project::PublicationTaskStatus::ActualUnknown), context);
    if (!audit) return fail(audit.error());
    if (!m_impl->database.commit()) {
        m_impl->database.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("发布核查提交结果未知，请按任务 ID 查证"), QStringLiteral("PUBLICATION_RECONCILE_COMMIT_UNKNOWN")));
    }
    return Result::success(*result.value());
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::reconcileObservedEmptyNode(
    QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion)
{
    return reconcileObservedEmptyNodeImpl(publicationId,taskRowVersion,projectRowVersion,nullptr);
}

DbResult<project::PublicationTask> MySqlPublicationTaskRepository::reconcileObservedEmptyNodeImpl(
    QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
    const project::PublicationBundleStamp *stamp)
{
    using Result = DbResult<project::PublicationTask>;
    auto source = [&]() -> DbResult<project::CurrentPublicationSource> {
        if(stamp)return loadReconciliationSourceForStamp(*stamp);
        const auto current=find(publicationId);
        if(!current)return DbResult<project::CurrentPublicationSource>::failure(current.error());
        if(current.value() && current.value()->artifactFormat==QStringLiteral("bundle_v1"))
            return loadCurrentSource(publicationId,project::PublicationTaskStatus::ActualUnknown);
        return loadLegacyReconciliationSource(publicationId);
    }();
    if (!source) return Result::failure(source.error());
    const auto &task = source.value().task;
    const auto conflict = [] {
        return Result::failure(error(DbErrorCode::Conflict,
            QStringLiteral("节点实际配置与发布核查证据不一致"),
            QStringLiteral("PUBLICATION_RECONCILE_CONFLICT")));
    };
    if(task.rowVersion!=taskRowVersion || source.value().projectRowVersion!=projectRowVersion
        || !task.activationRequired || !task.expectedActualRevision.isEmpty()) return conflict();
    // Keep the authoritative baseline CAS and its audit in one transaction.
    // Unknown never transitions on a claim of the revision name alone.
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始发布核查事务"),
            m_impl->database.lastError(), QStringLiteral("PUBLICATION_RECONCILE_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        if (!m_impl->database.rollback()) m_impl->database.close();
        return Result::failure(std::move(failure));
    };
    const auto lockedHead=MySqlEquipmentScopeRepository::lockHeadInTransaction(m_impl->database,task.projectId);
    if(!lockedHead)return fail(lockedHead.error());
    QSqlQuery update(m_impl->database);
    update.prepare(QStringLiteral(
        "UPDATE project_publication_tasks t JOIN projects p ON p.project_id=t.project_id "
        "SET t.task_status='failed', t.row_version=t.row_version+1, t.updated_at=UTC_TIMESTAMP(6) "
        "WHERE t.publication_id=? AND t.task_status='actual_unknown' AND t.row_version=? "
        "AND p.row_version=? AND p.active_revision_id IS NULL AND p.project_status='pending_activation' "
        "AND t.activation_required=1 AND (t.expected_actual_revision IS NULL OR t.expected_actual_revision='')"));
    update.addBindValue(publicationId.toString());
    update.addBindValue(QVariant::fromValue(taskRowVersion));
    update.addBindValue(QVariant::fromValue(projectRowVersion));
    if (!update.exec()) return fail(sqlError(QStringLiteral("无法保存发布核查结果"),
        update.lastError(), QStringLiteral("PUBLICATION_RECONCILE_WRITE_FAILED")));
    if (update.numRowsAffected() != 1) return fail(conflict().error());
    update.finish();
    const auto result = find(publicationId);
    if (!result) return fail(result.error());
    if (!result.value()) return fail(error(DbErrorCode::Internal,
        QStringLiteral("无法确认发布核查结果"), QStringLiteral("PUBLICATION_RECONCILE_READ_FAILED")));
    const auto cleared=MySqlEquipmentScopeRepository::clearFailedInstallationInTransaction(m_impl->database,
        task.projectId,task.revisionId,publicationId,task.expectedActualRevision);
    if(!cleared)return fail(cleared.error());
    identity::audit::AuditContext context;
    context.reasonCode = QStringLiteral("CONFIG_STATE_CONFIRMED_EMPTY_RUNTIME");
    const auto audit = appendPublicationAudit(m_impl->database, *result.value(),
        u"project.publication.reconcile", project::publicationTaskStatusName(project::PublicationTaskStatus::ActualUnknown), context);
    if (!audit) return fail(audit.error());
    if (!m_impl->database.commit()) {
        m_impl->database.close();
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("发布核查提交结果未知，请按任务 ID 查证"), QStringLiteral("PUBLICATION_RECONCILE_COMMIT_UNKNOWN")));
    }
    return Result::success(*result.value());
}

} // namespace powercommscada::persistence::mysql
