add_library(powercommscada_persistence_mysql STATIC
    src/infrastructure/RecoveryObservationStoragePrivate.cpp
    src/infrastructure/RecoveryObservationStoragePrivate.h
    src/package/InstanceStoragePrivate.h
    src/package/PackageRecoveryTransactionPrivate.h
    src/package/PackageRecoveryTransaction.cpp
    src/package/PackageRecoveryAuthorizationPrivate.h
    src/package/PackageRecoveryAuthorization.cpp
    src/package/PackageRecoveryLockedSourcePrivate.h
    src/package/PackageRecoveryLockedSource.cpp
    src/package/PackageRecoveryMaintenancePrivate.h
    src/package/PackageRecoveryMaintenance.cpp
    src/package/PackageRecoveryProjectInstallationPrivate.h
    src/package/PackageRecoveryProjectInstallation.cpp
    src/package/PackageRecoveryConfigurationInstallationPrivate.h
    src/package/PackageRecoveryConfigurationInstallation.cpp
    src/package/PackageRecoveryAlarmInstallationPrivate.h
    src/package/PackageRecoveryAlarmInstallation.cpp
    src/package/PackageRecoveryControlInstallationPrivate.h
    src/package/PackageRecoveryControlInstallation.cpp
    src/package/PackageRecoveryControlHistoryInstallationPrivate.h
    src/package/PackageRecoveryControlHistoryInstallation.cpp
    include/powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h
    src/repositories/MySqlEngineeringSetupRepository.cpp
    src/repositories/EngineeringGenerationLedgerPrivate.h
    src/repositories/EngineeringGenerationLedger.cpp
    include/powercommscada/persistence/mysql/MySqlPackageRecoveryIsolationRepository.h
    src/package/MySqlPackageRecoveryIsolationRepository.cpp
    src/package/PackageIsolationPersistencePrivate.h
    src/package/PackageSnapshotIsolation.cpp
    include/powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h
    src/package/MySqlPackageRecoveryTargetRepository.cpp
    include/powercommscada/persistence/mysql/MySqlPackageJobRepository.h
    src/package/MySqlPackageJobRepository.cpp
    src/package/PackageJobPersistencePrivate.h
    src/package/PackageSnapshotJobs.cpp
    include/powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h
    src/package/MySqlPackageSnapshotRepository.cpp
    src/package/PackageSnapshotPrivate.h
    src/package/PackageSnapshotEngineering.cpp
    src/package/PackageSnapshotIdentity.cpp
    src/package/PackageSnapshotData.cpp
    src/package/PackageSnapshotRuntime.cpp
    src/package/PackageSnapshotValidation.cpp
    include/powercommscada/persistence/mysql/MySqlConnectionProbe.h
    include/powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h
    include/powercommscada/persistence/mysql/MySqlIdentityMaintenance.h
    include/powercommscada/persistence/mysql/MySqlDialect.h
    include/powercommscada/persistence/mysql/MySqlMigrationRunner.h
    include/powercommscada/persistence/mysql/MySqlMigrations.h
    include/powercommscada/persistence/mysql/MySqlAuthorizationRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityAdministrationRepository.h
    include/powercommscada/persistence/mysql/MySqlProjectRepository.h
    include/powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h
    include/powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h
    include/powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h
    include/powercommscada/persistence/mysql/MySqlLogicalPointRepository.h
    include/powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h
    include/powercommscada/persistence/mysql/MySqlChannelRepository.h
    include/powercommscada/persistence/mysql/MySqlScreenSceneRepository.h
    include/powercommscada/persistence/mysql/MySqlSessionRepository.h
    include/powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h
    include/powercommscada/persistence/mysql/MySqlHistorySampleRepository.h
    src/infrastructure/MySqlConnectionProbe.cpp
    src/infrastructure/MySqlDriverRegistration.h
    src/infrastructure/MySqlDriverRegistration.cpp
    src/infrastructure/MySqlDefaultAdministratorBootstrap.cpp
    src/infrastructure/MySqlIdentityMaintenance.cpp
    src/infrastructure/MySqlDialect.cpp
    src/infrastructure/MySqlMigrationRunner.cpp
    src/infrastructure/MySqlMigrations.cpp
    src/repositories/MySqlAuthorizationRepository.cpp
    src/repositories/MySqlIdentityRepository.cpp
    include/powercommscada/persistence/mysql/MySqlAuditAppend.h
    include/powercommscada/persistence/mysql/MySqlAuditRepository.h
    src/infrastructure/MySqlAuditAppend.cpp
    src/infrastructure/MySqlAuditAppendPrivate.h
    src/repositories/MySqlAuditRepository.cpp
    src/repositories/MySqlIdentityAdministrationRepository.cpp
    src/repositories/MySqlProjectRepository.cpp
    src/repositories/MySqlProjectRevisionRepository.cpp
    src/repositories/MySqlNodeRuntimeArtifactRepository.cpp
    src/repositories/MySqlPublicationTaskRepository.cpp
    src/repositories/MySqlLogicalPointRepository.cpp
    src/repositories/MySqlRuntimeCatalogRepository.cpp
    src/repositories/MySqlChannelRepository.cpp
    src/repositories/MySqlScreenSceneRepository.cpp
    src/repositories/MySqlEquipmentRepository.cpp
    include/powercommscada/persistence/mysql/MySqlEquipmentRepository.h
    src/repositories/MySqlForwardingRepository.cpp
    include/powercommscada/persistence/mysql/MySqlForwardingRepository.h
    src/repositories/MySqlAlarmRuleRepository.cpp
    src/repositories/MySqlAlarmRuntimeRepository.cpp
    src/repositories/MySqlAlarmRecoveryRepository.cpp
    src/repositories/MySqlAlarmRecoveryAnchorRepository.cpp
    src/repositories/MySqlSessionRepository.cpp
    src/repositories/MySqlPointCheckpointRepository.cpp
    src/repositories/MySqlEventInboxRepository.cpp
    src/repositories/MySqlEventConsumerRepository.cpp
    src/repositories/MySqlEventHistorySampleRepository.cpp
    src/repositories/MySqlHistorySampleRepository.cpp
    include/powercommscada/persistence/mysql/MySqlControlRepository.h
    src/repositories/MySqlControlRepository.cpp
)

foreach(_forwarding_migration IN ITEMS 0028_forwarding_configurations.sql 0028_forwarding_operations.sql)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/${_forwarding_migration}"
        PROPERTIES QT_RESOURCE_ALIAS "${_forwarding_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_forwarding_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0028_forwarding_configurations.sql"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0028_forwarding_operations.sql")

target_include_directories(powercommscada_persistence_mysql PUBLIC include)
target_link_libraries(powercommscada_persistence_mysql
    PUBLIC powercommscada_persistence powercommscada_identity powercommscada_project
           powercommscada_realtime powercommscada_history powercommscada_event
           powercommscada_integration_forward
           powercommscada_screens
           powercommscada_equipment
           powercommscada_alarm
           powercommscada_control
    PRIVATE Qt6::Sql ZLIB::ZLIB
)

# For an isolated raw-byte comparison build only. The reader always accepts
# both storage formats. There is no runtime flag or wire protocol change.
if(POWERCOMMSCADA_BUILD_TESTS AND POWERCOMMSCADA_TEST_PLAIN_OBSERVATIONS)
    set_property(SOURCE src/repositories/MySqlRecoveryObservationRepository.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS POWERCOMMSCADA_TEST_PLAIN_OBSERVATIONS)
endif()

set(_powercommscada_mysql_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0001_project.sql")
set(_powercommscada_mysql_identity_users_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0002_01_identity_users.sql")
set(_powercommscada_mysql_identity_credentials_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0002_02_identity_credentials.sql")
set(_powercommscada_mysql_identity_roles_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0003_01_identity_roles.sql")
set(_powercommscada_mysql_identity_role_permissions_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0003_02_identity_role_permissions.sql")
set(_powercommscada_mysql_identity_scope_bindings_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0003_03_identity_scope_bindings.sql")
set(_powercommscada_mysql_identity_sessions_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0004_identity_sessions.sql")
set(_powercommscada_mysql_project_revisions_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0005_project_revisions.sql")
set(_powercommscada_mysql_logical_points_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0006_logical_points.sql")
set(_powercommscada_mysql_channels_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0007_project_channels.sql")
set(_powercommscada_mysql_forward_runtime_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0008_revision_forward_runtime.sql")
set(_powercommscada_mysql_channel_config_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0009_channel_protocol_config.sql")
set(_powercommscada_mysql_point_inputs_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0010_logical_point_iec104_inputs.sql")
set(_powercommscada_mysql_node_runtime_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0011_node_runtime_artifacts.sql")
set(_powercommscada_mysql_publication_tasks_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0012_publication_tasks.sql")
set(_powercommscada_mysql_publication_status_drop_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0013_publication_task_lifecycle_01_drop_check.sql")
set(_powercommscada_mysql_publication_status_add_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0013_publication_task_lifecycle_02_add_check.sql")
set(_powercommscada_mysql_point_checkpoint_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0014_realtime_point_checkpoints.sql")
set(_powercommscada_mysql_history_samples_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0015_history_samples.sql")
set(_powercommscada_mysql_history_policy_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0016_logical_point_history_policy.sql")
set_source_files_properties("${_powercommscada_mysql_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0001_project.sql")
set_source_files_properties("${_powercommscada_mysql_identity_users_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0002_01_identity_users.sql")
set_source_files_properties("${_powercommscada_mysql_identity_credentials_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0002_02_identity_credentials.sql")
set_source_files_properties("${_powercommscada_mysql_identity_roles_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0003_01_identity_roles.sql")
set_source_files_properties("${_powercommscada_mysql_identity_role_permissions_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0003_02_identity_role_permissions.sql")
set_source_files_properties("${_powercommscada_mysql_identity_scope_bindings_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0003_03_identity_scope_bindings.sql")
set_source_files_properties("${_powercommscada_mysql_identity_sessions_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0004_identity_sessions.sql")
set_source_files_properties("${_powercommscada_mysql_project_revisions_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0005_project_revisions.sql")
set_source_files_properties("${_powercommscada_mysql_logical_points_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0006_logical_points.sql")
set_source_files_properties("${_powercommscada_mysql_channels_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0007_project_channels.sql")
set_source_files_properties("${_powercommscada_mysql_forward_runtime_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0008_revision_forward_runtime.sql")
set_source_files_properties("${_powercommscada_mysql_channel_config_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0009_channel_protocol_config.sql")
set_source_files_properties("${_powercommscada_mysql_point_inputs_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0010_logical_point_iec104_inputs.sql")
set_source_files_properties("${_powercommscada_mysql_node_runtime_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0011_node_runtime_artifacts.sql")
set_source_files_properties("${_powercommscada_mysql_publication_tasks_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0012_publication_tasks.sql")
set_source_files_properties("${_powercommscada_mysql_publication_status_drop_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0013_publication_task_lifecycle_01_drop_check.sql")
set_source_files_properties("${_powercommscada_mysql_publication_status_add_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0013_publication_task_lifecycle_02_add_check.sql")
set_source_files_properties("${_powercommscada_mysql_point_checkpoint_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0014_realtime_point_checkpoints.sql")
set_source_files_properties("${_powercommscada_mysql_history_samples_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0015_history_samples.sql")
set_source_files_properties("${_powercommscada_mysql_history_policy_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0016_logical_point_history_policy.sql")
qt_add_resources(powercommscada_persistence_mysql
    "powercommscada_mysql_migrations"
    PREFIX "/powercommscada/migrations/mysql"
    FILES
        "${_powercommscada_mysql_migration}"
        "${_powercommscada_mysql_identity_users_migration}"
        "${_powercommscada_mysql_identity_credentials_migration}"
        "${_powercommscada_mysql_identity_roles_migration}"
        "${_powercommscada_mysql_identity_role_permissions_migration}"
        "${_powercommscada_mysql_identity_scope_bindings_migration}"
        "${_powercommscada_mysql_identity_sessions_migration}"
        "${_powercommscada_mysql_project_revisions_migration}"
        "${_powercommscada_mysql_logical_points_migration}"
        "${_powercommscada_mysql_channels_migration}"
        "${_powercommscada_mysql_forward_runtime_migration}"
        "${_powercommscada_mysql_channel_config_migration}"
        "${_powercommscada_mysql_point_inputs_migration}"
        "${_powercommscada_mysql_node_runtime_migration}"
        "${_powercommscada_mysql_publication_tasks_migration}"
        "${_powercommscada_mysql_publication_status_drop_migration}"
        "${_powercommscada_mysql_publication_status_add_migration}"
        "${_powercommscada_mysql_point_checkpoint_migration}"
        "${_powercommscada_mysql_history_samples_migration}"
        "${_powercommscada_mysql_history_policy_migration}"
)

set(_event_migrations "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql")
set_source_files_properties("${_event_migrations}/0017_event_streams.sql" PROPERTIES QT_RESOURCE_ALIAS "0017_event_streams.sql")
set_source_files_properties("${_event_migrations}/0017_event_records.sql" PROPERTIES QT_RESOURCE_ALIAS "0017_event_records.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_event_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES "${_event_migrations}/0017_event_streams.sql" "${_event_migrations}/0017_event_records.sql")

set_source_files_properties("${_event_migrations}/0018_event_consumer_checkpoints.sql" PROPERTIES QT_RESOURCE_ALIAS "0018_event_consumer_checkpoints.sql")
set_source_files_properties("${_event_migrations}/0018_history_event_samples.sql" PROPERTIES QT_RESOURCE_ALIAS "0018_history_event_samples.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_event_consumer_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES "${_event_migrations}/0018_event_consumer_checkpoints.sql" "${_event_migrations}/0018_history_event_samples.sql")

set_source_files_properties("${_event_migrations}/0019_screen_scenes.sql" PROPERTIES QT_RESOURCE_ALIAS "0019_screen_scenes.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_screen_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES "${_event_migrations}/0019_screen_scenes.sql")

foreach(_alarm_migration IN ITEMS 0020_alarm_rules.sql 0021_alarm_runtime_states.sql 0021_alarm_transitions.sql 0022_alarm_recovery_records.sql 0023_alarm_recovery_anchors.sql 0023_alarm_recovery_anchor_points.sql 0024_alarm_recovery_checkpoints.sql 0025_alarm_transition_history_index.sql)
    set_source_files_properties("${_event_migrations}/${_alarm_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_alarm_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_alarm_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0020_alarm_rules.sql"
    "${_event_migrations}/0021_alarm_runtime_states.sql"
    "${_event_migrations}/0021_alarm_transitions.sql"
    "${_event_migrations}/0022_alarm_recovery_records.sql"
    "${_event_migrations}/0023_alarm_recovery_anchors.sql"
    "${_event_migrations}/0023_alarm_recovery_anchor_points.sql"
    "${_event_migrations}/0024_alarm_recovery_checkpoints.sql"
    "${_event_migrations}/0025_alarm_transition_history_index.sql")

foreach(_equipment_migration IN ITEMS 0026_equipment_directories.sql 0026_equipment_operations.sql)
    set_source_files_properties("${_event_migrations}/${_equipment_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_equipment_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_equipment_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0026_equipment_directories.sql"
    "${_event_migrations}/0026_equipment_operations.sql")

set(_identity_administration_migrations)
foreach(_iam_migration IN ITEMS
    0027_01_identity_system_subjects.sql 0027_02_identity_administration_audit.sql
    0027_03_identity_project_users.sql 0027_04_identity_project_roles.sql
    0027_05_identity_project_users_backfill.sql 0027_06_identity_project_roles_backfill.sql)
    set_source_files_properties("${_event_migrations}/${_iam_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_iam_migration}")
    list(APPEND _identity_administration_migrations "${_event_migrations}/${_iam_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_identity_administration_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_identity_administration_migrations})

set(_identity_audit_hardening_migrations)
foreach(_audit_migration IN ITEMS
    0029_01_identity_delegable_permissions.sql
    0029_02_01_legacy_permission_compatibility.sql 0029_02_02_legacy_permission_compatibility.sql
    0029_02_03_legacy_permission_compatibility.sql 0029_02_04_legacy_permission_compatibility.sql
    0029_02_05_legacy_permission_compatibility.sql 0029_02_06_legacy_permission_compatibility.sql
    0029_02_identity_delegable_permissions_backfill.sql 0029_03_shared_audit_context.sql)
    set_source_files_properties("${_event_migrations}/${_audit_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_audit_migration}")
    list(APPEND _identity_audit_hardening_migrations "${_event_migrations}/${_audit_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_identity_audit_hardening_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_identity_audit_hardening_migrations})

set(_control_migrations)
foreach(_control_migration IN ITEMS 0064_01_control_items.sql 0064_02_control_device_index.sql 0064_03_control_operation_capacity.sql 0030_01_control_targets.sql 0030_02_control_operations.sql 0030_03_control_commands.sql 0036_01_control_resource_guards.sql 0036_02_control_recovery_records.sql 0036_03_control_recovery_resource_index.sql)
    set_source_files_properties("${_event_migrations}/${_control_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_control_migration}")
    list(APPEND _control_migrations "${_event_migrations}/${_control_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_control_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_control_migrations})

set_source_files_properties("${_event_migrations}/0031_package_jobs.sql" PROPERTIES QT_RESOURCE_ALIAS "0031_package_jobs.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_package_job_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES "${_event_migrations}/0031_package_jobs.sql")

set(_recovery_isolation_migrations)
foreach(_file IN ITEMS 0032_01_package_job_states.sql 0032_02_package_job_evidence.sql 0032_03_recovery_generations.sql 0032_04_recovery_chunks.sql 0035_01_recovery_record_capacity.sql)
    set(_path "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/${_file}")
    set_source_files_properties("${_path}" PROPERTIES QT_RESOURCE_ALIAS "${_file}")
    list(APPEND _recovery_isolation_migrations "${_path}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_recovery_isolation_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_recovery_isolation_migrations})

set(_engineering_migrations)
foreach(_file IN ITEMS 0033_01_engineering_setups.sql 0033_02_engineering_operations.sql 0034_01_pdf_engineering_capacity.sql)
    set(_path "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/${_file}")
    set_source_files_properties("${_path}" PROPERTIES QT_RESOURCE_ALIAS "${_file}")
    list(APPEND _engineering_migrations "${_path}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_engineering_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_engineering_migrations})

# Revisioned point ownership and independent current security state.
target_sources(powercommscada_persistence_mysql PRIVATE
    src/repositories/MySqlPublicationBatchRepository.cpp src/package/PackageSnapshotPublicationBatches.cpp src/repositories/MySqlRetentionTaskRepository.cpp src/package/PackageSnapshotRetentionTasks.cpp
    include/powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h
    src/repositories/MySqlEquipmentScopeRepository.cpp)
set(_scope_migrations)
foreach(_file IN ITEMS 0037_01_point_assignment_sets.sql 0037_02_point_assignments.sql
    0037_03_scope_security_heads.sql 0037_04_scope_graphs.sql 0037_05_scope_plans.sql
    0037_06_scope_operations.sql 0037_07_scope_security_points.sql
    0037_08_scope_match_policy.sql 0037_09_scope_match_policy_check.sql)
    set_source_files_properties("${_event_migrations}/${_file}" PROPERTIES QT_RESOURCE_ALIAS "${_file}")
    list(APPEND _scope_migrations "${_event_migrations}/${_file}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_equipment_scope_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_scope_migrations})

target_sources(powercommscada_persistence_mysql PRIVATE src/package/PackageSnapshotEquipmentScope.cpp)
target_sources(powercommscada_persistence_mysql PRIVATE src/repositories/MySqlCalculationRepository.cpp src/package/PackageSnapshotCalculations.cpp)
target_sources(powercommscada_persistence_mysql PRIVATE
    src/repositories/MySqlRecoveryObservationRepository.cpp src/repositories/MySqlObservationMonoRepository.cpp src/package/PackageSnapshotRecoveryObservations.cpp src/package/PackageSnapshotObservationMono.cpp
    src/repositories/MySqlHistoryRetentionRepository.cpp src/package/PackageSnapshotHistoryRetention.cpp)
target_link_libraries(powercommscada_persistence_mysql PRIVATE powercomm_forwardwire)
set(_auxiliary_increment_migrations)
foreach(_file IN ITEMS 0038_01_calculation_configs.sql 0038_02_calculation_operations.sql
    0039_recovery_observation_streams.sql 0039_recovery_observation_inputs.sql 0039_recovery_observation_boundaries.sql 0039_recovery_observation_operations.sql 0039_recovery_observation_installations.sql
    0040_01_history_retention_heads.sql 0040_02_history_retention_pins.sql
    0040_03_history_retention_operations.sql 0040_04_history_retention_baselines.sql
    0041_calculated_history_samples.sql 0042_calculated_alarm_rule_sources.sql
    0043_01_publication_batch_batches.sql 0043_02_publication_batch_nodes.sql 0043_03_publication_batch_operations.sql
0044_observation_record_versions.sql
0044_observation_mono_heads.sql
0044_observation_mono_boundaries.sql
0045_01_history_retention_policies.sql
0045_02_history_retention_raw_heads.sql
0045_03_history_retention_raw_baselines.sql
0045_04_history_retention_tasks.sql
0045_05_history_retention_chunks.sql
0045_06_history_retention_producers.sql
0045_07_history_retention_producer_inputs.sql
0045_08_history_retention_fixed_pins.sql
0045_09_event_inputs_ingestion.sql
0045_10_recovery_observation_inputs_ingestion.sql
0045_11_history_retention_evidence.sql
0045_12_history_retention_tasks_index.sql
0045_13_history_retention_chunks_index.sql
0045_14_history_retention_producer_inputs_index.sql
0045_15_history_retention_fixed_pins_index.sql
0045_16_history_retention_commands.sql
0045_17_alarm_recovery_retained_source.sql
0046_logical_point_state_semantics.sql
0047_engineering_inspections.sql
0048_screen_operations.sql
0049_01_engineering_staging_tasks.sql
0049_02_engineering_staged_rows.sql
0050_01_partition_checkpoints.sql
0050_02_runtime_bundles.sql
0050_03_runtime_bundle_blocks.sql
0050_04_publication_bundle_bindings.sql
0050_05_publication_format_columns.sql
0050_06_publication_format_backfill.sql
0050_07_publication_old_fk_drop.sql
0051_01_report_tasks.sql
0051_02_report_chunks.sql
0051_03_report_audit.sql
0052_01_forward_node_credentials.sql
0052_02_forward_node_project_grants.sql
0053_engineering_point_baselines.sql
0054_01_partition_batch_count.sql
0054_02_partition_batch_count.sql
0054_03_partition_batch_count.sql
0055_01_engineering_setup_blob.sql
0055_02_engineering_setup_size.sql
0055_03_forwarding_config_blob.sql
0055_04_forwarding_config_size.sql
0056_01_node_runtime_artifact_blob.sql
0056_02_node_runtime_artifact_size.sql
0056_03_revision_runtime_blob.sql
0056_04_batch_legacy_input_count.sql
0057_history_selection_operation.sql
0058_01_system_info_permission.sql
0058_02_system_info_delegation.sql
0058_03_system_info_version.sql
0059_01_scope_graph_capacity.sql
0059_02_scope_plan_capacity.sql
0059_03_forwarding_config_size.sql
0060_partition_batch_capacity.sql
0061_01_node_runtime_artifact_size.sql
0061_02_recovery_record_capacity.sql
0062_forward_configuration_import.sql
0063_01_calculation_capacity.sql
0063_02_event_state_capacity.sql
0063_03_anchor_capacity.sql
0063_04_anchor_rules_capacity.sql
0063_05_operation_capacity.sql
0063_06_installation_capacity.sql
0063_07_mono_head_capacity.sql
0063_08_mono_boundary_capacity.sql)
    set_source_files_properties("${_event_migrations}/${_file}" PROPERTIES QT_RESOURCE_ALIAS "${_file}")
    list(APPEND _auxiliary_increment_migrations "${_event_migrations}/${_file}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_auxiliary_increment_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_auxiliary_increment_migrations})

target_sources(powercommscada_persistence_mysql PRIVATE src/package/PackageSnapshotRuntimeBundles.cpp)

target_sources(powercommscada_persistence_mysql PRIVATE src/repositories/MySqlReportRepository.cpp)
target_link_libraries(powercommscada_persistence_mysql PUBLIC powercommscada_report)

target_sources(powercommscada_persistence_mysql PRIVATE src/package/PackageSnapshotReports.cpp)
target_sources(powercommscada_persistence_mysql PRIVATE src/package/PackageSnapshotForwardNodes.cpp)
target_sources(powercommscada_persistence_mysql PRIVATE
    include/powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h
    src/repositories/MySqlForwardNodeTrustRepository.cpp)

target_sources(powercommscada_persistence_mysql PRIVATE
    include/powercommscada/persistence/mysql/MySqlInstanceInstallation.h
    src/package/MySqlInstanceInstallation.cpp)

set(_statistics_migrations)
foreach(_file IN ITEMS 0065_01_runs.sql 0065_02_batches.sql 0065_03_intervals.sql 0065_04_edges.sql 0065_05_totals.sql 0066_history_automatic_cleanup.sql 0067_logical_point_maintenance_order.sql 0068_soe_live_ingress_time.sql)
    set_source_files_properties("${_event_migrations}/${_file}" PROPERTIES QT_RESOURCE_ALIAS "${_file}")
    list(APPEND _statistics_migrations "${_event_migrations}/${_file}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_statistics_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_statistics_migrations})
target_sources(powercommscada_persistence_mysql PRIVATE
    include/powercommscada/persistence/mysql/MySqlStatisticsRepository.h
    src/repositories/MySqlStatisticsRepository.cpp
    src/infrastructure/ScreenPublication.cpp
    src/infrastructure/PumpStatisticsPublication.cpp)
target_link_libraries(powercommscada_persistence_mysql PUBLIC powercommscada_statistics)

target_sources(powercommscada_persistence_mysql PRIVATE src/package/PackageSnapshotStatistics.cpp)
