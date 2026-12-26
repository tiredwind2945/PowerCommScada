add_executable(powercommscada_integration_pdf_reader test_pdf_reader.cpp)
add_executable(powercommscada_integration_mysql_forward_node_trust test_mysql_forward_node_trust.cpp)
target_link_libraries(powercommscada_integration_mysql_forward_node_trust PRIVATE
    powercommscada_app powercommscada_transport_qttlsframe powercommscada_persistence_mysql Qt6::Test Qt6::Sql Qt6::Network)
add_test(NAME powercommscada_integration_mysql_forward_node_trust COMMAND powercommscada_integration_mysql_forward_node_trust)
set_tests_properties(powercommscada_integration_mysql_forward_node_trust PROPERTIES TIMEOUT 180 LABELS "integration;mysql;forward-node-trust")
add_executable(powercommscada_integration_mysql_runtime_bundle test_mysql_runtime_bundle.cpp)
target_link_libraries(powercommscada_integration_mysql_runtime_bundle PRIVATE
    powercommscada_persistence_mysql powercommscada_project powercommscada_app powercommscada_transport_qttlsframe Qt6::Network Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_runtime_bundle COMMAND powercommscada_integration_mysql_runtime_bundle)
set_tests_properties(powercommscada_integration_mysql_runtime_bundle PROPERTIES TIMEOUT 900 LABELS "integration;mysql;runtime-bundle")
add_executable(powercommscada_test_reset_development_admin ../../tools/ops/reset_development_admin.cpp)
target_link_libraries(powercommscada_test_reset_development_admin PRIVATE powercommscada_persistence_mysql powercommscada_identity Qt6::Core Qt6::Sql Qt6::Network)
target_link_libraries(powercommscada_integration_pdf_reader PRIVATE powercommscada_integration_cad Qt6::Test Qt6::Concurrent)
target_compile_definitions(powercommscada_integration_pdf_reader PRIVATE POWERCOMM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME powercommscada_integration_pdf_reader COMMAND powercommscada_integration_pdf_reader)
set_tests_properties(powercommscada_integration_pdf_reader PROPERTIES TIMEOUT 60 LABELS "integration;pdf")
add_executable(powercommscada_integration_dwg_conversion test_dwg_conversion.cpp)
target_link_libraries(powercommscada_integration_dwg_conversion PRIVATE powercommscada_integration_cad Qt6::Test Qt6::Concurrent)
add_test(NAME powercommscada_integration_dwg_conversion COMMAND powercommscada_integration_dwg_conversion)
set_tests_properties(powercommscada_integration_dwg_conversion PROPERTIES TIMEOUT 60 LABELS "integration;cad")
add_executable(powercommscada_integration_mysql_package_recovery_transaction test_mysql_package_recovery_transaction.cpp)
add_executable(powercommscada_integration_mysql_recovery_observations test_mysql_recovery_observations.cpp)
target_link_libraries(powercommscada_integration_mysql_recovery_observations PRIVATE powercommscada_persistence_mysql powercommscada_project Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_recovery_observations COMMAND powercommscada_integration_mysql_recovery_observations)
set_tests_properties(powercommscada_integration_mysql_recovery_observations PROPERTIES TIMEOUT 120 LABELS "integration;mysql;database;recovery-observations")
add_executable(powercommscada_integration_mysql_package_recovery_installation test_mysql_package_recovery_installation.cpp)
target_link_libraries(powercommscada_integration_mysql_package_recovery_installation PRIVATE powercommscada_app powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
set(recovery_case_file "${CMAKE_CURRENT_SOURCE_DIR}/package_recovery_installation_cases.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${recovery_case_file}")
file(READ "${recovery_case_file}" recovery_cases)
string(JSON recovery_case_version GET "${recovery_cases}" schemaVersion)
if(NOT recovery_case_version EQUAL 4)
    message(FATAL_ERROR "Unsupported recovery installation case manifest")
endif()
foreach(recovery_group IN ITEMS core configuration configuration_sources alarm alarm_sources control control_sources control_history control_history_late control_history_conflicts control_history_existing)
    string(JSON recovery_case_count LENGTH "${recovery_cases}" "${recovery_group}")
    math(EXPR recovery_last_case "${recovery_case_count}-1")
    set(recovery_case_args)
    foreach(recovery_index RANGE 0 ${recovery_last_case})
        string(JSON recovery_case GET "${recovery_cases}" "${recovery_group}" ${recovery_index})
        list(APPEND recovery_case_args "${recovery_case}")
    endforeach()
    if(recovery_group STREQUAL "core")
        set(recovery_test powercommscada_integration_mysql_package_recovery_installation)
    else()
        set(recovery_test powercommscada_integration_mysql_package_recovery_${recovery_group}_installation)
    endif()
    add_test(NAME ${recovery_test} COMMAND powercommscada_integration_mysql_package_recovery_installation ${recovery_case_args})
    set_tests_properties(${recovery_test} PROPERTIES TIMEOUT 300 LABELS "integration;mysql;database;package-recovery-installation")
endforeach()
target_link_libraries(powercommscada_integration_mysql_package_recovery_transaction PRIVATE powercommscada_app powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_package_recovery_transaction COMMAND powercommscada_integration_mysql_package_recovery_transaction)
set_tests_properties(powercommscada_integration_mysql_package_recovery_transaction PROPERTIES TIMEOUT 90 LABELS "integration;mysql;database;package-recovery-transaction")
add_executable(powercommscada_integration_mysql_package_recovery_isolation test_mysql_package_recovery_isolation.cpp)
target_link_libraries(powercommscada_integration_mysql_package_recovery_isolation PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_package_recovery_isolation COMMAND powercommscada_integration_mysql_package_recovery_isolation)
set_tests_properties(powercommscada_integration_mysql_package_recovery_isolation PROPERTIES
    TIMEOUT 180 LABELS "integration;mysql;database;package-recovery-isolation")
# 应用级集成测试使用真实回环端口，验证组合根、HTTP 适配与模块生命周期。
add_executable(powercommscada_integration_mysql_package_recovery_target test_mysql_package_recovery_target.cpp)
target_link_libraries(powercommscada_integration_mysql_package_recovery_target PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_package_recovery_target COMMAND powercommscada_integration_mysql_package_recovery_target)
set_tests_properties(powercommscada_integration_mysql_package_recovery_target PROPERTIES
    TIMEOUT 120 LABELS "integration;mysql;database;package-recovery-target")
add_executable(powercommscada_integration_mysql_package_job test_mysql_package_job.cpp)
target_link_libraries(powercommscada_integration_mysql_package_job PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_package_job COMMAND powercommscada_integration_mysql_package_job)
set_tests_properties(powercommscada_integration_mysql_package_job PROPERTIES
    TIMEOUT 120 LABELS "integration;mysql;database;package-job")
add_executable(powercommscada_integration_mysql_package_snapshot test_mysql_package_snapshot.cpp)
target_link_libraries(powercommscada_integration_mysql_package_snapshot PRIVATE
    powercommscada_app powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_package_snapshot COMMAND powercommscada_integration_mysql_package_snapshot)
set_tests_properties(powercommscada_integration_mysql_package_snapshot PROPERTIES
    TIMEOUT 120 LABELS "integration;mysql;database;package-snapshot")
add_executable(powercommscada_integration_mysql_runtime_catalog test_mysql_runtime_catalog.cpp)
target_link_libraries(powercommscada_integration_mysql_runtime_catalog PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_runtime_catalog COMMAND powercommscada_integration_mysql_runtime_catalog)
set_tests_properties(powercommscada_integration_mysql_runtime_catalog PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;runtime-catalog")
add_executable(powercommscada_integration_application
    test_application.cpp
)

target_link_libraries(powercommscada_integration_application
    PRIVATE
        powercommscada_app
        powercommscada_project
        powercommscada_integration_forward
        powercommscada_transport_qttlsframe
        powercommscada_transport_beast
        Qt6::Network
        Qt6::Test
)
target_compile_definitions(powercommscada_integration_application PRIVATE
    FORWARD_CONTRACT_DIR="${PROJECT_SOURCE_DIR}/contracts/forward/v1")

add_test(
    NAME powercommscada_integration_application
    COMMAND powercommscada_integration_application
)

get_target_property(_qt_core_location Qt6::Core LOCATION)
get_filename_component(QT_BIN_DIR "${_qt_core_location}" DIRECTORY)
set_tests_properties(powercommscada_integration_mysql_package_recovery_transaction PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
set_tests_properties(powercommscada_integration_mysql_package_recovery_target PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
set_tests_properties(powercommscada_integration_mysql_package_job PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
set_tests_properties(powercommscada_integration_mysql_package_snapshot PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
set_tests_properties(powercommscada_integration_mysql_runtime_catalog PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
set_tests_properties(powercommscada_integration_application PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}"
    TIMEOUT 60
    LABELS "integration;http"
)

# The complete SCADA product always tests its own Forward target.
set(_forwarder_test_executable "$<TARGET_FILE:powercommforwarder>")
target_link_libraries(powercommscada_integration_mysql_runtime_bundle PRIVATE PowerComm::App)
target_compile_definitions(powercommscada_integration_mysql_runtime_bundle PRIVATE FORWARDER_TEST_EXECUTABLE="${_forwarder_test_executable}")
add_dependencies(powercommscada_integration_mysql_runtime_bundle powercommforwarder)
if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    add_executable(powercommscada_integration_forward_process_publication
        test_forward_process_publication.cpp)
    target_link_libraries(powercommscada_integration_forward_process_publication PRIVATE
        powercommscada_app powercommscada_project
        powercommscada_integration_forward powercommscada_transport_qttlsframe
        PowerComm::App Qt6::Test)
    target_compile_definitions(powercommscada_integration_forward_process_publication PRIVATE
        FORWARDER_TEST_EXECUTABLE="${_forwarder_test_executable}")
    add_test(NAME powercommscada_integration_forward_process_publication
        COMMAND powercommscada_integration_forward_process_publication)
    set_tests_properties(powercommscada_integration_forward_process_publication PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}"
        TIMEOUT 30
        LABELS "integration;forward;process")

    add_executable(powercommscada_integration_forward_event_delivery test_forward_event_delivery.cpp)
    target_link_libraries(powercommscada_integration_forward_event_delivery PRIVATE
        powercommscada_app powercommscada_project powercommscada_persistence_mysql
        powercommscada_integration_forward PowerComm::App Qt6::Test Qt6::Sql)
    target_compile_definitions(powercommscada_integration_forward_event_delivery PRIVATE
        FORWARDER_TEST_EXECUTABLE="${_forwarder_test_executable}")
    add_test(NAME powercommscada_integration_forward_event_delivery COMMAND powercommscada_integration_forward_event_delivery)
    set_tests_properties(powercommscada_integration_forward_event_delivery PROPERTIES TIMEOUT 120 LABELS "integration;mysql;database;forward;events")

    add_executable(powercommscada_minimal_loop_fixture minimal_loop_fixture.cpp)
    add_executable(powercommscada_auxiliary_demo_simulator auxiliary_demo_simulator.cpp)
    target_link_libraries(powercommscada_auxiliary_demo_simulator PRIVATE PowerComm::App Qt6::Network)
    target_link_libraries(powercommscada_minimal_loop_fixture PRIVATE
        powercommscada_app powercommscada_persistence_mysql
        PowerComm::App Qt6::HttpServer Qt6::Network Qt6::Sql)
    target_compile_definitions(powercommscada_minimal_loop_fixture PRIVATE
        FORWARDER_TEST_EXECUTABLE="${_forwarder_test_executable}"
        SCADA_SERVER_EXECUTABLE="$<TARGET_FILE:powercommscada-server>")
    add_dependencies(powercommscada_minimal_loop_fixture powercommscada-server)
    add_dependencies(powercommscada_integration_forward_process_publication powercommforwarder)
    add_dependencies(powercommscada_integration_forward_event_delivery powercommforwarder)
    add_dependencies(powercommscada_minimal_loop_fixture powercommforwarder)
    find_program(POWERCOMMSCADA_NODE_EXECUTABLE node)
    if(POWERCOMMSCADA_NODE_EXECUTABLE)
        add_test(NAME powercommscada_integration_minimal_loop
            COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/e2e/minimal_loop.cjs"
                "$<TARGET_FILE:powercommscada_minimal_loop_fixture>")
        set_tests_properties(powercommscada_integration_minimal_loop PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 180
            LABELS "integration;mysql;database;forward;browser;minimal-loop")
        add_dependencies(powercommscada_minimal_loop_fixture powercommforwarder_iec61850_fixture)
        add_test(NAME powercommscada_integration_managed_iec61850
            COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/e2e/managed_iec61850.cjs"
                "$<TARGET_FILE:powercommscada_minimal_loop_fixture>"
                "$<TARGET_FILE:powercommforwarder_iec61850_fixture>"
                "${PROJECT_SOURCE_DIR}/tests/forward/data/iec61850_minimal.scd")
        set_tests_properties(powercommscada_integration_managed_iec61850 PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 180
            LABELS "integration;mysql;database;forward;iec61850")
    endif()
endif()

add_executable(powercommscada_integration_mysql_probe
    test_mysql_probe.cpp
)
target_link_libraries(powercommscada_integration_mysql_probe
    PRIVATE
        powercommscada_app
        powercommscada_persistence_mysql
        Qt6::Core
        Qt6::Network
        Qt6::Sql
)
if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    target_compile_definitions(powercommscada_integration_mysql_probe PRIVATE
        POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
endif()
add_test(
    NAME powercommscada_integration_mysql_probe
    COMMAND powercommscada_integration_mysql_probe
)

set(_mysql_probe_environment "PATH=path_list_prepend:${QT_BIN_DIR}")
if(POWERCOMMSCADA_MYSQL_RUNTIME_DIR)
    list(APPEND _mysql_probe_environment
        "PATH=path_list_prepend:${POWERCOMMSCADA_MYSQL_RUNTIME_DIR}")
endif()
if(POWERCOMMSCADA_QT_SQL_PLUGIN_PATH)
    list(APPEND _mysql_probe_environment
        "QT_PLUGIN_PATH=path_list_prepend:${POWERCOMMSCADA_QT_SQL_PLUGIN_PATH}")
endif()

set_tests_properties(powercommscada_integration_mysql_probe PROPERTIES
    ENVIRONMENT_MODIFICATION "${_mysql_probe_environment}"
    SKIP_RETURN_CODE 77
    TIMEOUT 60
    LABELS "integration;mysql;database"
)

add_executable(powercommscada_integration_mysql_event_history test_mysql_event_history.cpp)
target_link_libraries(powercommscada_integration_mysql_event_history PRIVATE
    powercommscada_persistence_mysql powercommscada_project powercommscada_integration_forward Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_event_history COMMAND powercommscada_integration_mysql_event_history)
set_tests_properties(powercommscada_integration_mysql_event_history PROPERTIES TIMEOUT 60 LABELS "integration;mysql;database;event-history")

add_executable(powercommscada_integration_mysql_alarm_rule test_mysql_alarm_rule.cpp)
target_link_libraries(powercommscada_integration_mysql_alarm_rule PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_alarm_rule COMMAND powercommscada_integration_mysql_alarm_rule)
set_tests_properties(powercommscada_integration_mysql_alarm_rule PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;alarm")
add_executable(powercommscada_integration_mysql_alarm_runtime test_mysql_alarm_runtime.cpp)
target_link_libraries(powercommscada_integration_mysql_alarm_runtime PRIVATE
    powercommscada_persistence_mysql powercommscada_alarm powercommscada_project Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_alarm_runtime COMMAND powercommscada_integration_mysql_alarm_runtime)
set_tests_properties(powercommscada_integration_mysql_alarm_runtime PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;alarm")
add_executable(powercommscada_integration_mysql_alarm_pipeline test_mysql_alarm_pipeline.cpp)
target_link_libraries(powercommscada_integration_mysql_alarm_pipeline PRIVATE
    powercommscada_app powercommscada_persistence_mysql Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_alarm_pipeline COMMAND powercommscada_integration_mysql_alarm_pipeline)
set_tests_properties(powercommscada_integration_mysql_alarm_pipeline PROPERTIES
    TIMEOUT 120 LABELS "integration;mysql;database;alarm")
add_executable(powercommscada_integration_mysql_event_recovery_workers test_mysql_event_recovery_workers.cpp)
target_link_libraries(powercommscada_integration_mysql_event_recovery_workers PRIVATE
    powercommscada_app powercommscada_persistence_mysql Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_event_recovery_workers COMMAND powercommscada_integration_mysql_event_recovery_workers)
set_tests_properties(powercommscada_integration_mysql_event_recovery_workers PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;alarm;event-history")
add_executable(powercommscada_integration_mysql_alarm_recovery test_mysql_alarm_recovery.cpp)
target_link_libraries(powercommscada_integration_mysql_alarm_recovery PRIVATE
    powercommscada_persistence_mysql powercommscada_alarm powercommscada_project Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_alarm_recovery COMMAND powercommscada_integration_mysql_alarm_recovery)
set_tests_properties(powercommscada_integration_mysql_alarm_recovery PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;alarm;recovery")
add_executable(powercommscada_integration_mysql_alarm_anchor test_mysql_alarm_anchor.cpp)
target_link_libraries(powercommscada_integration_mysql_alarm_anchor PRIVATE
    powercommscada_persistence_mysql powercommscada_alarm powercommscada_project Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_alarm_anchor COMMAND powercommscada_integration_mysql_alarm_anchor)
set_tests_properties(powercommscada_integration_mysql_alarm_anchor PROPERTIES
    TIMEOUT 60 LABELS "integration;mysql;database;alarm;recovery")

add_executable(powercommscada_integration_mysql_screen_scene test_mysql_screen_scene.cpp)
target_link_libraries(powercommscada_integration_mysql_screen_scene PRIVATE
    powercommscada_persistence_mysql powercommscada_project powercommscada_screens Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_screen_scene COMMAND powercommscada_integration_mysql_screen_scene)
set_tests_properties(powercommscada_integration_mysql_screen_scene PROPERTIES TIMEOUT 120 LABELS "integration;mysql;database;screens")

add_executable(powercommscada_integration_mysql_equipment test_mysql_equipment.cpp)
add_executable(powercommscada_integration_mysql_engineering test_mysql_engineering.cpp)
target_link_libraries(powercommscada_integration_mysql_engineering PRIVATE
    powercommscada_auxiliary_engineering
    powercommscada_app powercommscada_persistence_mysql powercommscada_project powercommscada_transport_beast Qt6::Network Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_engineering COMMAND powercommscada_integration_mysql_engineering)
set_tests_properties(powercommscada_integration_mysql_engineering PROPERTIES TIMEOUT 600 LABELS "integration;mysql;database;engineering")
add_executable(powercommscada_integration_mysql_forwarding test_mysql_forwarding.cpp)
target_link_libraries(powercommscada_integration_mysql_forwarding PRIVATE
    powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_forwarding COMMAND powercommscada_integration_mysql_forwarding)
set_tests_properties(powercommscada_integration_mysql_forwarding PROPERTIES TIMEOUT 90 LABELS "integration;mysql;database;forwarding")
target_link_libraries(powercommscada_integration_mysql_equipment PRIVATE
    powercommscada_persistence_mysql powercommscada_equipment powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_equipment COMMAND powercommscada_integration_mysql_equipment)
set_tests_properties(powercommscada_integration_mysql_equipment PROPERTIES TIMEOUT 60 LABELS "integration;mysql;database;equipment")

add_executable(powercommscada_integration_mysql_identity_administration test_mysql_identity_administration.cpp)
target_link_libraries(powercommscada_integration_mysql_identity_administration PRIVATE powercommscada_app powercommscada_persistence_mysql Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_identity_administration COMMAND powercommscada_integration_mysql_identity_administration)
set_tests_properties(powercommscada_integration_mysql_identity_administration PROPERTIES TIMEOUT 90 LABELS "integration;mysql;database;identity")

add_executable(powercommscada_integration_mysql_shared_audit test_mysql_shared_audit.cpp)
target_link_libraries(powercommscada_integration_mysql_shared_audit PRIVATE powercommscada_app powercommscada_integration_forward powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_shared_audit COMMAND powercommscada_integration_mysql_shared_audit)
set_tests_properties(powercommscada_integration_mysql_shared_audit PROPERTIES TIMEOUT 60 LABELS "integration;mysql;database;audit" ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")

add_executable(powercommscada_integration_mysql_identity_maintenance test_mysql_identity_maintenance.cpp)
target_link_libraries(powercommscada_integration_mysql_identity_maintenance PRIVATE
    powercommscada_app powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_identity_maintenance COMMAND powercommscada_integration_mysql_identity_maintenance)
set_tests_properties(powercommscada_integration_mysql_identity_maintenance PROPERTIES
    TIMEOUT 120 LABELS "integration;mysql;database;identity;audit"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")

add_executable(powercommscada_integration_mysql_control test_mysql_control.cpp protocol_control_loop.cpp)
target_link_libraries(powercommscada_integration_mysql_control PRIVATE powercommscada_app powercommscada_persistence_mysql powercommscada_control powercommforwarder_scada Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_control COMMAND powercommscada_integration_mysql_control)
set_tests_properties(powercommscada_integration_mysql_control PROPERTIES TIMEOUT 240 LABELS "integration;mysql;database;control")

add_executable(powercommscada_integration_mysql_calculation test_mysql_calculation.cpp)
target_link_libraries(powercommscada_integration_mysql_calculation PRIVATE powercommscada_app powercommscada_persistence_mysql powercommscada_project Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_calculation COMMAND powercommscada_integration_mysql_calculation)
set_tests_properties(powercommscada_integration_mysql_calculation PROPERTIES TIMEOUT 120 LABELS "integration;mysql;database;calculation")

add_executable(powercommscada_integration_mysql_reports test_mysql_reports.cpp)
target_link_libraries(powercommscada_integration_mysql_reports PRIVATE powercommscada_app powercommscada_persistence_mysql powercommscada_report Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_reports COMMAND powercommscada_integration_mysql_reports)
set_tests_properties(powercommscada_integration_mysql_reports PROPERTIES TIMEOUT 180 LABELS "integration;mysql;report")

add_executable(powercommscada_integration_mysql_system_info test_mysql_system_info.cpp)
target_link_libraries(powercommscada_integration_mysql_system_info PRIVATE powercommscada_app powercommscada_persistence_mysql Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_integration_mysql_system_info COMMAND powercommscada_integration_mysql_system_info)
set_tests_properties(powercommscada_integration_mysql_system_info PROPERTIES TIMEOUT 120 LABELS "integration;mysql;system-info")

add_executable(powercommscada_integration_mysql_statistics test_mysql_statistics.cpp)
target_link_libraries(powercommscada_integration_mysql_statistics PRIVATE powercommscada_persistence_mysql powercommscada_statistics Qt6::Sql Qt6::Test)
add_test(NAME powercommscada_integration_mysql_statistics COMMAND powercommscada_integration_mysql_statistics)
set_tests_properties(powercommscada_integration_mysql_statistics PROPERTIES TIMEOUT 180 LABELS "integration;mysql;statistics")

# Opt-in external IEC 104 capability in the development Framework checkout.
if(TARGET powercommscada_forward_iec104_control)
    add_executable(powercommscada_forward_control_loopback test_forward_control_loopback.cpp)
    target_link_libraries(powercommscada_forward_control_loopback PRIVATE
        powercommscada_forward_iec104_control powercommscada_local_control_repository powercommscada_control_route_store Qt6::Test)
    add_test(NAME powercommscada_forward_control_loopback COMMAND powercommscada_forward_control_loopback)
    set_tests_properties(powercommscada_forward_control_loopback PROPERTIES TIMEOUT 25 LABELS "control;loopback")
endif()

add_executable(powercommscada_forward_control_gateway_test test_forward_control_gateway.cpp)
target_link_libraries(powercommscada_forward_control_gateway_test PRIVATE
    powercommscada_forward_control_gateway powercommscada_local_control_repository powercommscada_local_forward_downlink powercommscada_local_forward_worker powercommscada_control_route_store powercommforwarder_runtime powercommscada_forward_local_model Qt6::Test)
target_compile_definitions(powercommscada_forward_control_gateway_test PRIVATE SCADA_TEST_SERVER="$<TARGET_FILE:powercommscada-server>")
add_dependencies(powercommscada_forward_control_gateway_test powercommscada-server)
if(TARGET powercommscada_forward_iec104_control)
    target_compile_definitions(powercommscada_forward_control_gateway_test PRIVATE SCADA_TEST_NATIVE_104)
endif()
add_test(NAME powercommscada_forward_control_gateway_test COMMAND powercommscada_forward_control_gateway_test)
set_tests_properties(powercommscada_forward_control_gateway_test PROPERTIES TIMEOUT 110 LABELS "control;loopback;tls")

add_executable(powercommscada_local_control_recovery_test test_local_control_recovery.cpp)
target_link_libraries(powercommscada_local_control_recovery_test PRIVATE
    powercommscada_local_control_repository Qt6::Test Qt6::Sql)
add_test(NAME powercommscada_local_control_recovery_test COMMAND powercommscada_local_control_recovery_test)
set_tests_properties(powercommscada_local_control_recovery_test PROPERTIES TIMEOUT 30 LABELS "control;recovery")

add_executable(powercommscada_local_forward_control_administration_test test_local_forward_control_administration.cpp)
target_link_libraries(powercommscada_local_forward_control_administration_test PRIVATE
    powercommscada_app powercommscada_local_forward_worker powercommscada_local_forward_identity
    powercommscada_control powercommscada_local_control_repository powercommscada_control_route_store powercommforwarder_local_config Qt6::Test)
add_test(NAME powercommscada_local_forward_control_administration_test COMMAND powercommscada_local_forward_control_administration_test)
set_tests_properties(powercommscada_local_forward_control_administration_test PROPERTIES TIMEOUT 30 LABELS "control;configuration")

if(Python3_Interpreter_FOUND)
    add_test(NAME powercommscada_forward_control_administration_entry
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/acceptance/test_forward_control_administration_entry.py"
            --binary "$<TARGET_FILE:powercommscada-server>")
    set_tests_properties(powercommscada_forward_control_administration_entry PROPERTIES TIMEOUT 25 LABELS "control;configuration;loopback")
endif()
