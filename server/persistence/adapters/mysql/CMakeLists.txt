add_library(powercommscada_persistence_mysql STATIC
    include/powercommscada/persistence/mysql/MySqlConnectionProbe.h
    include/powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h
    include/powercommscada/persistence/mysql/MySqlDialect.h
    include/powercommscada/persistence/mysql/MySqlMigrationRunner.h
    include/powercommscada/persistence/mysql/MySqlMigrations.h
    include/powercommscada/persistence/mysql/MySqlAuthorizationRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityAdministrationRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityMaintenance.h
    include/powercommscada/persistence/mysql/MySqlAuditAppend.h
    include/powercommscada/persistence/mysql/MySqlAuditRepository.h
    include/powercommscada/persistence/mysql/MySqlProjectRepository.h
    include/powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h
    include/powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h
    include/powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h
    include/powercommscada/persistence/mysql/MySqlLogicalPointRepository.h
    include/powercommscada/persistence/mysql/MySqlChannelRepository.h
    include/powercommscada/persistence/mysql/MySqlScreenSceneRepository.h
    include/powercommscada/persistence/mysql/MySqlSessionRepository.h
    include/powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h
    include/powercommscada/persistence/mysql/MySqlHistorySampleRepository.h
    src/MySqlConnectionProbe.cpp
    src/MySqlDefaultAdministratorBootstrap.cpp
    src/MySqlDialect.cpp
    src/MySqlMigrationRunner.cpp
    src/MySqlMigrations.cpp
    src/MySqlAuthorizationRepository.cpp
    src/MySqlIdentityRepository.cpp
    src/MySqlIdentityAdministrationRepository.cpp
    src/MySqlIdentityMaintenance.cpp
    src/MySqlAuditAppend.cpp
    src/MySqlAuditRepository.cpp
    src/MySqlDriverRegistration.h
    src/MySqlDriverRegistration.cpp
    src/MySqlProjectRepository.cpp
    src/MySqlProjectRevisionRepository.cpp
    src/MySqlNodeRuntimeArtifactRepository.cpp
    src/MySqlPublicationTaskRepository.cpp
    src/MySqlLogicalPointRepository.cpp
    src/MySqlChannelRepository.cpp
    src/MySqlScreenSceneRepository.cpp
    src/MySqlDriverRegistration.h
    src/MySqlDriverRegistration.cpp
    include/powercommscada/persistence/mysql/MySqlEquipmentRepository.h
    src/MySqlEquipmentRepository.cpp
    include/powercommscada/persistence/mysql/MySqlForwardingRepository.h
    src/MySqlForwardingRepository.cpp
    include/powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h
    src/MySqlRuntimeCatalogRepository.cpp
    src/MySqlSessionRepository.cpp
    src/MySqlPointCheckpointRepository.cpp
    src/MySqlEventInboxRepository.cpp
    src/MySqlEventConsumerRepository.cpp
    src/MySqlEventHistorySampleRepository.cpp
    src/MySqlHistorySampleRepository.cpp
    include/powercommscada/persistence/mysql/MySqlControlRepository.h
    src/MySqlControlRepository.cpp
)

add_executable(powercommscada-migrate-mysql
    "${PROJECT_SOURCE_DIR}/install/migrate-mysql.cpp")
target_link_libraries(powercommscada-migrate-mysql PRIVATE
    Qt6::Core Qt6::Sql powercommscada_persistence_mysql)

target_include_directories(powercommscada_persistence_mysql PUBLIC include)
target_link_libraries(powercommscada_persistence_mysql
    PUBLIC powercommscada_persistence powercommscada_identity powercommscada_project
           powercommscada_realtime powercommscada_history powercommscada_event
           powercommscada_integration_forward
           powercommscada_screens
           powercommscada_equipment
           powercommscada_control
    PRIVATE Qt6::Sql
)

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

# Versions 20..25 and 27 preserve the allocated migration chain. These DDL
# resources do not assemble the unrelated alarm/IAM business implementations.
set_source_files_properties("${_event_migrations}/0020_alarm_rules.sql" PROPERTIES QT_RESOURCE_ALIAS "0020_alarm_rules.sql")
set_source_files_properties("${_event_migrations}/0021_alarm_runtime_states.sql" PROPERTIES QT_RESOURCE_ALIAS "0021_alarm_runtime_states.sql")
set_source_files_properties("${_event_migrations}/0021_alarm_transitions.sql" PROPERTIES QT_RESOURCE_ALIAS "0021_alarm_transitions.sql")
set_source_files_properties("${_event_migrations}/0022_alarm_recovery_records.sql" PROPERTIES QT_RESOURCE_ALIAS "0022_alarm_recovery_records.sql")
set_source_files_properties("${_event_migrations}/0023_alarm_recovery_anchor_points.sql" PROPERTIES QT_RESOURCE_ALIAS "0023_alarm_recovery_anchor_points.sql")
set_source_files_properties("${_event_migrations}/0023_alarm_recovery_anchors.sql" PROPERTIES QT_RESOURCE_ALIAS "0023_alarm_recovery_anchors.sql")
set_source_files_properties("${_event_migrations}/0024_alarm_recovery_checkpoints.sql" PROPERTIES QT_RESOURCE_ALIAS "0024_alarm_recovery_checkpoints.sql")
set_source_files_properties("${_event_migrations}/0025_alarm_transition_history_index.sql" PROPERTIES QT_RESOURCE_ALIAS "0025_alarm_transition_history_index.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_alarm_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0020_alarm_rules.sql"
    "${_event_migrations}/0021_alarm_runtime_states.sql"
    "${_event_migrations}/0021_alarm_transitions.sql"
    "${_event_migrations}/0022_alarm_recovery_records.sql"
    "${_event_migrations}/0023_alarm_recovery_anchor_points.sql"
    "${_event_migrations}/0023_alarm_recovery_anchors.sql"
    "${_event_migrations}/0024_alarm_recovery_checkpoints.sql"
    "${_event_migrations}/0025_alarm_transition_history_index.sql")

set_source_files_properties("${_event_migrations}/0026_equipment_directories.sql" PROPERTIES QT_RESOURCE_ALIAS "0026_equipment_directories.sql")
set_source_files_properties("${_event_migrations}/0026_equipment_operations.sql" PROPERTIES QT_RESOURCE_ALIAS "0026_equipment_operations.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_equipment_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0026_equipment_directories.sql"
    "${_event_migrations}/0026_equipment_operations.sql")

set_source_files_properties("${_event_migrations}/0027_01_identity_system_subjects.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_01_identity_system_subjects.sql")
set_source_files_properties("${_event_migrations}/0027_02_identity_administration_audit.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_02_identity_administration_audit.sql")
set_source_files_properties("${_event_migrations}/0027_03_identity_project_users.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_03_identity_project_users.sql")
set_source_files_properties("${_event_migrations}/0027_04_identity_project_roles.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_04_identity_project_roles.sql")
set_source_files_properties("${_event_migrations}/0027_05_identity_project_users_backfill.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_05_identity_project_users_backfill.sql")
set_source_files_properties("${_event_migrations}/0027_06_identity_project_roles_backfill.sql" PROPERTIES QT_RESOURCE_ALIAS "0027_06_identity_project_roles_backfill.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_identity_administration_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0027_01_identity_system_subjects.sql"
    "${_event_migrations}/0027_02_identity_administration_audit.sql"
    "${_event_migrations}/0027_03_identity_project_users.sql"
    "${_event_migrations}/0027_04_identity_project_roles.sql"
    "${_event_migrations}/0027_05_identity_project_users_backfill.sql"
    "${_event_migrations}/0027_06_identity_project_roles_backfill.sql")

set_source_files_properties("${_event_migrations}/0028_forwarding_configurations.sql" PROPERTIES QT_RESOURCE_ALIAS "0028_forwarding_configurations.sql")
set_source_files_properties("${_event_migrations}/0028_forwarding_operations.sql" PROPERTIES QT_RESOURCE_ALIAS "0028_forwarding_operations.sql")
qt_add_resources(powercommscada_persistence_mysql "powercommscada_forwarding_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES
    "${_event_migrations}/0028_forwarding_configurations.sql"
    "${_event_migrations}/0028_forwarding_operations.sql")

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

target_sources(powercommscada_persistence_mysql PRIVATE
    include/powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h
    include/powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h
    include/powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h
    include/powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h
    src/MySqlAlarmRecoveryAnchorRepository.cpp
    src/MySqlAlarmRecoveryRepository.cpp
    src/MySqlAlarmRuleRepository.cpp
    src/MySqlAlarmRuntimeRepository.cpp
)
target_link_libraries(powercommscada_persistence_mysql PUBLIC powercommscada_alarm)

set(_control_migrations)
foreach(_control_migration IN ITEMS 0030_01_control_targets.sql 0030_02_control_operations.sql 0030_03_control_commands.sql)
    set_source_files_properties("${_event_migrations}/${_control_migration}" PROPERTIES QT_RESOURCE_ALIAS "${_control_migration}")
    list(APPEND _control_migrations "${_event_migrations}/${_control_migration}")
endforeach()
qt_add_resources(powercommscada_persistence_mysql "powercommscada_control_migrations"
    PREFIX "/powercommscada/migrations/mysql" FILES ${_control_migrations})
