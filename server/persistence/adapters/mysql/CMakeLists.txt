add_library(powercommscada_persistence_mysql STATIC
    include/powercommscada/persistence/mysql/MySqlConnectionProbe.h
    include/powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h
    include/powercommscada/persistence/mysql/MySqlDialect.h
    include/powercommscada/persistence/mysql/MySqlMigrationRunner.h
    include/powercommscada/persistence/mysql/MySqlMigrations.h
    include/powercommscada/persistence/mysql/MySqlAuthorizationRepository.h
    include/powercommscada/persistence/mysql/MySqlIdentityRepository.h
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
    src/MySqlProjectRepository.cpp
    src/MySqlProjectRevisionRepository.cpp
    src/MySqlNodeRuntimeArtifactRepository.cpp
    src/MySqlPublicationTaskRepository.cpp
    src/MySqlLogicalPointRepository.cpp
    src/MySqlChannelRepository.cpp
    src/MySqlScreenSceneRepository.cpp
    src/MySqlSessionRepository.cpp
    src/MySqlPointCheckpointRepository.cpp
    src/MySqlEventInboxRepository.cpp
    src/MySqlEventConsumerRepository.cpp
    src/MySqlEventHistorySampleRepository.cpp
    src/MySqlHistorySampleRepository.cpp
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
