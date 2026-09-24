# Qt 的运行时库不在系统 PATH 上，测试进程需要把 Qt 的 bin 目录前置。
get_target_property(_qt_core_location Qt6::Core LOCATION)
get_filename_component(QT_BIN_DIR "${_qt_core_location}" DIRECTORY)

function(powercommscada_add_unit_test test_name)
    add_executable(${test_name} ${ARGN})
    target_link_libraries(${test_name} PRIVATE powercommscada_app Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}"
        TIMEOUT 60
    )
endfunction()

powercommscada_add_unit_test(powercommscada_unit_appconfig test_appconfig.cpp)
powercommscada_add_unit_test(powercommscada_unit_health test_healthservice.cpp)
powercommscada_add_unit_test(powercommscada_unit_authorization test_authorization.cpp)
target_link_libraries(powercommscada_unit_authorization PRIVATE powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_authorization_persistence
    test_authorization_persistence.cpp)
target_link_libraries(powercommscada_unit_authorization_persistence PRIVATE
    powercommscada_identity powercommscada_project)
powercommscada_add_unit_test(powercommscada_unit_authentication_service
    test_authentication_service.cpp)
target_link_libraries(powercommscada_unit_authentication_service PRIVATE
    powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_authentication_worker
    test_authentication_worker.cpp)
target_link_libraries(powercommscada_unit_authentication_worker PRIVATE
    powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_authentication_transport
    test_authentication_transport.cpp)
target_link_libraries(powercommscada_unit_authentication_transport PRIVATE
    powercommscada_app)
powercommscada_add_unit_test(powercommscada_unit_authentication_http_api
    test_authentication_http_api.cpp)
target_link_libraries(powercommscada_unit_authentication_http_api PRIVATE
    powercommscada_app)
powercommscada_add_unit_test(powercommscada_unit_password_hasher test_password_hasher.cpp)
target_link_libraries(powercommscada_unit_password_hasher PRIVATE powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_identity_account test_identity_account.cpp)
target_link_libraries(powercommscada_unit_identity_account PRIVATE
    powercommscada_identity powercommscada_project)
powercommscada_add_unit_test(powercommscada_unit_session test_session.cpp)
target_link_libraries(powercommscada_unit_session PRIVATE powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_session_service
    test_session_service.cpp)
target_link_libraries(powercommscada_unit_session_service PRIVATE
    powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_secret_provider
    test_secret_provider.cpp)
powercommscada_add_unit_test(powercommscada_unit_persistence_contracts
    test_persistence_contracts.cpp)
target_link_libraries(powercommscada_unit_persistence_contracts PRIVATE
    powercommscada_persistence
    powercommscada_persistence_mysql)
powercommscada_add_unit_test(powercommscada_unit_package_foundation
    test_package_foundation.cpp)
target_link_libraries(powercommscada_unit_package_foundation PRIVATE
    powercommscada_project)
powercommscada_add_unit_test(powercommscada_unit_publication_preparation_gate
    test_publication_preparation_gate.cpp)
target_link_libraries(powercommscada_unit_publication_preparation_gate PRIVATE
    powercommscada_project powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_publication_preparation_worker
    test_publication_preparation_worker.cpp)
target_link_libraries(powercommscada_unit_publication_preparation_worker PRIVATE
    powercommscada_project powercommscada_identity)
powercommscada_add_unit_test(powercommscada_unit_module_registry test_module_registry.cpp)
target_link_libraries(powercommscada_unit_module_registry PRIVATE
    powercommscada_persistence
    powercommscada_identity
    powercommscada_project
    powercommscada_equipment
    powercommscada_integration_powercore
    powercommscada_integration_forward
    powercommscada_realtime
    powercommscada_alarm
    powercommscada_event
    powercommscada_history
    powercommscada_control
    powercommscada_rules
    powercommscada_screens
    powercommscada_diagnostics
)

powercommscada_add_unit_test(powercommscada_unit_forward_point_batch
    test_forward_point_batch.cpp)
target_link_libraries(powercommscada_unit_forward_point_batch PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_sequence_gate
    test_forward_sequence_gate.cpp)
target_link_libraries(powercommscada_unit_forward_sequence_gate PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_snapshot_cursor
    test_forward_snapshot_cursor.cpp)
target_link_libraries(powercommscada_unit_forward_snapshot_cursor PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_hello
    test_forward_hello.cpp)
target_link_libraries(powercommscada_unit_forward_hello PRIVATE
    powercommscada_integration_forward)
target_compile_definitions(powercommscada_unit_forward_hello PRIVATE
    FORWARD_CONTRACT_DIR="${PROJECT_SOURCE_DIR}/contracts/forward/v1")

powercommscada_add_unit_test(powercommscada_unit_forward_session_guard
    test_forward_session_guard.cpp)
target_link_libraries(powercommscada_unit_forward_session_guard PRIVATE
    powercommscada_integration_forward)
target_compile_definitions(powercommscada_unit_forward_session_guard PRIVATE
    FORWARD_CONTRACT_DIR="${PROJECT_SOURCE_DIR}/contracts/forward/v1")

powercommscada_add_unit_test(powercommscada_unit_forward_config_publication
    test_forward_config_publication.cpp)
target_link_libraries(powercommscada_unit_forward_config_publication PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_publication_workflow
    test_forward_publication_workflow.cpp)
target_link_libraries(powercommscada_unit_forward_publication_workflow PRIVATE
    powercommscada_project)
powercommscada_add_unit_test(powercommscada_unit_forward_runtime_model_validator
    test_forward_runtime_model_validator.cpp)
target_link_libraries(powercommscada_unit_forward_runtime_model_validator PRIVATE
    powercommscada_integration_forward)
if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    target_link_libraries(powercommscada_unit_forward_runtime_model_validator PRIVATE
        PowerComm::App)
    target_compile_definitions(powercommscada_unit_forward_runtime_model_validator PRIVATE
        POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
endif()
target_compile_definitions(powercommscada_unit_forward_config_publication PRIVATE
    FORWARD_CONTRACT_DIR="${PROJECT_SOURCE_DIR}/contracts/forward/v1")

powercommscada_add_unit_test(powercommscada_unit_forward_tls_session
    test_forward_tls_session.cpp)
target_link_libraries(powercommscada_unit_forward_tls_session PRIVATE
    powercommscada_integration_forward powercommscada_transport_qttlsframe
    powercommscada_project)
target_compile_definitions(powercommscada_unit_forward_tls_session PRIVATE
    FORWARD_CONTRACT_DIR="${PROJECT_SOURCE_DIR}/contracts/forward/v1")

powercommscada_add_unit_test(powercommscada_unit_forward_resume
    test_forward_resume.cpp)
target_link_libraries(powercommscada_unit_forward_resume PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_event_batch
    test_forward_event_batch.cpp)
target_link_libraries(powercommscada_unit_forward_event_batch PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_data_ack
    test_forward_data_ack.cpp)
target_link_libraries(powercommscada_unit_forward_data_ack PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_event_sequence_gate
    test_forward_event_sequence_gate.cpp)
target_link_libraries(powercommscada_unit_forward_event_sequence_gate PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_forward_snapshot_transfer
    test_forward_snapshot_transfer.cpp)
target_link_libraries(powercommscada_unit_forward_snapshot_transfer PRIVATE
    powercommscada_integration_forward)

powercommscada_add_unit_test(powercommscada_unit_realtime_partition
    test_realtime_partition.cpp)
target_link_libraries(powercommscada_unit_realtime_partition PRIVATE
    powercommscada_realtime)

powercommscada_add_unit_test(powercommscada_unit_forward_point_apply
    test_forward_point_apply.cpp)
target_link_libraries(powercommscada_unit_forward_point_apply PRIVATE
    powercommscada_integration_forward)
