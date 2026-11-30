#pragma once
#include <QCryptographicHash>
#include <QStringList>

namespace powercommscada::persistence::mysql {
inline QString instanceIdentityLockName(const QString &serverDatabaseIdentity){
    return QStringLiteral("powercomm.iam.")+QString::fromLatin1(QCryptographicHash::hash(
        serverDatabaseIdentity.toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}
// Adapter-owned metadata only; never accept table identifiers from a package.
inline const QStringList &instanceStorageTables() {
    static const QStringList tables{
        "equipment_statistics_runs", "equipment_statistics_batches", "equipment_statistics_intervals", "equipment_statistics_edges", "equipment_statistics_totals",
        "forward_node_credentials", "forward_node_project_grants", "report_tasks", "report_chunks", "report_audit", "project_engineering_staged_rows", "project_engineering_staging_tasks", "project_engineering_inspections", "project_engineering_point_baselines", "project_engineering_setups", "project_engineering_operations", "projects", "project_revisions", "logical_points", "project_channels", "project_node_runtime_artifacts", "project_publication_tasks", "package_jobs", "recovery_generations", "recovery_chunks",
        "project_point_assignment_sets", "project_point_assignments", "project_scope_security_heads", "project_scope_graphs", "project_scope_security_points", "project_scope_plans", "project_scope_operations",
        "project_screen_operations", "project_screen_scenes", "project_alarm_rules", "project_equipment_directories", "project_equipment_operations",
        "project_forwarding_configs", "project_forwarding_operations", "project_control_targets", "project_control_items", "project_control_operations", "control_commands", "control_recovery_records", "control_resource_guards",
        "iam_users", "iam_password_credentials", "iam_roles", "iam_role_permissions", "iam_role_delegable_permissions",
        "iam_subject_role_scope_bindings", "iam_system_subjects", "iam_project_users", "iam_project_roles", "iam_administration_audit",
        "project_publication_bundle_bindings", "project_runtime_bundle_blocks", "project_runtime_bundles", "realtime_partition_checkpoints", "realtime_point_checkpoints", "history_samples", "calculated_history_samples", "event_input_streams", "event_inputs", "event_consumer_checkpoints", "history_event_samples",
        "alarm_runtime_states", "alarm_transitions", "alarm_recovery_records", "alarm_recovery_anchors", "alarm_recovery_anchor_points", "alarm_recovery_checkpoints",
        "recovery_observation_streams", "recovery_observation_inputs", "recovery_observation_boundaries", "recovery_observation_operations", "recovery_observation_installations",
        "history_retention_heads", "history_retention_pins", "history_retention_operations", "history_retention_baselines",
        "project_calculation_configs", "project_calculation_operations",
        "project_publication_batches","project_publication_batch_nodes","project_publication_batch_operations",
        "observation_mono_heads","observation_mono_boundaries",
        "history_automatic_cleanup","history_retention_policies","history_retention_raw_heads","history_retention_raw_baselines","history_retention_tasks","history_retention_chunks",
        "history_retention_producers","history_retention_producer_inputs","history_retention_fixed_pins","history_retention_evidence","history_retention_commands",
        "iam_sessions", "powercommscada_schema_migrations", "powercommscada_schema_migration_runs"};
    return tables;
}
inline QString instanceMigrationLockName(const QString &databaseName) {
    const auto digest=QCryptographicHash::hash(databaseName.toUtf8(),QCryptographicHash::Sha256).toHex();
    return QStringLiteral("powercommscada:migrate:%1").arg(QString::fromLatin1(digest.first(24)));
}
inline const QVector<QPair<QString,QString>> &instanceStorageQueryAliases() {
    static const QVector<QPair<QString,QString>> aliases{
        {"project_calculation_configs","project_calculation_configs_c"},
        {"project_publication_bundle_bindings","project_publication_bundle_bindings_b"},
        {"project_publication_tasks","project_publication_tasks_t"},
        {"project_publication_batches","project_publication_batches_b"},
        {"project_publication_batch_nodes","project_publication_batch_nodes_n"},

        {"alarm_recovery_anchors","alarm_recovery_anchors_a"},
        {"alarm_recovery_checkpoints","alarm_recovery_checkpoints_c"},
        {"alarm_recovery_records","alarm_recovery_records_a"},
        {"event_consumer_checkpoints","event_consumer_checkpoints_c"},
        {"event_input_streams","event_input_streams_s"},{"event_inputs","event_inputs_e"},
        {"history_event_samples","history_event_samples_h"},
        {"iam_password_credentials","iam_password_credentials_p"},
        {"iam_subject_role_scope_bindings","iam_subject_role_scope_bindings_b"},
        {"iam_system_subjects","iam_system_subjects_s"},{"iam_users","iam_users_u"},
        {"logical_points","logical_points_p"},{"package_jobs","package_jobs_j"},
        {"project_alarm_rules","project_alarm_rules_a"},{"project_channels","project_channels_c"},
        {"project_control_targets","project_control_targets_t"},
        {"project_engineering_point_baselines","b"},{"project_revisions","r"},
        {"project_engineering_setups","project_engineering_setups_e"},
        {"project_equipment_directories","project_equipment_directories_e"},
        {"project_forwarding_configs","project_forwarding_configs_f"},
        {"project_node_runtime_artifacts","project_node_runtime_artifacts_a"},
        {"project_revisions","project_revisions_b"},{"project_revisions","project_revisions_r"},
        {"project_screen_scenes","project_screen_scenes_s"},{"projects","projects_p"},
        {"recovery_generations","recovery_generations_g"}};
    return aliases;
}
}
