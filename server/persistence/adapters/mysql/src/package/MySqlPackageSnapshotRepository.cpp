#include "powercommscada/project/AutomaticHistoryPackageCodec.h"
#include "PackageSnapshotPrivate.h"
#include "InstanceStoragePrivate.h"
#include "InstanceStorageImagePrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "../infrastructure/RecoveryObservationStoragePrivate.h"
#include "PackageSnapshotRetentionPrivate.h"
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
    p->db.setDatabaseName(config.databaseName);
    QStringList options;for(const auto &part:config.connectOptions.split(';',Qt::SkipEmptyParts))
        if(!part.startsWith("MYSQL_OPT_CONNECT_TIMEOUT=")&&!part.startsWith("MYSQL_OPT_READ_TIMEOUT=")&&!part.startsWith("MYSQL_OPT_WRITE_TIMEOUT=")&&!part.startsWith("MYSQL_OPT_RECONNECT="))options.append(part);
    options.append({"MYSQL_OPT_CONNECT_TIMEOUT=5","MYSQL_OPT_READ_TIMEOUT=5","MYSQL_OPT_WRITE_TIMEOUT=5","MYSQL_OPT_RECONNECT=FALSE"});
    p->db.setConnectOptions(options.join(';'));
    if (!p->db.open(config.username, password.toString()))
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("无法建立完整快照专用连接"), QStringLiteral("PACKAGE_SNAPSHOT_CONNECT_FAILED"), true});
    QSqlQuery q(p->db);
    if (!q.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("无法设置快照 UTC 时区"), QStringLiteral("PACKAGE_SNAPSHOT_TIMEZONE_FAILED"), false});
    // Bound an orphaned capture session even when a broken network prevents
    // the server from observing the client's close immediately. These session
    // limits require no business-table writes or elevated account privileges.
    if (!q.exec(QStringLiteral("SET SESSION wait_timeout=60, net_read_timeout=5, net_write_timeout=5")))
        return R::failure({DbErrorCode::Unavailable, QStringLiteral("无法设置快照连接释放期限"), QStringLiteral("PACKAGE_SNAPSHOT_SESSION_LIMITS_FAILED"), false});
    return R::success(std::unique_ptr<MySqlPackageSnapshotRepository>(new MySqlPackageSnapshotRepository(std::move(p))));
}
namespace package_snapshot {
PackageSnapshotResult captureCurrentStorage(QSqlDatabase &db,const PackageSnapshotSink &sink,const PackageSnapshotOptions &options,std::function<void()> boundaryCheck) {
    require(bool(sink) && options.maximumRecordBytes && options.maximumRecordBytes <= 384ULL * 1024 * 1024
        && options.maximumRecords && options.maximumTotalBytes >= options.maximumRecordBytes
        && options.timeoutMilliseconds > 0 && options.timeoutMilliseconds <= 3600000,
        QStringLiteral("PACKAGE_SNAPSHOT_OPTIONS_INVALID"));
    require(db.isOpen(), QStringLiteral("PACKAGE_SNAPSHOT_CONNECTION_CLOSED"));
    Context c{db, sink, options, QDeadlineTimer(options.timeoutMilliseconds)};
    c.boundaryCheck=std::move(boundaryCheck);
    for(const auto &participant:project::productionPackageParticipantDescriptors()) {
        if(!participant.coverage.contains(project::PackageCoverage::FullBackup))continue;
        c.hashes[participant.participantId]=std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
        c.participantCounts.insert(participant.participantId,0);
    }
    c.result.captureId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    c.scan(QStringLiteral("SELECT UTC_TIMESTAMP(6)"), [&](QSqlQuery &q) { c.result.boundaryUtc = utc(q.value(0)); });
    // This closed table inventory is also the explicit schema compatibility
    // boundary. Count reads hold metadata locks through the transaction.
    const auto &tables=instanceStorageTables();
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
        // Resource guard keys are a derived serialization index; historical
        // occupancy/release/execution data is fully captured by control.recovery.
        c.result.tableCounts.append({table, count, table != QStringLiteral("iam_sessions")
            &&table!=QStringLiteral("control_resource_guards")&&!table.startsWith(QStringLiteral("powercommscada_schema_"))});
    }
    // Inspect lengths before requesting any binary/JSON value from QMYSQL.
    // Identifiers below are compile-time adapter metadata, never user input.
    const QVector<QPair<QString,QString>> blobs{
        {"project_engineering_point_baselines","point_json"},{"project_engineering_point_baselines","origin_json"},{"project_screen_operations","result_json"},{"project_engineering_staging_tasks","record_json"},{"project_engineering_staged_rows","record_json"},{"project_engineering_inspections","record_json"},{"recovery_generations","immutable_header"},{"recovery_chunks","ciphertext"},{"recovery_chunks","nonce"},{"recovery_chunks","tag"},
        {"project_scope_graphs","graph_json"},{"project_scope_plans","plan_json"},{"project_scope_operations","receipt_json"},
        {"project_revisions","forward_runtime_model"},{"logical_points","iec104_inputs"},{"logical_points","history_policy"},{"logical_points","state_semantics"},
        {"project_channels","protocol_config"},{"project_node_runtime_artifacts","model_json"},{"project_screen_scenes","scene_json"},
        {"project_alarm_rules","conditions_json"},{"project_equipment_directories","directory_json"},{"project_forwarding_configs","configuration_json"},
        {"project_control_items","record_json"},{"project_control_targets","targets_json"},{"project_control_operations","result_json"},{"control_commands","command_json"},{"control_recovery_records","record_json"},
        {"iam_password_credentials","salt"},{"iam_password_credentials","derived_key"},{"iam_administration_audit","detail_json"},
        {"project_runtime_bundles","plan_bytes"},{"project_runtime_bundles","manifest_bytes"},{"project_runtime_bundle_blocks","block_bytes"},{"realtime_partition_checkpoints","record_bytes"},{"realtime_point_checkpoints","snapshot_bytes"},{"history_samples","sample_bytes"},{"calculated_history_samples","sample_bytes"},{"event_inputs","event_bytes"},
        {"history_retention_heads","record_bytes"},{"history_retention_pins","record_bytes"},
        {"history_retention_operations","record_bytes"},{"history_retention_baselines","record_bytes"},
        {"project_publication_batch_nodes","applied_proof"},{"project_publication_batch_nodes","ready_proof"},{"project_publication_batch_operations","receipt_json"},
        {"recovery_observation_streams","source_positions_bytes"},{"observation_mono_heads","checkpoint_bytes"},{"observation_mono_boundaries","checkpoint_bytes"},
        {"observation_mono_boundaries","anchor_bytes"},{"observation_mono_boundaries","snapshot_bytes"},
        {"history_retention_policies","record_bytes"},{"history_retention_raw_heads","record_bytes"},{"history_retention_raw_baselines","record_bytes"},
        {"history_retention_tasks","record_bytes"},{"history_retention_chunks","record_bytes"},{"history_retention_producers","record_bytes"},
        {"history_retention_producer_inputs","record_bytes"},{"history_retention_fixed_pins","record_bytes"},{"history_retention_evidence","record_bytes"},{"history_retention_commands","record_bytes"},
        {"event_consumer_checkpoints","state_bytes"},{"history_event_samples","sample_bytes"},{"alarm_runtime_states","state_json"},
        {"alarm_transitions","transition_json"},{"alarm_recovery_records","record_json"},{"alarm_recovery_anchors","anchor_json"},
        {"alarm_recovery_anchors","record_bytes"},{"alarm_recovery_anchor_points","point_bytes"},{"alarm_recovery_anchor_points","rules_json"},
        {"alarm_recovery_checkpoints","record_json"},{"project_calculation_configs","configuration_json"},{"recovery_observation_streams","context_bytes"},{"recovery_observation_inputs","record_bytes"},{"recovery_observation_boundaries","boundary_json"},{"recovery_observation_operations","operation_json"},{"recovery_observation_installations","installation_json"}};
    for(const auto &[table,column]:blobs){
        auto length=QStringLiteral("OCTET_LENGTH(`")+column+QStringLiteral("`)");
        // Preflight both the stored and canonical bytes before calling the
        // sink. Capture still decodes and validates every observation.
        if(table==u"recovery_observation_inputs"&&column==u"record_bytes")
            length=QStringLiteral("GREATEST(")+length+QLatin1Char(',')
                +observation_storage::canonicalSizeSql(u"record_bytes")+QLatin1Char(')');
        c.scan(QStringLiteral("SELECT COALESCE(MAX(")+length+QStringLiteral("),0) FROM `")+table+QStringLiteral("`"),[&](QSqlQuery &q){
            if(number(q.value(0))>options.maximumRecordBytes)
                fail(QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT"),DbErrorCode::CapacityExceeded);
        });
    }
    c.scan(QStringLiteral("SELECT COALESCE(MAX(OCTET_LENGTH(state_semantics)),0) FROM logical_points"),[&](QSqlQuery &q){
        if(number(q.value(0))>1024)fail(QStringLiteral("PACKAGE_SNAPSHOT_SOURCE_BLOB_LIMIT"),DbErrorCode::CapacityExceeded);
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
        QStringLiteral("SELECT 1 FROM project_revisions project_revisions_r LEFT JOIN project_revisions project_revisions_b ON project_revisions_b.revision_id=project_revisions_r.based_on_revision_id AND project_revisions_b.project_id=project_revisions_r.project_id WHERE project_revisions_r.based_on_revision_id IS NOT NULL AND project_revisions_r.based_on_revision_id<>'' AND project_revisions_b.revision_id IS NULL LIMIT 1"),
        QStringLiteral("SELECT 1 FROM projects projects_p LEFT JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=projects_p.active_revision_id AND project_revisions_r.project_id=projects_p.project_id AND project_revisions_r.revision_status='published' WHERE projects_p.active_revision_id IS NOT NULL AND projects_p.active_revision_id<>'' AND project_revisions_r.revision_id IS NULL LIMIT 1"),
        QStringLiteral("SELECT 1 FROM iam_subject_role_scope_bindings iam_subject_role_scope_bindings_b LEFT JOIN iam_users iam_users_u ON iam_users_u.user_id=iam_subject_role_scope_bindings_b.subject_id WHERE iam_subject_role_scope_bindings_b.subject_type='human_user' AND iam_users_u.user_id IS NULL LIMIT 1"),
        QStringLiteral("SELECT 1 FROM iam_subject_role_scope_bindings iam_subject_role_scope_bindings_b LEFT JOIN iam_system_subjects iam_system_subjects_s ON iam_system_subjects_s.system_id=iam_subject_role_scope_bindings_b.subject_id AND iam_system_subjects_s.project_id=iam_subject_role_scope_bindings_b.project_id WHERE iam_subject_role_scope_bindings_b.subject_type='system' AND iam_system_subjects_s.system_id IS NULL LIMIT 1")};
    for (const auto &sql : brokenReferences)
        c.scan(sql, [&](QSqlQuery &) { fail(QStringLiteral("PACKAGE_SNAPSHOT_REFERENCE_INCOMPLETE")); });
    captureForwardNodes(c); captureStatistics(c); captureReports(c); captureEngineering(c); captureCalculations(c); capturePublicationBatches(c); captureEquipmentScope(c); captureIdentity(c); captureData(c); captureHistoryRetention(c); captureRetentionTasks(c); captureRuntime(c); captureRecoveryObservations(c); captureObservationMono(c); capturePackageJobs(c); captureRecoveryIsolation(c);
    c.scan(QStringLiteral("SELECT project_id,revision_id,authorized_by,retention_days,enabled,cursor_point_id,"
        "last_batch_id,next_eligible_at,last_success_at,deleted_rows FROM history_automatic_cleanup ORDER BY project_id"), [&](QSqlQuery &q) {
        const auto projectId=q.value(0).toString(), revision=q.value(1).toString();
        const auto optionalTime=[&](int index) {
            return q.value(index).isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(utc(q.value(index)).toString(Qt::ISODateWithMs));
        };
        const QJsonObject record{{"schemaVersion",1},{"projectId",projectId},{"revisionId",revision},
            {"authorizedBy",q.value(2).toString()},{"retentionDays",q.value(3).toInt()},{"enabled",q.value(4).toBool()},
            {"cursorPointId",q.value(5).toString()},{"lastBatchId",q.value(6).toString()},
            {"nextEligibleAt",optionalTime(7)},{"lastSuccessAt",optionalTime(8)},
            {"deletedRows",QString::number(q.value(9).toULongLong())}};
        require(c.projectIndex.contains(projectId) && project::AutomaticHistoryPackageCodec::valid(record),
            QStringLiteral("PACKAGE_AUTOMATIC_HISTORY_INVALID"));
        c.write(QStringLiteral("history.automaticCleanup"),QJsonDocument(record).toJson(QJsonDocument::Compact));
    });
    const QMap<QString,QString> directCoverage{
        {"history_automatic_cleanup","history.automaticCleanup"},
        {"equipment_statistics_runs","statistics.runs"},
        {"equipment_statistics_batches","statistics.batches"},
        {"equipment_statistics_intervals","statistics.intervals"},
        {"equipment_statistics_edges","statistics.edges"},
        {"equipment_statistics_totals","statistics.totals"},

        {"forward_node_credentials","forward.credentials"},{"forward_node_project_grants","forward.projectGrants"},
        {"projects","project.metadata"},{"project_revisions","project.revisions"},{"logical_points","project.logicalPoints"},{"package_jobs","project.packageJobs"},
        {"project_channels","project.channels"},{"project_node_runtime_artifacts","project.nodeRuntimeArtifacts"},{"project_publication_tasks","project.publicationTasks"},
        {"project_screen_operations","screens.operations"},{"project_screen_scenes","screens.scenes"},{"project_alarm_rules","alarm.rules"},{"project_equipment_directories","equipment.directory"},
        {"project_engineering_point_baselines","project.engineeringPointBaselines"},{"project_engineering_staging_tasks","project.engineeringStagingTasks"},{"report_tasks","report.tasks"},{"report_chunks","report.chunks"},{"report_audit","report.audit"},{"project_engineering_staged_rows","project.engineeringStagedRows"},{"project_engineering_inspections","project.engineeringInspections"},{"project_engineering_setups","project.engineeringSetups"},{"project_engineering_operations","project.engineeringOperations"},
        {"project_equipment_operations","equipment.operations"},{"project_forwarding_configs","project.forwardingConfiguration"},{"project_forwarding_operations","project.forwardingOperations"},
        {"project_control_items","control.targets"},{"project_control_targets","control.targets"},{"project_control_operations","control.targetOperations"},{"control_commands","control.commands"},{"control_recovery_records","control.recovery"},
        {"iam_users","identity.accounts"},{"iam_roles","identity.authorization"},{"iam_system_subjects","identity.systemSubjects"},{"iam_administration_audit","identity.administrationAudit"},
        {"project_runtime_bundles","project.runtimeBundles"},{"project_runtime_bundle_blocks","project.runtimeBundleBlocks"},{"project_publication_bundle_bindings","project.publicationBundleBindings"},{"realtime_partition_checkpoints","realtime.partitionCheckpoints"},{"realtime_point_checkpoints","realtime.pointCheckpoints"},{"history_samples","history.samples"},{"calculated_history_samples","history.calculatedSamples"},{"event_input_streams","event.inputStreamCheckpoints"},
        {"event_inputs","event.inputs"},{"event_consumer_checkpoints","event.consumerCheckpoints"},{"history_event_samples","history.eventSamples"},
        {"alarm_runtime_states","alarm.runtimeStates"},{"alarm_transitions","alarm.transitions"},{"alarm_recovery_records","alarm.recoveryRecords"},
        {"alarm_recovery_anchors","alarm.recoveryAnchors"},{"alarm_recovery_checkpoints","alarm.recoveryCheckpoints"},
        {"observation_mono_heads","alarm.observationMonoHeads"},{"observation_mono_boundaries","alarm.observationMonoBoundaries"},
        {"project_calculation_configs","project.calculationConfiguration"},{"project_calculation_operations","project.calculationOperations"},{"recovery_observation_streams","alarm.recoveryObservationStreams"},{"recovery_observation_inputs","alarm.recoveryObservations"},{"recovery_observation_boundaries","alarm.recoveryObservationBoundaries"},{"recovery_observation_operations","alarm.recoveryObservationOperations"},{"recovery_observation_installations","alarm.recoveryObservationInstallations"}};
    for(const auto &table:c.result.tableCounts){
        if(!table.payloadIncluded)continue;
        const auto participant=directCoverage.constFind(table.tableName);
        const auto observed=participant!=directCoverage.cend()?c.participantCounts.value(*participant)
            :table.tableName==QStringLiteral("iam_subject_role_scope_bindings")?c.result.identitySnapshot.bindingCount:c.observedTableRows.value(table.tableName);
        require(observed==table.recordCount,QStringLiteral("PACKAGE_SNAPSHOT_TABLE_COVERAGE_MISMATCH"));
    }
    for (const auto &[id, hash] : c.hashes) {
        if ((id == QStringLiteral("event.inputStreamCheckpoints")||id==QStringLiteral("alarm.recoveryObservationStreams")) && c.participantCounts.value(id)) continue; // nonempty streams have exact per-stream positions.
        project::PackageWatermarkSummary watermark;
        watermark.participantId = id; watermark.recordCount = c.participantCounts.value(id); watermark.contentSha256 = hash->result().toHex();
        c.result.watermarks.append(watermark);
    }
    for (auto &project : c.result.projects) project.configurationSha256 = c.projectHashes.at(project.projectId)->result().toHex();
    c.result.identitySnapshot.contentSha256 = c.identityHash.result().toHex();
    c.result.identitySnapshot.authzVectorSha256 = c.authzHash.result().toHex();
    return std::move(c.result);
}
}
DbResult<PackageSnapshotResult> MySqlPackageSnapshotRepository::captureInstance(
    const PackageSnapshotSink &sink,const PackageSnapshotOptions &options) {
    using R=DbResult<PackageSnapshotResult>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("mysql-package-snapshot"));
    if(!access)return R::failure(access.error());
    history_retention::CaptureLease protection(m_impl->db);
    try {
        require(bool(sink)&&options.maximumRecordBytes&&options.maximumRecordBytes<=384ULL*1024*1024
            &&options.maximumRecords&&options.maximumTotalBytes>=options.maximumRecordBytes
            &&options.timeoutMilliseconds>0&&options.timeoutMilliseconds<=3600000,
            QStringLiteral("PACKAGE_SNAPSHOT_OPTIONS_INVALID"));
        require(m_impl->db.isOpen(),QStringLiteral("PACKAGE_SNAPSHOT_CONNECTION_CLOSED"));
        QDeadlineTimer deadline(options.timeoutMilliseconds);
        const auto locked=protection.acquire(true,0);if(!locked){m_impl->db.close();return R::failure(locked.error());}
        const auto protectedBoundary=[&]{const auto held=protection.verify();if(!held)throw Failure{held.error()};};
        const auto command=[&](const QString &sql){
            if(deadline.hasExpired())fail(QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"),DbErrorCode::Timeout);
            QSqlQuery q(m_impl->db);if(!q.exec(sql))fail(QStringLiteral("PACKAGE_SNAPSHOT_TRANSACTION_FAILED"),DbErrorCode::Unavailable);
            if(deadline.hasExpired())fail(QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"),DbErrorCode::Timeout);
        };
        command(QStringLiteral("SET SESSION TRANSACTION ISOLATION LEVEL REPEATABLE READ"));
        command(QStringLiteral("SET SESSION MAX_EXECUTION_TIME = %1").arg(options.timeoutMilliseconds));
        if(options.fixStoppedHostFiles) {
            command(QStringLiteral("SET SESSION wait_timeout=180"));
            QStringList locks;
            for(const auto &table:instanceStorageTables()) locks.append(QStringLiteral("`%1` READ").arg(table));
            for(const auto &alias:instanceStorageQueryAliases())
                locks.append(QStringLiteral("`%1` AS `%2` READ").arg(alias.first,alias.second));
            command(QStringLiteral("SET SESSION lock_wait_timeout=10"));
            command(QStringLiteral("LOCK TABLES ")+locks.join(u','));
            require(options.fixStoppedHostFiles(),QStringLiteral("PACKAGE_HOST_BOUNDARY_FAILED"));
        } else command(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY"));
        auto remaining=options;remaining.timeoutMilliseconds=int(deadline.remainingTime());
        if(remaining.timeoutMilliseconds<=0)fail(QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"),DbErrorCode::Timeout);
        auto result=captureCurrentStorage(m_impl->db,sink,remaining,protectedBoundary);
        if(!options.storageDirectory.isEmpty()) {
            protectedBoundary();
            remaining.timeoutMilliseconds=int(deadline.remainingTime());
            if(remaining.timeoutMilliseconds<=0)fail(QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"),DbErrorCode::Timeout);
            captureStorageImage(m_impl->db,options.storageDirectory,remaining);
        }
        protectedBoundary();command(options.fixStoppedHostFiles?QStringLiteral("UNLOCK TABLES"):QStringLiteral("COMMIT"));m_impl->db.close();return R::success(std::move(result));
    }catch(const Failure &f){m_impl->db.rollback();m_impl->db.close();return R::failure(f.error);}
    catch(...){m_impl->db.rollback();m_impl->db.close();return R::failure({DbErrorCode::Internal,QStringLiteral("完整实例快照已中止"),QStringLiteral("PACKAGE_SNAPSHOT_INTERNAL_FAILURE"),false});}
}
}
