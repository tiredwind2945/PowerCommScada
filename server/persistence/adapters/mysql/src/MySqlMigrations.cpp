#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QFile>
#include <QResource>

void initializePowerCommScadaMySqlMigrationResources()
{
    Q_INIT_RESOURCE(powercommscada_mysql_migrations);
    Q_INIT_RESOURCE(powercommscada_event_migrations);
    Q_INIT_RESOURCE(powercommscada_event_consumer_migrations);
    Q_INIT_RESOURCE(powercommscada_screen_migrations);
}

namespace powercommscada::persistence::mysql {
namespace {

DbResult<QString> loadStatement(QStringView resourceName)
{
    QFile resource(resourceName.toString());
    if (!resource.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return DbResult<QString>::failure(DbError{
            DbErrorCode::Internal,
            QStringLiteral("无法读取内置 MySQL 迁移 %1").arg(resourceName),
            QStringLiteral("MYSQL_MIGRATION_RESOURCE_MISSING"),
            false,
        });
    }
    const QString statement = QString::fromUtf8(resource.readAll()).trimmed();
    if (statement.isEmpty()) {
        return DbResult<QString>::failure(DbError{
            DbErrorCode::Internal,
            QStringLiteral("内置 MySQL 迁移内容为空：%1").arg(resourceName),
            QStringLiteral("MYSQL_MIGRATION_RESOURCE_EMPTY"),
            false,
        });
    }
    return DbResult<QString>::success(statement);
}

}  // namespace

DbResult<QVector<MigrationDefinition>> loadMySqlMigrations()
{
    initializePowerCommScadaMySqlMigrationResources();
    const auto project = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0001_project.sql"));
    if (!project)
        return DbResult<QVector<MigrationDefinition>>::failure(project.error());
    const auto identityUsers = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0002_01_identity_users.sql"));
    if (!identityUsers)
        return DbResult<QVector<MigrationDefinition>>::failure(identityUsers.error());
    const auto identityCredentials = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0002_02_identity_credentials.sql"));
    if (!identityCredentials)
        return DbResult<QVector<MigrationDefinition>>::failure(identityCredentials.error());
    const auto identityRoles = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0003_01_identity_roles.sql"));
    if (!identityRoles)
        return DbResult<QVector<MigrationDefinition>>::failure(identityRoles.error());
    const auto identityRolePermissions = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0003_02_identity_role_permissions.sql"));
    if (!identityRolePermissions)
        return DbResult<QVector<MigrationDefinition>>::failure(
            identityRolePermissions.error());
    const auto identityScopeBindings = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0003_03_identity_scope_bindings.sql"));
    if (!identityScopeBindings)
        return DbResult<QVector<MigrationDefinition>>::failure(
            identityScopeBindings.error());
    const auto identitySessions = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0004_identity_sessions.sql"));
    if (!identitySessions)
        return DbResult<QVector<MigrationDefinition>>::failure(identitySessions.error());
    const auto projectRevisions = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0005_project_revisions.sql"));
    if (!projectRevisions)
        return DbResult<QVector<MigrationDefinition>>::failure(projectRevisions.error());
    const auto logicalPoints = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0006_logical_points.sql"));
    if (!logicalPoints)
        return DbResult<QVector<MigrationDefinition>>::failure(logicalPoints.error());
    const auto channels = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0007_project_channels.sql"));
    if (!channels)
        return DbResult<QVector<MigrationDefinition>>::failure(channels.error());
    const auto forwardRuntime = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0008_revision_forward_runtime.sql"));
    if (!forwardRuntime)
        return DbResult<QVector<MigrationDefinition>>::failure(forwardRuntime.error());
    const auto channelConfig = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0009_channel_protocol_config.sql"));
    if (!channelConfig)
        return DbResult<QVector<MigrationDefinition>>::failure(channelConfig.error());
    const auto pointInputs = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0010_logical_point_iec104_inputs.sql"));
    if (!pointInputs)
        return DbResult<QVector<MigrationDefinition>>::failure(pointInputs.error());
    const auto nodeRuntime = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0011_node_runtime_artifacts.sql"));
    if (!nodeRuntime)
        return DbResult<QVector<MigrationDefinition>>::failure(nodeRuntime.error());
    const auto publicationTasks = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0012_publication_tasks.sql"));
    if (!publicationTasks)
        return DbResult<QVector<MigrationDefinition>>::failure(publicationTasks.error());
    const auto publicationStatusDrop = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0013_publication_task_lifecycle_01_drop_check.sql"));
    if (!publicationStatusDrop)
        return DbResult<QVector<MigrationDefinition>>::failure(publicationStatusDrop.error());
    const auto publicationStatusAdd = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0013_publication_task_lifecycle_02_add_check.sql"));
    if (!publicationStatusAdd)
        return DbResult<QVector<MigrationDefinition>>::failure(publicationStatusAdd.error());
    const auto pointCheckpoint = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0014_realtime_point_checkpoints.sql"));
    if (!pointCheckpoint)
        return DbResult<QVector<MigrationDefinition>>::failure(pointCheckpoint.error());
    const auto historySamples = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0015_history_samples.sql"));
    if (!historySamples)
        return DbResult<QVector<MigrationDefinition>>::failure(historySamples.error());
    const auto historyPolicy = loadStatement(
        QStringLiteral(":/powercommscada/migrations/mysql/0016_logical_point_history_policy.sql"));
    if (!historyPolicy)
        return DbResult<QVector<MigrationDefinition>>::failure(historyPolicy.error());

    QVector<MigrationDefinition> migrations;
    migrations.push_back(MigrationDefinition{
        1,
        QStringLiteral("0001-project-metadata"),
        MigrationPhase::Expand,
        {project.value()},
        QStringLiteral("保留已创建的 projects 表，核对结构后重试；若确认从未写入业务数据，可人工删除空表"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        2,
        QStringLiteral("0002-identity-user-credentials"),
        MigrationPhase::Expand,
        {identityUsers.value(), identityCredentials.value()},
        QStringLiteral("保留已创建的身份表；核对两个表、外键和迁移运行审计后再重试，禁止只删除其中一个已承载数据的表"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        3,
        QStringLiteral("0003-identity-authorization"),
        MigrationPhase::Expand,
        {identityRoles.value(), identityRolePermissions.value(),
         identityScopeBindings.value()},
        QStringLiteral("保留已创建的角色、权限和绑定表；按失败步骤核对外键与数据后重试，禁止删除已有授权记录来伪造成功"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        4,
        QStringLiteral("0004-identity-sessions"),
        MigrationPhase::Expand,
        {identitySessions.value()},
        QStringLiteral("保留已创建的会话表并核对迁移记录；会话不可从工程包恢复，结构失败时不得改存原始令牌"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        5,
        QStringLiteral("0005-project-revisions"),
        MigrationPhase::Expand,
        {projectRevisions.value()},
        QStringLiteral("保留工程修订表并核对工程外键、版本唯一约束和迁移审计后重试；不得删除已有草稿"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        6,
        QStringLiteral("0006-logical-points"),
        MigrationPhase::Expand,
        {logicalPoints.value()},
        QStringLiteral("保留逻辑点表并核对修订外键和迁移审计后重试；不得删除已有草稿点位"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        7,
        QStringLiteral("0007-project-channels"),
        MigrationPhase::Expand,
        {channels.value()},
        QStringLiteral("保留通道公共元数据表并核对修订外键与迁移审计；不得删除已有草稿通道"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        8,
        QStringLiteral("0008-revision-forward-runtime-artifact"),
        MigrationPhase::Expand,
        {forwardRuntime.value()},
        QStringLiteral("保留工程修订与现有工件数据，核对新增列及迁移审计后重试；不得删除已有草稿"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        9,
        QStringLiteral("0009-channel-protocol-config"),
        MigrationPhase::Expand,
        {channelConfig.value()},
        QStringLiteral("保留通道表及现有数据，核对协议参数列和迁移审计后重试；不得删除已有草稿通道"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        10,
        QStringLiteral("0010-logical-point-iec104-inputs"),
        MigrationPhase::Expand,
        {pointInputs.value()},
        QStringLiteral("保留逻辑点与现有值，核对输入绑定列和迁移审计后重试；不得删除已有草稿点位"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        11,
        QStringLiteral("0011-node-runtime-artifacts"),
        MigrationPhase::Expand,
        {nodeRuntime.value()},
        QStringLiteral("保留工程修订及已建节点工件，核对新表和迁移审计后重试；不得清空已有运行模型"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        12,
        QStringLiteral("0012-publication-tasks"),
        MigrationPhase::Expand,
        {publicationTasks.value()},
        QStringLiteral("保留节点工件与已建发布任务，核对新表和迁移审计后重试；不得伪造任务授权"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        13,
        QStringLiteral("0013-publication-task-lifecycle"),
        MigrationPhase::Expand,
        {publicationStatusDrop.value(), publicationStatusAdd.value()},
        QStringLiteral("若约束已删除但新约束未建，先核验所有任务状态，再补建约束并核对迁移审计；不得清空任务"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        14,
        QStringLiteral("0014-realtime-point-checkpoints"),
        MigrationPhase::Expand,
        {pointCheckpoint.value()},
        QStringLiteral("保留已建实时检查点表，核对工程外键及迁移审计后重试；不得伪造已持久确认水位"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        15,
        QStringLiteral("0015-history-samples"),
        MigrationPhase::Expand,
        {historySamples.value()},
        QStringLiteral("保留已有历史样本，核对主键、点位时间索引和迁移审计后重试；不得清空历史记录"),
        true,
    });
    migrations.push_back(MigrationDefinition{
        16,
        QStringLiteral("0016-logical-point-history-policy"),
        MigrationPhase::Expand,
        {historyPolicy.value()},
        QStringLiteral("保留逻辑点和历史样本，核对策略列及迁移审计后重试；不得清空已发布点位"),
        true,
    });
    const auto eventStreams = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0017_event_streams.sql"));
    const auto eventRecords = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0017_event_records.sql"));
    if (!eventStreams || !eventRecords)
        return DbResult<QVector<MigrationDefinition>>::failure(!eventStreams ? eventStreams.error() : eventRecords.error());
    migrations.push_back(MigrationDefinition{17, QStringLiteral("0017-event-inputs"), MigrationPhase::Expand,
        {eventStreams.value(), eventRecords.value()}, QStringLiteral("保留事件输入及去重水位，核对迁移后重试"), true});
    const auto consumers = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0018_event_consumer_checkpoints.sql"));
    const auto eventHistory = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0018_history_event_samples.sql"));
    if (!consumers || !eventHistory)
        return DbResult<QVector<MigrationDefinition>>::failure(!consumers ? consumers.error() : eventHistory.error());
    migrations.push_back(MigrationDefinition{18, QStringLiteral("0018-event-consumer-history"), MigrationPhase::Expand,
        {consumers.value(), eventHistory.value()}, QStringLiteral("保留事件输入、历史样本与消费者状态；恢复时从原始输入重建检查点，不信任领先水位"), true});
    const auto scenes = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0019_screen_scenes.sql"));
    if (!scenes) return DbResult<QVector<MigrationDefinition>>::failure(scenes.error());
    migrations.push_back(MigrationDefinition{19, QStringLiteral("0019-screen-scenes"), MigrationPhase::Expand,
        {scenes.value()}, QStringLiteral("保留画面、资源及工程修订，核对新表和迁移审计后重试"), true});
    return DbResult<QVector<MigrationDefinition>>::success(std::move(migrations));
}

}  // namespace powercommscada::persistence::mysql
