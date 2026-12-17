#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QFile>
#include <QResource>

void initializePowerCommScadaMySqlMigrationResources()
{
    Q_INIT_RESOURCE(powercommscada_mysql_migrations);
    Q_INIT_RESOURCE(powercommscada_event_migrations);
    Q_INIT_RESOURCE(powercommscada_event_consumer_migrations);
    Q_INIT_RESOURCE(powercommscada_screen_migrations);
    Q_INIT_RESOURCE(powercommscada_alarm_migrations);
    Q_INIT_RESOURCE(powercommscada_equipment_migrations);
    Q_INIT_RESOURCE(powercommscada_equipment_scope_migrations);
    Q_INIT_RESOURCE(powercommscada_identity_administration_migrations);
    Q_INIT_RESOURCE(powercommscada_identity_audit_hardening_migrations);
    Q_INIT_RESOURCE(powercommscada_forwarding_migrations);
    Q_INIT_RESOURCE(powercommscada_control_migrations);
    Q_INIT_RESOURCE(powercommscada_package_job_migrations);
    Q_INIT_RESOURCE(powercommscada_recovery_isolation_migrations);
    Q_INIT_RESOURCE(powercommscada_engineering_migrations);
    Q_INIT_RESOURCE(powercommscada_auxiliary_increment_migrations);
    Q_INIT_RESOURCE(powercommscada_statistics_migrations);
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
    const auto alarmRules = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0020_alarm_rules.sql"));
    const auto alarmStates = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0021_alarm_runtime_states.sql"));
    const auto alarmTransitions = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0021_alarm_transitions.sql"));
    if (!alarmRules || !alarmStates || !alarmTransitions)
        return DbResult<QVector<MigrationDefinition>>::failure(!alarmRules ? alarmRules.error()
            : !alarmStates ? alarmStates.error() : alarmTransitions.error());
    migrations.push_back(MigrationDefinition{20, QStringLiteral("0020-alarm-rules"), MigrationPhase::Expand,
        {alarmRules.value()}, QStringLiteral("保留告警规则与工程修订，核对草稿引用和迁移审计后重试"), true});
    migrations.push_back(MigrationDefinition{21, QStringLiteral("0021-alarm-runtime"), MigrationPhase::Expand,
        {alarmStates.value(), alarmTransitions.value()}, QStringLiteral("保留告警状态、转换及确认，不能将恢复检查点当作实时同步"), true});
    const auto alarmRecovery = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0022_alarm_recovery_records.sql"));
    if (!alarmRecovery) return DbResult<QVector<MigrationDefinition>>::failure(alarmRecovery.error());
    migrations.push_back(MigrationDefinition{22, QStringLiteral("0022-alarm-recovery"), MigrationPhase::Expand,
        {alarmRecovery.value()}, QStringLiteral("保留原始输入、隔离重建记录和消费检查点，不恢复为当前告警或执行资格"), true});
    const auto anchors = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0023_alarm_recovery_anchors.sql"));
    const auto anchorPoints = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0023_alarm_recovery_anchor_points.sql"));
    if (!anchors || !anchorPoints)
        return DbResult<QVector<MigrationDefinition>>::failure(!anchors ? anchors.error() : anchorPoints.error());
    migrations.push_back(MigrationDefinition{23, QStringLiteral("0023-alarm-recovery-anchors"), MigrationPhase::Expand,
        {anchors.value(),anchorPoints.value()}, QStringLiteral("保留快照与事件游标映射、原规则指纹和点范围索引；恢复仍只作为陈旧历史证据"), true});
    const auto alarmCheckpoints = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0024_alarm_recovery_checkpoints.sql"));
    if (!alarmCheckpoints) return DbResult<QVector<MigrationDefinition>>::failure(alarmCheckpoints.error());
    migrations.push_back(MigrationDefinition{24, QStringLiteral("0024-alarm-recovery-checkpoints"), MigrationPhase::Expand,
        {alarmCheckpoints.value()}, QStringLiteral("保留同步边界后冻结的原告警状态、计时与确认；禁止用最新状态补配旧边界或恢复当前执行资格"), true});
    const auto alarmHistoryIndex = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0025_alarm_transition_history_index.sql"));
    if (!alarmHistoryIndex) return DbResult<QVector<MigrationDefinition>>::failure(alarmHistoryIndex.error());
    migrations.push_back(MigrationDefinition{25, QStringLiteral("0025-alarm-transition-history-index"), MigrationPhase::Expand,
        {alarmHistoryIndex.value()}, QStringLiteral("保留全部原告警转换、确认与 ordinal；核对查询索引和迁移审计后重试，不清空历史"), true});
    const auto equipmentDirectories = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0026_equipment_directories.sql"));
    const auto equipmentOperations = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0026_equipment_operations.sql"));
    if (!equipmentDirectories || !equipmentOperations)
        return DbResult<QVector<MigrationDefinition>>::failure(!equipmentDirectories ? equipmentDirectories.error() : equipmentOperations.error());
    migrations.push_back(MigrationDefinition{26, QStringLiteral("0026-equipment-directories"), MigrationPhase::Expand,
        {equipmentDirectories.value(), equipmentOperations.value()}, QStringLiteral("保留设备目录、修订和操作幂等记录，核对迁移审计后重试"), true});
    QStringList administrationStatements;
    for (const QString &file : {QStringLiteral("0027_01_identity_system_subjects.sql"),
                               QStringLiteral("0027_02_identity_administration_audit.sql"),
                               QStringLiteral("0027_03_identity_project_users.sql"),
                               QStringLiteral("0027_04_identity_project_roles.sql"),
                               QStringLiteral("0027_05_identity_project_users_backfill.sql"),
                               QStringLiteral("0027_06_identity_project_roles_backfill.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        administrationStatements.push_back(statement.value());
    }
    migrations.push_back(MigrationDefinition{27, QStringLiteral("0027-identity-administration"), MigrationPhase::Expand,
        administrationStatements, QStringLiteral("保留系统主体、工程归属与全部审计；回填包含停用绑定，失败核对迁移审计后重试，不清空旧授权或审计"), true});
    const auto forwardingConfigurations = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0028_forwarding_configurations.sql"));
    const auto forwardingOperations = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0028_forwarding_operations.sql"));
    if (!forwardingConfigurations || !forwardingOperations)
        return DbResult<QVector<MigrationDefinition>>::failure(!forwardingConfigurations ? forwardingConfigurations.error() : forwardingOperations.error());
    migrations.push_back(MigrationDefinition{28, QStringLiteral("0028-forwarding-configurations"), MigrationPhase::Expand,
        {forwardingConfigurations.value(), forwardingOperations.value()}, QStringLiteral("保留中心转发草稿、修订及持久操作记录，核对迁移审计和引用后重试，不以保存替代节点应用"), true});
    QStringList hardeningStatements;
    for (const QString &file : {QStringLiteral("0029_01_identity_delegable_permissions.sql"),
                               QStringLiteral("0029_02_01_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_02_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_03_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_04_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_05_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_06_legacy_permission_compatibility.sql"),
                               QStringLiteral("0029_02_identity_delegable_permissions_backfill.sql"),
                               QStringLiteral("0029_03_shared_audit_context.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        hardeningStatements.push_back(statement.value());
    }
    migrations.push_back(MigrationDefinition{29, QStringLiteral("0029-identity-audit-hardening"), MigrationPhase::Expand,
        hardeningStatements, QStringLiteral("保留全部身份与审计，先核对兼容权限和委派回填，再核对审计context列；旧审计无摘要须标明证据缺口，禁止清空或伪造可信历史"), true});
    QStringList controlStatements;
    for (const QString &file : {QStringLiteral("0030_01_control_targets.sql"),
                               QStringLiteral("0030_02_control_operations.sql"),
                               QStringLiteral("0030_03_control_commands.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        controlStatements.push_back(statement.value());
    }
    migrations.push_back(MigrationDefinition{30, QStringLiteral("0030-control-targets-commands"), MigrationPhase::Expand,
        controlStatements, QStringLiteral("保留控制目标、命令、审批及审计证据；重启已派发未终结命令仅置结果未知，备份恢复命令只作归档，不恢复执行资格"), true});
    const auto packageJobs = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0031_package_jobs.sql"));
    if (!packageJobs) return DbResult<QVector<MigrationDefinition>>::failure(packageJobs.error());
    migrations.push_back(MigrationDefinition{31, QStringLiteral("0031-package-jobs"), MigrationPhase::Expand,
        {packageJobs.value()}, QStringLiteral("保留任务和摘要；核对迁移记录后重试，任务恢复只置中断，不恢复密文工件、授权或执行资格"), true});
    QStringList isolationStatements;
    for (const auto &file : {QStringLiteral("0032_01_package_job_states.sql"), QStringLiteral("0032_02_package_job_evidence.sql"),
                            QStringLiteral("0032_03_recovery_generations.sql"), QStringLiteral("0032_04_recovery_chunks.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        isolationStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{32, QStringLiteral("0032-recovery-isolation"), MigrationPhase::Expand,
        isolationStatements, QStringLiteral("保留隔离代与所有已写密文块；核对迁移步骤后人工恢复DDL，中断任务不自动续写、不登记待启用工程、不修改活跃配置"), true});
    QStringList engineeringStatements;
    for (const auto &file : {QStringLiteral("0033_01_engineering_setups.sql"), QStringLiteral("0033_02_engineering_operations.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        engineeringStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{33, QStringLiteral("0033-engineering-onboarding"), MigrationPhase::Expand,
        engineeringStatements, QStringLiteral("保留工程输入、原始附件、稳定生成来源与操作凭证；核对迁移记录后重试，禁止通过重建工程或清空点表处理失败"), true});
    const auto pdfCapacity=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0034_01_pdf_engineering_capacity.sql"));
    if(!pdfCapacity)return DbResult<QVector<MigrationDefinition>>::failure(pdfCapacity.error());
    migrations.push_back(MigrationDefinition{34,QStringLiteral("0034-pdf-engineering-capacity"),MigrationPhase::Expand,
        {pdfCapacity.value()},QStringLiteral("保留全部工程输入；迁移前备份，失败后核对列类型与容量约束，不截断PDF原件"),true});
    const auto recoveryCapacity=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0035_01_recovery_record_capacity.sql"));
    if(!recoveryCapacity)return DbResult<QVector<MigrationDefinition>>::failure(recoveryCapacity.error());
    migrations.push_back(MigrationDefinition{35,QStringLiteral("0035-recovery-record-capacity"),MigrationPhase::Expand,
        {recoveryCapacity.value()},QStringLiteral("保留全部隔离代与密文块；迁移前备份，失败后核对record_bytes和chunk_count约束，不改旧迁移摘要、不截断原载荷、不重放任务"),true});
    QStringList controlRecovery;
    for(const auto &file:{QStringLiteral("0036_01_control_resource_guards.sql"),QStringLiteral("0036_02_control_recovery_records.sql"),QStringLiteral("0036_03_control_recovery_resource_index.sql")}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+file);
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        controlRecovery.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{36,QStringLiteral("0036-control-recovery"),MigrationPhase::Expand,controlRecovery,
        QStringLiteral("保留原控制命令与未知占用；资源占用启动时核对重建，证据不足保持协议控制隔离，不自动解除或重发"),true});
    QStringList scopeStatements;
    for (const auto &file : {QStringLiteral("0037_01_point_assignment_sets.sql"), QStringLiteral("0037_02_point_assignments.sql"),
        QStringLiteral("0037_03_scope_security_heads.sql"), QStringLiteral("0037_04_scope_graphs.sql"),
        QStringLiteral("0037_05_scope_plans.sql"), QStringLiteral("0037_06_scope_operations.sql"),
        QStringLiteral("0037_07_scope_security_points.sql"), QStringLiteral("0037_08_scope_match_policy.sql"), QStringLiteral("0037_09_scope_match_policy_check.sql")}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        scopeStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{37, QStringLiteral("0037-equipment-scope-safety"), MigrationPhase::Expand,
        scopeStatements, QStringLiteral("保留独立点主归属、当前安全头与墓碑、计划确认和回执；旧绑定保持exact_v1，未确认或安装未知禁止开放新祖先权限"), true});
    for (const auto version : {38, 39, 40}) {
        const QStringList files = version == 38
            ? QStringList{"0038_01_calculation_configs.sql", "0038_02_calculation_operations.sql"}
            : version == 39 ? QStringList{"0039_recovery_observation_streams.sql", "0039_recovery_observation_inputs.sql", "0039_recovery_observation_boundaries.sql", "0039_recovery_observation_operations.sql", "0039_recovery_observation_installations.sql"}
            : QStringList{"0040_01_history_retention_heads.sql", "0040_02_history_retention_pins.sql",
                "0040_03_history_retention_operations.sql", "0040_04_history_retention_baselines.sql"};
        QStringList statements;
        for (const auto &file : files) {
            const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + file);
            if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
            statements.append(statement.value());
        }
        migrations.push_back(MigrationDefinition{quint32(version),
            version == 38 ? QStringLiteral("0038-calculation-configurations") : version == 39
                ? QStringLiteral("0039-recovery-observations") : QStringLiteral("0040-history-retention"),
            MigrationPhase::Expand, statements,
            QStringLiteral("保留计算配置、观测流和操作证据；核对迁移审计后重试，不自动计算投运或安装恢复状态"), true});
    }
    const auto calculatedHistory = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0041_calculated_history_samples.sql"));
    if(!calculatedHistory)return DbResult<QVector<MigrationDefinition>>::failure(calculatedHistory.error());
    migrations.push_back(MigrationDefinition{41,QStringLiteral("0041-calculated-history"),MigrationPhase::Expand,
        {calculatedHistory.value()},QStringLiteral("保留计算历史原始证据和旧采集历史；不得通过伪造节点身份转换数据"),true});
    const auto calculatedAlarm = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0042_calculated_alarm_rule_sources.sql"));
    if(!calculatedAlarm)return DbResult<QVector<MigrationDefinition>>::failure(calculatedAlarm.error());
    migrations.push_back(MigrationDefinition{42,QStringLiteral("0042-calculated-alarm-source"),MigrationPhase::Expand,
        {calculatedAlarm.value()},QStringLiteral("旧采集告警保留来源；计算规则使用显式中心来源，不生成设备绑定"),true});
    QStringList batchStatements;
    for(const auto &file:{"0043_01_publication_batch_batches.sql","0043_02_publication_batch_nodes.sql","0043_03_publication_batch_operations.sql"}){
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());batchStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{43,QStringLiteral("0043-publication-batches"),MigrationPhase::Expand,batchStatements,
        QStringLiteral("保留批次及逐节点回执；未知只查原任务，SQL已完成不得重发激活，运行证明须重新取得"),true});
    for(const auto version:{44,45}){
        const QStringList files=version==44?QStringList{"0044_observation_record_versions.sql","0044_observation_mono_heads.sql","0044_observation_mono_boundaries.sql"}
            :QStringList{"0045_01_history_retention_policies.sql","0045_02_history_retention_raw_heads.sql","0045_03_history_retention_raw_baselines.sql","0045_04_history_retention_tasks.sql","0045_05_history_retention_chunks.sql","0045_06_history_retention_producers.sql","0045_07_history_retention_producer_inputs.sql","0045_08_history_retention_fixed_pins.sql","0045_09_event_inputs_ingestion.sql","0045_10_recovery_observation_inputs_ingestion.sql","0045_11_history_retention_evidence.sql","0045_12_history_retention_tasks_index.sql","0045_13_history_retention_chunks_index.sql","0045_14_history_retention_producer_inputs_index.sql","0045_15_history_retention_fixed_pins_index.sql","0045_16_history_retention_commands.sql","0045_17_alarm_recovery_retained_source.sql"};
        QStringList statements;for(const auto &file:files){const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+file);
            if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());statements.append(statement.value());}
        migrations.push_back(MigrationDefinition{quint32(version),version==44?QStringLiteral("0044-observation-mono-clock"):QStringLiteral("0045-protected-retention-tasks"),MigrationPhase::Expand,statements,
            QStringLiteral("保留原始流时钟与水位证据；默认不删除，不因迁移获得恢复安装或任务执行资格"),true});
    }
    const auto stateSemantics = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0046_logical_point_state_semantics.sql"));
    if (!stateSemantics) return DbResult<QVector<MigrationDefinition>>::failure(stateSemantics.error());
    migrations.push_back(MigrationDefinition{46, QStringLiteral("0046-point-state-semantics"), MigrationPhase::Expand,
        {stateSemantics.value()}, QStringLiteral("保留原工程和历史；旧点状态含义保持未配置，核对迁移记录后重试"), true});
    const auto inspections=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0047_engineering_inspections.sql"));
    if(!inspections)return DbResult<QVector<MigrationDefinition>>::failure(inspections.error());
    migrations.push_back(MigrationDefinition{47,QStringLiteral("0047-engineering-inspections"),MigrationPhase::Expand,
        {inspections.value()},QStringLiteral("检查任务仅保留资料版本与进度；重启不会自动执行、生成或发布"),true});
    const auto screenOps=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0048_screen_operations.sql"));
    if(!screenOps)return DbResult<QVector<MigrationDefinition>>::failure(screenOps.error());
    migrations.push_back(MigrationDefinition{48,QStringLiteral("0048-screen-operations"),MigrationPhase::Expand,
        {screenOps.value()},QStringLiteral("画面批次与结果同事务；未知查原号，不自动重发"),true});
    QStringList stagingStatements;
    for(const auto &file:{"0049_01_engineering_staging_tasks.sql","0049_02_engineering_staged_rows.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());stagingStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{49,QStringLiteral("0049-engineering-staging"),MigrationPhase::Expand,stagingStatements,QStringLiteral("候选与草稿隔离；恢复不自动生成或下发"),true});
    QStringList partitionStatements;
    for(const auto &file:{"0050_01_partition_checkpoints.sql","0050_02_runtime_bundles.sql","0050_03_runtime_bundle_blocks.sql","0050_04_publication_bundle_bindings.sql","0050_05_publication_format_columns.sql","0050_06_publication_format_backfill.sql","0050_07_publication_old_fk_drop.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());partitionStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{50,QStringLiteral("0050-partition-runtime"),MigrationPhase::Expand,
        partitionStatements,QStringLiteral("分块工件完整提交才可发布；检查点恢复为陈旧，不自动激活"),true});
    QStringList reportStatements;
    for(const auto &file:{"0051_01_report_tasks.sql","0051_02_report_chunks.sql","0051_03_report_audit.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());reportStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{51,QStringLiteral("0051-runtime-reports"),MigrationPhase::Expand,reportStatements,QStringLiteral("报表任务恢复为中断；不自动重新生成"),true});
    QStringList nodeCredentialStatements;
    for (const auto &file : {"0052_01_forward_node_credentials.sql", "0052_02_forward_node_project_grants.sql"}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + QString::fromLatin1(file));
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        nodeCredentialStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{52, QStringLiteral("0052-forward-node-credentials"), MigrationPhase::Expand,
        nodeCredentialStatements, QStringLiteral("登记默认为关闭；迁移和恢复不自动赋予节点信任，核对迁移记录后重试"), true});
    const auto baselineStatement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0053_engineering_point_baselines.sql"));
    if(!baselineStatement)return DbResult<QVector<MigrationDefinition>>::failure(baselineStatement.error());
    migrations.push_back(MigrationDefinition{53,QStringLiteral("0053-engineering-point-baselines"),MigrationPhase::Expand,
        {baselineStatement.value()},QStringLiteral("逐点来源基线与草稿同事务提交；不改变运行修订"),true});
    QStringList partitionBatchStatements;
    for(const auto &file:{"0054_01_partition_batch_count.sql","0054_02_partition_batch_count.sql","0054_03_partition_batch_count.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());partitionBatchStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{54,QStringLiteral("0054-partition-publication-batches"),MigrationPhase::Expand,
        partitionBatchStatements,QStringLiteral("保留旧批次输入数；分区批次独立保存总数，不改旧任务、不自动派发或就绪"),true});
    QStringList capacityStatements;
    for(const auto &file:{"0055_01_engineering_setup_blob.sql","0055_02_engineering_setup_size.sql",
                         "0055_03_forwarding_config_blob.sql","0055_04_forwarding_config_size.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());capacityStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{55,QStringLiteral("0055-quick-generation-capacity"),MigrationPhase::Expand,
        capacityStatements,QStringLiteral("采集快捷生成扩至四万行、转发配置扩至六十四MiB；不修改既有数据，首次大容量保存前需确认数据库与网络预算"),true});
    QStringList legacyArtifactStatements;
    for(const auto &file:{"0056_01_node_runtime_artifact_blob.sql","0056_02_node_runtime_artifact_size.sql","0056_03_revision_runtime_blob.sql","0056_04_batch_legacy_input_count.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());legacyArtifactStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{56,QStringLiteral("0056-runtime-artifact-capacity"),MigrationPhase::Expand,
        legacyArtifactStatements,QStringLiteral("扩展运行工件存储容量；不修改既有工件或自动发布"),true});
    const auto historySelectionStatement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0057_history_selection_operation.sql"));
    if(!historySelectionStatement)return DbResult<QVector<MigrationDefinition>>::failure(historySelectionStatement.error());
    migrations.push_back(MigrationDefinition{57,QStringLiteral("0057-history-selection-operation"),MigrationPhase::Expand,
        {historySelectionStatement.value()},QStringLiteral("为历史选点操作回执增加独立操作类型，不修改已有历史或发布状态"),true});
    QStringList systemInfoStatements;
    for (const auto &file : {"0058_01_system_info_permission.sql", "0058_02_system_info_delegation.sql", "0058_03_system_info_version.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());systemInfoStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{58,QStringLiteral("0058-system-info-permission"),MigrationPhase::Expand,
        systemInfoStatements,QStringLiteral("为现有完整内置管理员授予系统信息只读及委派权限，并刷新授权版本；普通角色和已恢复的受限管理员不扩权"),true});
    QStringList scopeCapacityStatements;
    for (const auto &file : {"0059_01_scope_graph_capacity.sql", "0059_02_scope_plan_capacity.sql", "0059_03_forwarding_config_size.sql"}) {
        const auto statement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/")+QString::fromLatin1(file));
        if(!statement)return DbResult<QVector<MigrationDefinition>>::failure(statement.error());scopeCapacityStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{59,QStringLiteral("0059-scope-graph-capacity"),MigrationPhase::Expand,
        scopeCapacityStatements,QStringLiteral("扩大安全图、安全计划与转发配置存储，不修改既有数据或授权"),true});
    const auto partitionCapacityStatement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0060_partition_batch_capacity.sql"));
    if(!partitionCapacityStatement)return DbResult<QVector<MigrationDefinition>>::failure(partitionCapacityStatement.error());
    migrations.push_back(MigrationDefinition{60,QStringLiteral("0060-partition-batch-capacity"),MigrationPhase::Expand,
        {partitionCapacityStatement.value()},QStringLiteral("扩展分区批次点数约束，不更改旧批次、发布状态或授权"),true});
    QStringList singleModelCapacityStatements;
    for (const auto &file : {"0061_01_node_runtime_artifact_size.sql", "0061_02_recovery_record_capacity.sql"}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + QString::fromLatin1(file));
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        singleModelCapacityStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{61, QStringLiteral("0061-single-model-capacity"), MigrationPhase::Expand,
        singleModelCapacityStatements, QStringLiteral("扩大单体运行工件及恢复记录容量，保留现有数据与权限"), true});
    const auto forwardImportStatement=loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0062_forward_configuration_import.sql"));
    if(!forwardImportStatement)return DbResult<QVector<MigrationDefinition>>::failure(forwardImportStatement.error());
    migrations.push_back(MigrationDefinition{62,QStringLiteral("0062-forward-configuration-import"),MigrationPhase::Expand,
        {forwardImportStatement.value()},QStringLiteral("为采集转发配置导入回执增加独立操作类型"),true});
    QStringList ruleCapacityStatements;
    for (const auto &file : {"0063_01_calculation_capacity.sql", "0063_02_event_state_capacity.sql", "0063_03_anchor_capacity.sql", "0063_04_anchor_rules_capacity.sql", "0063_05_operation_capacity.sql", "0063_06_installation_capacity.sql", "0063_07_mono_head_capacity.sql", "0063_08_mono_boundary_capacity.sql"}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + QString::fromLatin1(file));
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        ruleCapacityStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{63, QStringLiteral("0063-rule-capacity"), MigrationPhase::Expand,
        ruleCapacityStatements, QStringLiteral("扩展告警和计算配置、恢复证据容量，保留既有记录和授权"), true});
    QStringList deviceOperationStatements;
    for (const auto &file : {"0064_01_control_items.sql", "0064_02_control_device_index.sql", "0064_03_control_operation_capacity.sql"}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + QString::fromLatin1(file));
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        deviceOperationStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{64, QStringLiteral("0064-control-items"), MigrationPhase::Expand,
        deviceOperationStatements, QStringLiteral("增加修订内逐项控制配置存储；保留旧配置、执行证据和默认关闭策略"), true});
    QStringList statisticsStatements;
    for (const auto &file : {"0065_01_runs.sql", "0065_02_batches.sql", "0065_03_intervals.sql", "0065_04_edges.sql", "0065_05_totals.sql"}) {
        const auto statement = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/") + QString::fromLatin1(file));
        if (!statement) return DbResult<QVector<MigrationDefinition>>::failure(statement.error());
        statisticsStatements.append(statement.value());
    }
    migrations.push_back(MigrationDefinition{65, QStringLiteral("0065-equipment-statistics"), MigrationPhase::Expand,
        statisticsStatements, QStringLiteral("保存设备统计分段、原始输入、水位与累计；迁移和恢复不自动启用统计或继续旧状态计时"), true});
    const auto automaticHistory = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0066_history_automatic_cleanup.sql"));
    if (!automaticHistory) return DbResult<QVector<MigrationDefinition>>::failure(automaticHistory.error());
    migrations.push_back(MigrationDefinition{66, QStringLiteral("0066-history-automatic-cleanup"), MigrationPhase::Expand,
        {automaticHistory.value()}, QStringLiteral("新增发布授权与自动清理水位存储，既有工程保持关闭"), true});
    const auto pointOrder = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0067_logical_point_maintenance_order.sql"));
    if (!pointOrder) return DbResult<QVector<MigrationDefinition>>::failure(pointOrder.error());
    migrations.push_back(MigrationDefinition{67, QStringLiteral("0067-logical-point-maintenance-order"), MigrationPhase::Expand,
        {pointOrder.value()}, QStringLiteral("独立保存维护列表顺序，不改变采集地址或逻辑点标识"), true});
    const auto liveSoe = loadStatement(QStringLiteral(":/powercommscada/migrations/mysql/0068_soe_live_ingress_time.sql"));
    if (!liveSoe) return DbResult<QVector<MigrationDefinition>>::failure(liveSoe.error());
    migrations.push_back(MigrationDefinition{68, QStringLiteral("0068-soe-live-ingress-time"), MigrationPhase::Expand,
        {liveSoe.value()}, QStringLiteral("保留真实 SOE 中心入站时间；旧记录和恢复包不补造入站时间"), true});
    return DbResult<QVector<MigrationDefinition>>::success(std::move(migrations));
}

}  // namespace powercommscada::persistence::mysql
