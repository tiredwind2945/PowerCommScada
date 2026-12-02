#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/AlarmMmsSourcePrivate.h"
#include "../infrastructure/ForwardingPersistencePrivate.h"
#include "../infrastructure/ForwardingArtifactPrivate.h"
#include "../infrastructure/PublicationNodeOwnershipPrivate.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"

#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/ProjectRevision.h"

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

QDateTime utcDateTime(const QVariant &value)
{
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

bool validId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

} // namespace

class MySqlNodeRuntimeArtifactRepository::Impl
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
};

MySqlNodeRuntimeArtifactRepository::MySqlNodeRuntimeArtifactRepository(
    std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlNodeRuntimeArtifactRepository::~MySqlNodeRuntimeArtifactRepository() = default;

DbResult<std::unique_ptr<MySqlNodeRuntimeArtifactRepository>>
MySqlNodeRuntimeArtifactRepository::connect(const MySqlProbeConfig &config,
                                            QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlNodeRuntimeArtifactRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(error(DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("MySQL 节点工件仓储连接参数不完整"),
            QStringLiteral("MYSQL_NODE_ARTIFACT_CONFIG_INCOMPLETE")));
    const QString name = QStringLiteral("powercommscada-node-artifact-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(name);
    impl->database = registerMySqlDatabase(name);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlError(QStringLiteral("无法连接 MySQL 节点工件仓储"),
            impl->database.lastError(),
            QStringLiteral("MYSQL_NODE_ARTIFACT_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlError(QStringLiteral("无法设置节点工件仓储 UTC 时区"),
            timezone.lastError(),
            QStringLiteral("MYSQL_NODE_ARTIFACT_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlNodeRuntimeArtifactRepository>(
        new MySqlNodeRuntimeArtifactRepository(std::move(impl))));
}

DbResult<project::NodeRuntimeArtifact>
MySqlNodeRuntimeArtifactRepository::saveFromDraft(
    const project::NodeDraftRuntimeModel &model,
    quint64 expectedArtifactRowVersion)
{
    using Result = DbResult<project::NodeRuntimeArtifact>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-node-artifact-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(model.projectId) || !validId(model.revisionId)
        || !validId(model.nodeId) || model.nodeId == QStringLiteral("unassigned")
        || model.sourceRowVersion == 0
        || expectedArtifactRowVersion == std::numeric_limits<quint64>::max()
        || !project::validateForwardRuntimeModelArtifact(
            model.modelJson, model.modelSha256))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("节点工件参数无效"),
            QStringLiteral("NODE_ARTIFACT_INPUT_INVALID")));
    if (!m_impl->database.transaction())
        return Result::failure(sqlError(QStringLiteral("无法开始节点工件事务"),
            m_impl->database.lastError(), QStringLiteral("NODE_ARTIFACT_BEGIN_FAILED")));
    const auto fail = [this](DbError failure) -> Result {
        m_impl->database.rollback();
        return Result::failure(std::move(failure));
    };
    // Serialize against task creation/dispatch, which also lock the project
    // before the revision. Once a node may have received a publication, its
    // original artifact is evidence and must remain intact for reconciliation.
    QSqlQuery projectRow(m_impl->database);
    projectRow.prepare(QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"));
    projectRow.addBindValue(model.projectId);
    if (!projectRow.exec()) return fail(sqlError(QStringLiteral("无法锁定工程"),
        projectRow.lastError(), QStringLiteral("NODE_ARTIFACT_PROJECT_LOCK_FAILED")));
    if (!projectRow.next()) return fail(error(DbErrorCode::NotFound,
        QStringLiteral("工程不存在"), QStringLiteral("NODE_ARTIFACT_PROJECT_NOT_FOUND")));
    projectRow.finish();
    QSqlQuery unsettled(m_impl->database);
    unsettled.prepare(QStringLiteral(
        "SELECT publication_id FROM project_publication_tasks WHERE project_id=? "
        "AND revision_id=? AND node_id=? AND task_status IN "
        "('preparing','prepared','activating','node_applied_pending_commit','actual_unknown') "
        "ORDER BY created_at, publication_id LIMIT 1 FOR UPDATE"));
    unsettled.addBindValue(model.projectId); unsettled.addBindValue(model.revisionId);
    unsettled.addBindValue(model.nodeId);
    if (!unsettled.exec()) return fail(sqlError(QStringLiteral("无法核对未完成发布"),
        unsettled.lastError(), QStringLiteral("NODE_ARTIFACT_PUBLICATION_READ_FAILED")));
    if (unsettled.next()) {
        const auto publicationId = unsettled.value(0).toString();
        if (!validId(publicationId)) return fail(error(DbErrorCode::InvalidData,
            QStringLiteral("未完成发布任务记录无效"),
            QStringLiteral("NODE_ARTIFACT_PUBLICATION_INVALID")));
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("节点工件属于未完成的发布任务，须先核查原任务。"),
            QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED/") + publicationId));
    }
    unsettled.finish();
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral(
        "SELECT project_id, revision_status, row_version FROM project_revisions "
        "WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(model.revisionId);
    if (!revision.exec())
        return fail(sqlError(QStringLiteral("无法锁定草稿修订"), revision.lastError(),
            QStringLiteral("NODE_ARTIFACT_REVISION_LOCK_FAILED")));
    if (!revision.next())
        return fail(error(DbErrorCode::NotFound, QStringLiteral("工程修订不存在"),
            QStringLiteral("NODE_ARTIFACT_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != model.projectId
        || revision.value(1).toString() != QStringLiteral("draft")
        || revision.value(2).toULongLong() != model.sourceRowVersion)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("节点工件来源草稿已变化或不可编辑"),
            QStringLiteral("NODE_ARTIFACT_SOURCE_CONFLICT")));
    revision.finish();
    QSqlQuery bundles(m_impl->database);
    bundles.prepare("SELECT node_id FROM project_runtime_bundles WHERE revision_id=? LIMIT 1");bundles.addBindValue(model.revisionId);
    if(!bundles.exec())return fail(sqlError("无法核对分块工件",bundles.lastError(),"NODE_ARTIFACT_BUNDLE_READ"));
    if(bundles.next())return fail(error(DbErrorCode::Conflict,"修订已有分块工件，不可混用旧格式","NODE_ARTIFACT_MIXED_FORMATS"));bundles.finish();
    const auto equipment = validateEquipmentReferences(m_impl->database, model.projectId, model.revisionId,
        nullptr, {model.nodeId, model.modelJson});
    if (!equipment) return fail(equipment.error());
    const auto forwardingReferences = validateForwardingReferences(m_impl->database,
        model.projectId, model.revisionId);
    if (!forwardingReferences) return fail(forwardingReferences.error());
    const auto forwardingArtifact=validateForwardingArtifact(m_impl->database,
        model.projectId,model.revisionId,model.nodeId,model.modelJson);
    if (!forwardingArtifact) return fail(forwardingArtifact.error());
    const auto controlReferences = validateControlReferences(m_impl->database,model.projectId,model.revisionId);
    if (!controlReferences) return fail(controlReferences.error());
    const auto owners = authoritativePublicationNodes(m_impl->database, model.projectId, model.revisionId);
    if (!owners) return fail(owners.error());
    if (!owners.value().contains(model.nodeId))
        return fail(error(DbErrorCode::InvalidData,
            QStringLiteral("节点在该草稿中没有启用通道或显式派生输出"),
            QStringLiteral("NODE_ARTIFACT_NODE_UNASSIGNED")));
    QHash<QString,integration::forward_::PublishedInputBinding> candidateInputs;
    integration::forward_::FrameworkAppRuntimeModelValidator adapter;
    if (!adapter.inputBindings(model.modelJson,&candidateInputs))
        return fail(error(DbErrorCode::InvalidData,"节点工件输入模型无效","NODE_ARTIFACT_INPUT_SOURCE_INVALID"));
    if (!alarm_mms_private::referencesMatch(m_impl->database,model.projectId,model.revisionId,model.nodeId,candidateInputs))
        return fail(error(DbErrorCode::InvalidData,"MMS工件与告警输入引用不一致","NODE_ARTIFACT_ALARM_SOURCE_INVALID"));
    QSqlQuery other(m_impl->database);
    other.prepare(QStringLiteral("SELECT model_json FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id<>? AND source_row_version=?"));
    other.addBindValue(model.revisionId);other.addBindValue(model.nodeId);other.addBindValue(QVariant::fromValue(model.sourceRowVersion));
    if (!other.exec()) return fail(sqlError("无法检查跨节点采集来源",other.lastError(),"NODE_ARTIFACT_SOURCE_READ_FAILED"));
    while (other.next()) {
        QHash<QString,integration::forward_::PublishedInputBinding> oldInputs;
        if (!adapter.inputBindings(other.value(0).toByteArray(),&oldInputs))
            return fail(error(DbErrorCode::InvalidData,"同修订其他节点工件输入损坏","NODE_ARTIFACT_OTHER_SOURCE_INVALID"));
        for (auto it=candidateInputs.cbegin();it!=candidateInputs.cend();++it)
            if (oldInputs.contains(it.key())) return fail(error(DbErrorCode::InvalidData,"逻辑点被多个节点采集","NODE_ARTIFACT_MULTIPLE_WRITERS"));
    }
    other.finish();
    QSqlQuery write(m_impl->database);
    if (expectedArtifactRowVersion == 0) {
        write.prepare(QStringLiteral(
            "INSERT INTO project_node_runtime_artifacts "
            "(revision_id, node_id, source_row_version, model_json, model_sha256, "
            "row_version, created_at, updated_at) VALUES (?, ?, ?, ?, ?, 1, "
            "UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
        write.addBindValue(model.revisionId);
        write.addBindValue(model.nodeId);
        write.addBindValue(QVariant::fromValue(model.sourceRowVersion));
        write.addBindValue(model.modelJson);
        write.addBindValue(QString::fromLatin1(model.modelSha256));
    } else {
        write.prepare(QStringLiteral(
            "UPDATE project_node_runtime_artifacts SET source_row_version=?, "
            "model_json=?, model_sha256=?, row_version=row_version+1, "
            "updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND node_id=? "
            "AND row_version=?"));
        write.addBindValue(QVariant::fromValue(model.sourceRowVersion));
        write.addBindValue(model.modelJson);
        write.addBindValue(QString::fromLatin1(model.modelSha256));
        write.addBindValue(model.revisionId);
        write.addBindValue(model.nodeId);
        write.addBindValue(QVariant::fromValue(expectedArtifactRowVersion));
    }
    if (!write.exec())
        return fail(sqlError(QStringLiteral("无法保存节点工件"), write.lastError(),
            QStringLiteral("NODE_ARTIFACT_WRITE_FAILED")));
    if (write.numRowsAffected() != 1)
        return fail(error(DbErrorCode::Conflict,
            QStringLiteral("节点工件行版本已变化"),
            QStringLiteral("NODE_ARTIFACT_ROW_VERSION_CONFLICT")));
    write.finish();
    if (!m_impl->database.commit()) {
        const QSqlError source = m_impl->database.lastError();
        const bool unknown = source.type() == QSqlError::ConnectionError;
        if (!unknown) m_impl->database.rollback();
        return Result::failure(error(
            unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
            unknown ? QStringLiteral("节点工件提交结果未知，请按修订和节点查证")
                    : QStringLiteral("无法提交节点工件事务"),
            QStringLiteral("NODE_ARTIFACT_COMMIT_FAILED")));
    }
    const auto stored = find(model.revisionId, model.nodeId);
    if (!stored) return Result::failure(stored.error());
    if (!stored.value())
        return Result::failure(error(DbErrorCode::CommitResultUnknown,
            QStringLiteral("提交后无法确认节点工件"),
            QStringLiteral("NODE_ARTIFACT_RESULT_UNKNOWN")));
    return Result::success(*stored.value());
}

DbResult<std::optional<project::NodeRuntimeArtifact>>
MySqlNodeRuntimeArtifactRepository::find(QStringView revisionId,
                                         QStringView nodeId)
{
    using Result = DbResult<std::optional<project::NodeRuntimeArtifact>>;
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-node-artifact-repository"));
    if (!thread) return Result::failure(thread.error());
    if (!validId(revisionId) || !validId(nodeId))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("节点工件查询参数无效"),
            QStringLiteral("NODE_ARTIFACT_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.project_id, a.revision_id, a.node_id, a.source_row_version, "
        "a.model_json, a.model_sha256, a.row_version, a.created_at, a.updated_at "
        "FROM project_node_runtime_artifacts a "
        "JOIN project_revisions r ON r.revision_id=a.revision_id "
        "WHERE a.revision_id=? AND a.node_id=?"));
    query.addBindValue(revisionId.toString());
    query.addBindValue(nodeId.toString());
    if (!query.exec())
        return Result::failure(sqlError(QStringLiteral("无法读取节点工件"),
            query.lastError(), QStringLiteral("NODE_ARTIFACT_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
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
    if (!project::validateNodeRuntimeArtifact(artifact))
        return Result::failure(error(DbErrorCode::InvalidData,
            QStringLiteral("数据库节点工件无效"),
            QStringLiteral("NODE_ARTIFACT_RECORD_INVALID")));
    return Result::success(std::move(artifact));
}

} // namespace powercommscada::persistence::mysql
