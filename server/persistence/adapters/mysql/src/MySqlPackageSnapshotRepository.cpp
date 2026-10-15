#include "PackageSnapshotPrivate.h"
#include "MySqlDriverRegistration.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include <QUuid>
#include <QSet>

namespace powercommscada::persistence::mysql {
using namespace package_snapshot;
class MySqlPackageSnapshotRepository::Impl {
public:
    ThreadBoundResource owner;
    QString name;
    QSqlDatabase db;
    ~Impl() { db.close(); db = {}; removeMySqlDatabase(name); }
};
MySqlPackageSnapshotRepository::MySqlPackageSnapshotRepository(std::unique_ptr<Impl> p) : m_impl(std::move(p)) {}
MySqlPackageSnapshotRepository::~MySqlPackageSnapshotRepository() = default;
DbResult<std::unique_ptr<MySqlPackageSnapshotRepository>> MySqlPackageSnapshotRepository::connect(
    const MySqlProbeConfig &config, QStringView password) {
    using R = DbResult<std::unique_ptr<MySqlPackageSnapshotRepository>>;
    if (config.host.trimmed().isEmpty() || !config.port || config.databaseName.trimmed().isEmpty()
        || config.username.trimmed().isEmpty())
        return R::failure({DbErrorCode::InvalidData, QStringLiteral("完整快照数据库连接参数不完整"), QStringLiteral("PACKAGE_SNAPSHOT_CONFIG_INVALID"), false});
    if (!MySqlConnectionProbe::isDriverAvailable())
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"), QStringLiteral("QMYSQL_DRIVER_MISSING"), false});
    auto p = std::make_unique<Impl>(); p->name = QStringLiteral("powercommscada-package-snapshot-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    p->db = registerMySqlDatabase(p->name); p->db.setHostName(config.host); p->db.setPort(config.port);
    p->db.setDatabaseName(config.databaseName); p->db.setConnectOptions(config.connectOptions);
    if (!p->db.open(config.username, password.toString()))
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("无法建立完整快照专用连接"), QStringLiteral("PACKAGE_SNAPSHOT_CONNECT_FAILED"), true});
    QSqlQuery q(p->db);
    if (!q.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("无法设置快照 UTC 时区"), QStringLiteral("PACKAGE_SNAPSHOT_TIMEZONE_FAILED"), false});
    return R::success(std::unique_ptr<MySqlPackageSnapshotRepository>(new MySqlPackageSnapshotRepository(std::move(p))));
}
DbResult<PackageSnapshotResult> MySqlPackageSnapshotRepository::captureInstance(
    const PackageSnapshotSink &sink, const PackageSnapshotOptions &options) {
    using R = DbResult<PackageSnapshotResult>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-package-snapshot"));
    if (!access) return R::failure(access.error());
    try {
        require(bool(sink) && options.maximumRecordBytes && options.maximumRecordBytes <= 128ULL * 1024 * 1024
            && options.maximumRecords && options.maximumTotalBytes >= options.maximumRecordBytes
            && options.timeoutMilliseconds > 0 && options.timeoutMilliseconds <= 3600000,
            QStringLiteral("PACKAGE_SNAPSHOT_OPTIONS_INVALID"));
        require(m_impl->db.isOpen(), QStringLiteral("PACKAGE_SNAPSHOT_CONNECTION_CLOSED"));
        Context c{m_impl->db, sink, options, QDeadlineTimer(options.timeoutMilliseconds)};
        for(const auto &participant:project::productionPackageParticipantDescriptors()) {
            if(!participant.coverage.contains(project::PackageCoverage::FullBackup))continue;
            c.hashes[participant.participantId]=std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
            c.participantCounts.insert(participant.participantId,0);
        }
        c.result.captureId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto command = [&](const QString &sql) {
            c.check(); QSqlQuery q(m_impl->db);
            if (!q.exec(sql)) fail(QStringLiteral("PACKAGE_SNAPSHOT_TRANSACTION_FAILED"), DbErrorCode::Unavailable);
        };
        command(QStringLiteral("SET SESSION TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        command(QStringLiteral("SET SESSION MAX_EXECUTION_TIME = %1").arg(options.timeoutMilliseconds));
        command(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY"));
        c.scan(QStringLiteral("SELECT UTC_TIMESTAMP(6)"), [&](QSqlQuery &q) { c.result.boundaryUtc = utc(q.value(0)); });
        // This closed table inventory is also the explicit schema compatibility
        // boundary. Count reads hold metadata locks through the transaction.
        const QStringList tables{
            "project_engineering_setups", "project_engineering_operations", "projects", "project_revisions", "logical_points", "project_channels", "project_node_runtime_artifacts", "project_publication_tasks", "package_jobs", "recovery_generations", "recovery_chunks",
            "project_screen_scenes", "project_alarm_rules", "project_equipment_directories", "project_equipment_operations",
            "project_forwarding_configs", "project_forwarding_operations", "project_control_targets", "project_control_operations", "control_commands",
            "iam_users", "iam_password_credentials", "iam_roles", "iam_role_permissions", "iam_role_delegable_permissions",
            "iam_subject_role_scope_bindings", "iam_system_subjects", "iam_project_users", "iam_project_roles", "iam_administration_audit",
            "realtime_point_checkpoints", "history_samples", "event_input_streams", "event_inputs", "event_consumer_checkpoints", "history_event_samples",
            "alarm_runtime_states", "alarm_transitions", "alarm_recovery_records", "alarm_recovery_anchors", "alarm_recovery_anchor_points", "alarm_recovery_checkpoints",
            "iam_sessions", "powercommscada_schema_migrations", "powercommscada_schema_migration_runs"};
        const QSet<QString> required(tables.begin(), tables.end()); QSet<QString> found;
        c.scan(QStringLiteral("SELECT TABLE_NAME,ENGINE FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND TABLE_TYPE='BASE TABLE' ORDER BY TABLE_NAME"),
            [&](QSqlQuery &q) {
                const auto name = q.value(0).toString();
                require(required.contains(name), QStringLiteral("PACKAGE_SNAPSHOT_UNKNOWN_TABLE"));
                require(q.value(1).toString().compare(QStringLiteral("InnoDB"), Qt::CaseInsensitive) == 0,
                    QStringLiteral("PACKAGE_SNAPSHOT_NON_TRANSACTIONAL_TABLE")); found.insert(name);
            });
        require(found == required, QStringLiteral("PACKAGE_SNAPSHOT_SCHEMA_INCOMPLETE"));
        for (const auto &table : tables) {
            quint64 count = 0;
            c.scan(QStringLiteral("SELECT COUNT(*) FROM `") + table + QStringLiteral("`"), [&](QSqlQuery &q) { count = number(q.value(0)); });
            c.result.tableCounts.append({table, count, table != QStringLiteral("iam_sessions") && !table.startsWith(QStringLiteral("powercommscada_schema_"))});
        }
        // Inspect lengths before requesting any binary/JSON value from QMYSQL.
        // Identifiers below are compile-time adapter metadata, never user input.
        const QVector<QPair<QString,QString>> blobs{
            {"recovery_generations","immutable_header"},{"recovery_chunks","ciphertext"},{"recovery_chunks","nonce"},{"recovery_chunks","tag"},
            {"project_revisions","forward_runtime_model"},{"logical_points","iec104_inputs"},{"logical_points","history_policy"},
            {"project_channels","protocol_config"},{"project_node_runtime_artifacts","model_json"},{"project_screen_scenes","scene_json"},
            {"project_alarm_rules","conditions_json"},{"project_equipment_directories","directory_json"},{"project_forwarding_configs","configuration_json"},
            {"project_control_targets","targets_json"},{"project_control_operations","result_json"},{"control_commands","command_json"},
            {"iam_password_credentials","salt"},{"iam_password_credentials","derived_key"},{"iam_administration_audit","detail_json"},
            {"realtime_point_checkpoints","snapshot_bytes"},{"history_samples","sample_bytes"},{"event_inputs","event_bytes"},
            {"event_consumer_checkpoints","state_bytes"},{"history_event_samples","sample_bytes"},{"alarm_runtime_states","state_json"},
            {"alarm_transitions","transition_json"},{"alarm_recovery_records","record_json"},{"alarm_recovery_anchors","anchor_json"},
            {"alarm_recovery_anchors","record_bytes"},{"alarm_recovery_anchor_points","point_bytes"},{"alarm_recovery_anchor_points","rules_json"},
            {"alarm_recovery_checkpoints","record_json"}};
        for(const auto &[table,column]:blobs)c.scan(QStringLiteral("SELECT COALESCE(MAX(OCTET_LENGTH(`")+column+QStringLiteral("`)),0) FROM `")+table+QStringLiteral("`"),[&](QSqlQuery &q){
            if(number(q.value(0))>options.maximumRecordBytes)fail(QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT"),DbErrorCode::CapacityExceeded);
        });
        const auto migrations = loadMySqlMigrations(); require(bool(migrations), QStringLiteral("PACKAGE_SNAPSHOT_MIGRATION_RESOURCES_INVALID"));
        qsizetype index = 0;
        c.scan(QStringLiteral("SELECT logical_version,migration_id,checksum,phase FROM powercommscada_schema_migrations ORDER BY logical_version"), [&](QSqlQuery &q) {
            require(index < migrations.value().size(), QStringLiteral("PACKAGE_SNAPSHOT_SCHEMA_VERSION_UNSUPPORTED"));
            const auto &m = migrations.value().at(index++);
            require(number(q.value(0)) == m.logicalVersion && q.value(1).toString() == m.migrationId
                && q.value(2).toByteArray() == m.checksum() && q.value(3).toString() == migrationPhaseName(m.phase),
                QStringLiteral("PACKAGE_SNAPSHOT_SCHEMA_VERSION_UNSUPPORTED"));
            c.result.sourceSchemaVersion = m.logicalVersion;
        });
        require(index == migrations.value().size(), QStringLiteral("PACKAGE_SNAPSHOT_MIGRATION_INCOMPLETE"));
        // The captured configuration and identity catalogs must retain their
        // storage-level reference closure; historical audit references can
        // legitimately outlive their subjects and are not checked here.
        const QStringList brokenReferences{
            QStringLiteral("SELECT 1 FROM project_revisions r LEFT JOIN project_revisions b ON b.revision_id=r.based_on_revision_id AND b.project_id=r.project_id WHERE r.based_on_revision_id IS NOT NULL AND r.based_on_revision_id<>'' AND b.revision_id IS NULL LIMIT 1"),
            QStringLiteral("SELECT 1 FROM projects p LEFT JOIN project_revisions r ON r.revision_id=p.active_revision_id AND r.project_id=p.project_id AND r.revision_status='published' WHERE p.active_revision_id IS NOT NULL AND p.active_revision_id<>'' AND r.revision_id IS NULL LIMIT 1"),
            QStringLiteral("SELECT 1 FROM iam_subject_role_scope_bindings b LEFT JOIN iam_users u ON u.user_id=b.subject_id WHERE b.subject_type='human_user' AND u.user_id IS NULL LIMIT 1"),
            QStringLiteral("SELECT 1 FROM iam_subject_role_scope_bindings b LEFT JOIN iam_system_subjects s ON s.system_id=b.subject_id AND s.project_id=b.project_id WHERE b.subject_type='system' AND s.system_id IS NULL LIMIT 1")};
        for (const auto &sql : brokenReferences)
            c.scan(sql, [&](QSqlQuery &) { fail(QStringLiteral("PACKAGE_SNAPSHOT_REFERENCE_INCOMPLETE")); });
        captureEngineering(c); captureIdentity(c); captureData(c); captureRuntime(c); capturePackageJobs(c); captureRecoveryIsolation(c);
        const QMap<QString,QString> directCoverage{
            {"projects","project.metadata"},{"project_revisions","project.revisions"},{"logical_points","project.logicalPoints"},{"package_jobs","project.packageJobs"},
            {"project_channels","project.channels"},{"project_node_runtime_artifacts","project.nodeRuntimeArtifacts"},{"project_publication_tasks","project.publicationTasks"},
            {"project_screen_scenes","screens.scenes"},{"project_alarm_rules","alarm.rules"},{"project_equipment_directories","equipment.directory"},
            {"project_engineering_setups","project.engineeringSetups"},{"project_engineering_operations","project.engineeringOperations"},
            {"project_equipment_operations","equipment.operations"},{"project_forwarding_configs","project.forwardingConfiguration"},{"project_forwarding_operations","project.forwardingOperations"},
            {"project_control_targets","control.targets"},{"project_control_operations","control.targetOperations"},{"control_commands","control.commands"},
            {"iam_users","identity.accounts"},{"iam_roles","identity.authorization"},{"iam_system_subjects","identity.systemSubjects"},{"iam_administration_audit","identity.administrationAudit"},
            {"realtime_point_checkpoints","realtime.pointCheckpoints"},{"history_samples","history.samples"},{"event_input_streams","event.inputStreamCheckpoints"},
            {"event_inputs","event.inputs"},{"event_consumer_checkpoints","event.consumerCheckpoints"},{"history_event_samples","history.eventSamples"},
            {"alarm_runtime_states","alarm.runtimeStates"},{"alarm_transitions","alarm.transitions"},{"alarm_recovery_records","alarm.recoveryRecords"},
            {"alarm_recovery_anchors","alarm.recoveryAnchors"},{"alarm_recovery_checkpoints","alarm.recoveryCheckpoints"}};
        for(const auto &table:c.result.tableCounts){
            if(!table.payloadIncluded)continue;
            const auto participant=directCoverage.constFind(table.tableName);
            const auto observed=participant!=directCoverage.cend()?c.participantCounts.value(*participant)
                :table.tableName==QStringLiteral("iam_subject_role_scope_bindings")?c.result.identitySnapshot.bindingCount:c.observedTableRows.value(table.tableName);
            require(observed==table.recordCount,QStringLiteral("PACKAGE_SNAPSHOT_TABLE_COVERAGE_MISMATCH"));
        }
        for (const auto &[id, hash] : c.hashes) {
            if (id == QStringLiteral("event.inputStreamCheckpoints") && c.participantCounts.value(id)) continue; // nonempty streams have exact per-stream positions.
            project::PackageWatermarkSummary watermark;
            watermark.participantId = id; watermark.recordCount = c.participantCounts.value(id); watermark.contentSha256 = hash->result().toHex();
            c.result.watermarks.append(watermark);
        }
        for (auto &project : c.result.projects) project.configurationSha256 = c.projectHashes.at(project.projectId)->result().toHex();
        c.result.identitySnapshot.contentSha256 = c.identityHash.result().toHex();
        c.result.identitySnapshot.authzVectorSha256 = c.authzHash.result().toHex();
        command(QStringLiteral("COMMIT")); m_impl->db.close(); return R::success(std::move(c.result));
    } catch (const Failure &f) {
        m_impl->db.rollback(); m_impl->db.close(); return R::failure(f.error);
    } catch (...) {
        m_impl->db.rollback(); m_impl->db.close();
        return R::failure({DbErrorCode::Internal, QStringLiteral("完整实例快照已中止"), QStringLiteral("PACKAGE_SNAPSHOT_INTERNAL_FAILURE"), false});
    }
}
}
