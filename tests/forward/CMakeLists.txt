# Forward runtime, persistence and process tests for the unified source tree.
find_package(Qt6 6.10 REQUIRED COMPONENTS Test)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(powercommforwarder_local_iec104_fixture local_iec104_fixture.cpp)
    target_link_libraries(powercommforwarder_local_iec104_fixture PRIVATE powercommforwarder_runtime Qt6::Core)
endif()

add_executable(powercommforwarder_local_config_tests local_forward_config_tests.cpp)
add_executable(powercommforwarder_local_config_crash_fixture local_config_crash_fixture.cpp)
target_link_libraries(powercommforwarder_local_config_crash_fixture PRIVATE powercommforwarder_local_config Qt6::Core)
add_dependencies(powercommforwarder_local_config_tests powercommforwarder_local_config_crash_fixture)
target_compile_definitions(powercommforwarder_local_config_tests PRIVATE
    LOCAL_CONFIG_CRASH_FIXTURE="$<TARGET_FILE:powercommforwarder_local_config_crash_fixture>")
target_link_libraries(powercommforwarder_local_config_tests PRIVATE
    powercommforwarder_local_config Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_local_config_tests COMMAND powercommforwarder_local_config_tests)
set_tests_properties(powercommforwarder_local_config_tests PROPERTIES TIMEOUT 60)

add_executable(powercommforwarder_local_model_tests local_forward_model_tests.cpp)
target_link_libraries(powercommforwarder_local_model_tests PRIVATE
    powercommscada_forward_local_model powercommscada_local_forward_worker powercommforwarder_transport Qt6::Test Qt6::Sql)
target_compile_definitions(powercommforwarder_local_model_tests PRIVATE
    FORWARDER_EXECUTABLE="$<TARGET_FILE:powercommforwarder>"
    LOCAL_POINT_FIXTURES="${PROJECT_SOURCE_DIR}/tests/fixtures/pointtables")
add_dependencies(powercommforwarder_local_model_tests powercommforwarder)
add_test(NAME powercommforwarder_local_model_tests COMMAND powercommforwarder_local_model_tests)
set_tests_properties(powercommforwarder_local_model_tests PROPERTIES TIMEOUT 60)

add_executable(powercommforwarder_local_frame_tests local_runtime_frame_tests.cpp)
target_link_libraries(powercommforwarder_local_frame_tests PRIVATE powercomm_forwardwire Qt6::Test)
add_test(NAME powercommforwarder_local_frame_tests COMMAND powercommforwarder_local_frame_tests)
set_tests_properties(powercommforwarder_local_frame_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_local_socket_tests local_runtime_socket_tests.cpp)
target_link_libraries(powercommforwarder_local_socket_tests PRIVATE powercomm_local_transport Qt6::Test)
add_test(NAME powercommforwarder_local_socket_tests COMMAND powercommforwarder_local_socket_tests)
set_tests_properties(powercommforwarder_local_socket_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_partitioned_journal_tests partitioned_journal_tests.cpp)
target_link_libraries(powercommforwarder_partitioned_journal_tests PRIVATE
    powercommforwarder_scada powercommscada_integration_forward powercomm_forwardmodel Qt6::Test)
add_test(NAME powercommforwarder_partitioned_journal_tests COMMAND powercommforwarder_partitioned_journal_tests)
set_tests_properties(powercommforwarder_partitioned_journal_tests PROPERTIES TIMEOUT 60)

add_executable(powercommforwarder_ev8000pointendpoint_tests ev8000pointendpoint_tests.cpp)
set_target_properties(powercommforwarder_ev8000pointendpoint_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_ev8000pointendpoint_tests PRIVATE powercommforwarder_runtime Qt6::Test)
add_test(NAME powercommforwarder_ev8000pointendpoint_tests COMMAND powercommforwarder_ev8000pointendpoint_tests)

add_executable(powercommforwarder_ev8000udpcodec_tests ev8000udpcodec_tests.cpp)
set_target_properties(powercommforwarder_ev8000udpcodec_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_ev8000udpcodec_tests PRIVATE powercommforwarder_runtime Qt6::Test)
add_test(NAME powercommforwarder_ev8000udpcodec_tests COMMAND powercommforwarder_ev8000udpcodec_tests)

add_executable(powercommforwarder_ev8000udpsender_tests ev8000udpsender_tests.cpp)
set_target_properties(powercommforwarder_ev8000udpsender_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_ev8000udpsender_tests PRIVATE powercommforwarder_runtime Qt6::Test)
add_test(NAME powercommforwarder_ev8000udpsender_tests COMMAND powercommforwarder_ev8000udpsender_tests)

add_executable(powercommforwarder_runtime_tests runtime_tests.cpp)
set_target_properties(powercommforwarder_runtime_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_runtime_tests PRIVATE powercommforwarder_core powercommscada_integration_forward Qt6::Test)
target_compile_definitions(powercommforwarder_runtime_tests PRIVATE
    FORWARDER_EXECUTABLE="$<TARGET_FILE:powercommforwarder>")
set(POWERCOMMSCADA_FORWARD_CONTRACT_DIR
    "${PROJECT_SOURCE_DIR}/contracts/forward/v1"
    CACHE PATH "Forward v1 contract directory for service contract tests")
if(NOT EXISTS "${POWERCOMMSCADA_FORWARD_CONTRACT_DIR}/examples/forward-hello.json")
    message(FATAL_ERROR "Forward contract examples are required: ${POWERCOMMSCADA_FORWARD_CONTRACT_DIR}")
endif()
target_compile_definitions(powercommforwarder_runtime_tests PRIVATE
    SCADA_FORWARD_CONTRACT_DIR="${POWERCOMMSCADA_FORWARD_CONTRACT_DIR}")
add_dependencies(powercommforwarder_runtime_tests powercommforwarder)
add_test(NAME powercommforwarder_runtime_tests COMMAND powercommforwarder_runtime_tests)
# Includes independent TLS handshakes and bounded select/execute timeout cases,
# Full TLS/expiry coverage takes about 91 seconds on the review host. Keep
# bounded scenario timeouts and allow headroom for the complete suite.
set_tests_properties(powercommforwarder_runtime_tests PROPERTIES TIMEOUT 180)

add_executable(powercommforwarder_durable_event_queue_tests durable_event_queue_tests.cpp)
add_executable(powercommforwarder_maintenance_protocol_queue_tests maintenance_protocol_queue_tests.cpp)
set_target_properties(powercommforwarder_maintenance_protocol_queue_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_maintenance_protocol_queue_tests PRIVATE powercommforwarder_storage Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_maintenance_protocol_queue_tests COMMAND powercommforwarder_maintenance_protocol_queue_tests)
set_tests_properties(powercommforwarder_maintenance_protocol_queue_tests PROPERTIES TIMEOUT 30)
add_executable(powercommforwarder_durable_observation_queue_tests durable_observation_queue_tests.cpp)
set_target_properties(powercommforwarder_durable_observation_queue_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_durable_observation_queue_tests PRIVATE powercommforwarder_scada Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_durable_observation_queue_tests COMMAND powercommforwarder_durable_observation_queue_tests)
set_tests_properties(powercommforwarder_durable_observation_queue_tests PROPERTIES TIMEOUT 60)

# Both limits are exercised against the production storage implementation.
add_executable(forward_observation_pending_benchmark EXCLUDE_FROM_ALL observation_pending_benchmark.cpp)
target_link_libraries(forward_observation_pending_benchmark PRIVATE powercommforwarder_storage Qt6::Core Qt6::Sql)

add_executable(powercommforwarder_capability_negotiation_tests capability_negotiation_tests.cpp)
set_target_properties(powercommforwarder_capability_negotiation_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_capability_negotiation_tests PRIVATE powercommforwarder_scada Qt6::Test)
add_test(NAME powercommforwarder_capability_negotiation_tests COMMAND powercommforwarder_capability_negotiation_tests)
set_tests_properties(powercommforwarder_capability_negotiation_tests PROPERTIES TIMEOUT 30)
set_target_properties(powercommforwarder_durable_event_queue_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_durable_event_queue_tests PRIVATE powercommforwarder_scada Qt6::Test)
add_test(NAME powercommforwarder_durable_event_queue_tests COMMAND powercommforwarder_durable_event_queue_tests)
set_tests_properties(powercommforwarder_durable_event_queue_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_durable_forward_queue_tests durable_forward_queue_tests.cpp)
set_target_properties(powercommforwarder_durable_forward_queue_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_durable_forward_queue_tests PRIVATE powercommforwarder_runtime Qt6::Test)
add_test(NAME powercommforwarder_durable_forward_queue_tests COMMAND powercommforwarder_durable_forward_queue_tests)
set_tests_properties(powercommforwarder_durable_forward_queue_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_storagepolicy_tests storagepolicy_tests.cpp)
set_target_properties(powercommforwarder_storagepolicy_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_storagepolicy_tests PRIVATE powercommforwarder_core Qt6::Test)
add_test(NAME powercommforwarder_storagepolicy_tests COMMAND powercommforwarder_storagepolicy_tests)
set_tests_properties(powercommforwarder_storagepolicy_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_pointtableimport_tests pointtableimport_tests.cpp)
set_target_properties(powercommforwarder_pointtableimport_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_pointtableimport_tests PRIVATE powercommforwarder_configuration Qt6::Test)
add_test(NAME powercommforwarder_pointtableimport_tests COMMAND powercommforwarder_pointtableimport_tests)
set_tests_properties(powercommforwarder_pointtableimport_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_xlsxpointtable_tests xlsxpointtable_tests.cpp)
set_target_properties(powercommforwarder_xlsxpointtable_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_xlsxpointtable_tests PRIVATE powercommforwarder_configuration Qt6::Test ZLIB::ZLIB)
add_test(NAME powercommforwarder_xlsxpointtable_tests COMMAND powercommforwarder_xlsxpointtable_tests)
set_tests_properties(powercommforwarder_xlsxpointtable_tests PROPERTIES TIMEOUT 30)

if(UNIX)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
    add_test(NAME powercommforwarder_management_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/management_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>
            --web-root ${CMAKE_CURRENT_SOURCE_DIR}/web-fixture)
    set_tests_properties(powercommforwarder_management_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_point_import_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/point_import_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>
            --web-root ${CMAKE_CURRENT_SOURCE_DIR}/web-fixture)
    set_tests_properties(powercommforwarder_point_import_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_forward_policy_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/forward_policy_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>)
    set_tests_properties(powercommforwarder_forward_policy_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_storage_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/storage_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>
            --web-root ${CMAKE_CURRENT_SOURCE_DIR}/web-fixture)
    set_tests_properties(powercommforwarder_storage_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_forward_queue_maintenance_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/forward_queue_maintenance_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>
            --web-root ${CMAKE_CURRENT_SOURCE_DIR}/web-fixture)
    set_tests_properties(powercommforwarder_forward_queue_maintenance_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_iec61850_api_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/iec61850_api_test.py
            --executable $<TARGET_FILE:powercommforwarder>
            --web-root ${CMAKE_CURRENT_SOURCE_DIR}/web-fixture)
    set_tests_properties(powercommforwarder_iec61850_api_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_config_authority_tests
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/config_authority_test.py
            --executable $<TARGET_FILE:powercommforwarder>)
    set_tests_properties(powercommforwarder_config_authority_tests PROPERTIES TIMEOUT 120)
    add_test(NAME powercommforwarder_packaging_tests
        COMMAND ${Python3_EXECUTABLE} -m unittest discover
            -s ${PROJECT_SOURCE_DIR}/packaging/legacy/forward-v1/tests -v)
    set_tests_properties(powercommforwarder_packaging_tests PROPERTIES TIMEOUT 60)
endif()

add_executable(powercommforwarder_iec104_acceptance iec104_acceptance.cpp)
set_target_properties(powercommforwarder_iec104_acceptance PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_iec104_acceptance PRIVATE powercommforwarder_core Qt6::Test)
target_compile_definitions(powercommforwarder_iec104_acceptance PRIVATE
    FORWARDER_EXECUTABLE="$<TARGET_FILE:powercommforwarder>"
    FORWARDER_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/web-fixture"
    PATROL_RECEIVER_SCRIPT="${CMAKE_SOURCE_DIR}/tests/acceptance/patrol_udp_receiver.py")
add_dependencies(powercommforwarder_iec104_acceptance powercommforwarder)
add_test(NAME powercommforwarder_iec104_acceptance COMMAND powercommforwarder_iec104_acceptance twoChannelsTwoHundredPoints)
set_tests_properties(powercommforwarder_iec104_acceptance PROPERTIES TIMEOUT 180)
add_test(NAME powercommforwarder_patrol_udp_acceptance COMMAND powercommforwarder_iec104_acceptance patrolUdpPointForwarding)
set_tests_properties(powercommforwarder_patrol_udp_acceptance PROPERTIES TIMEOUT 120)

add_executable(powercommforwarder_iec61850resources_tests iec61850resources_tests.cpp)
set_target_properties(powercommforwarder_iec61850resources_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_iec61850resources_tests PRIVATE powercommforwarder_configuration Qt6::Test)
target_compile_definitions(powercommforwarder_iec61850resources_tests PRIVATE
    FORWARDER_IEC61850_SCD="${CMAKE_CURRENT_SOURCE_DIR}/data/iec61850_minimal.scd")
add_test(NAME powercommforwarder_iec61850resources_tests COMMAND powercommforwarder_iec61850resources_tests)
set_tests_properties(powercommforwarder_iec61850resources_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_iec61850_fixture iec61850_fixture.cpp)
target_link_libraries(powercommforwarder_iec61850_fixture PRIVATE powercommforwarder_core)
target_compile_definitions(powercommforwarder_iec61850_fixture PRIVATE
    FORWARDER_IEC61850_SCD="${CMAKE_CURRENT_SOURCE_DIR}/data/iec61850_minimal.scd")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_EXECUTABLE)
    add_test(NAME powercommforwarder_local_mms_http
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_forward_mms_http.py
            $<TARGET_FILE:powercommscada-server> $<TARGET_FILE:powercommforwarder>
            $<TARGET_FILE:powercommforwarder_iec61850_fixture>)
    set_tests_properties(powercommforwarder_local_mms_http PROPERTIES TIMEOUT 75)
    add_test(NAME powercommforwarder_local_first_values
        COMMAND ${CMAKE_COMMAND} -E env
            FORWARD_LOCAL_PLATFORM=$<TARGET_FILE:powercommscada-server>
            FORWARD_LOCAL_FORWARD=$<TARGET_FILE:powercommforwarder>
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_forward_first_values.py
            --points 1200 --per-channel 300 --deadline 45)
    set_tests_properties(powercommforwarder_local_first_values PROPERTIES
        TIMEOUT 120 LABELS "iec104;configuration;loopback")
    add_test(NAME powercommforwarder_local_soe_recovery
        COMMAND ${CMAKE_COMMAND} -E env
            FORWARD_LOCAL_PLATFORM=$<TARGET_FILE:powercommscada-server>
            FORWARD_LOCAL_FORWARD=$<TARGET_FILE:powercommforwarder>
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_forward_soe_recovery.py
            --per-source 1800 --require-gaps)
    set_tests_properties(powercommforwarder_local_soe_recovery PROPERTIES
        TIMEOUT 110 LABELS "iec104;soe;loopback")
    add_test(NAME powercommforwarder_local_soe_mixed
        COMMAND ${CMAKE_COMMAND} -E env
            FORWARD_LOCAL_PLATFORM=$<TARGET_FILE:powercommscada-server>
            FORWARD_LOCAL_FORWARD=$<TARGET_FILE:powercommforwarder>
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_forward_soe_recovery.py
            --per-source 1800 --require-gaps --mixed)
    set_tests_properties(powercommforwarder_local_soe_mixed PROPERTIES
        TIMEOUT 110 LABELS "iec104;soe;loopback")
    add_test(NAME powercommforwarder_local_soe_disk_restart
        COMMAND ${CMAKE_COMMAND} -E env
            FORWARD_LOCAL_PLATFORM=$<TARGET_FILE:powercommscada-server>
            FORWARD_LOCAL_FORWARD=$<TARGET_FILE:powercommforwarder>
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_forward_soe_recovery.py
            --per-source 1800 --require-gaps --mixed --restart)
    set_tests_properties(powercommforwarder_local_soe_disk_restart PROPERTIES
        TIMEOUT 160 LABELS "iec104;soe;loopback;recovery")
    add_test(NAME powercommforwarder_local_control_capacity
        COMMAND ${CMAKE_COMMAND} -E env
            FORWARD_LOCAL_PLATFORM=$<TARGET_FILE:powercommscada-server>
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/local_control_capacity.py
            $<TARGET_FILE:powercommforwarder_local_iec104_fixture>)
    set_tests_properties(powercommforwarder_local_control_capacity PROPERTIES
        TIMEOUT 150 LABELS "control;configuration;capacity;loopback")
endif()

add_executable(powercommforwarder_iec61850_soe_tests iec61850_soe_tests.cpp)
set_target_properties(powercommforwarder_iec61850_soe_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_iec61850_soe_tests PRIVATE powercommforwarder_scada Qt6::Test)
target_compile_definitions(powercommforwarder_iec61850_soe_tests PRIVATE
    FORWARDER_IEC61850_SCD="${CMAKE_CURRENT_SOURCE_DIR}/data/iec61850_minimal.scd")
add_test(NAME powercommforwarder_iec61850_soe_tests COMMAND powercommforwarder_iec61850_soe_tests)
set_tests_properties(powercommforwarder_iec61850_soe_tests PROPERTIES TIMEOUT 60)

add_executable(powercommforwarder_scada_managed_iec61850_tests scada_managed_iec61850_tests.cpp)
set_target_properties(powercommforwarder_scada_managed_iec61850_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_scada_managed_iec61850_tests PRIVATE powercommforwarder_scada Qt6::Test)
add_test(NAME powercommforwarder_scada_managed_iec61850_tests COMMAND powercommforwarder_scada_managed_iec61850_tests)
set_tests_properties(powercommforwarder_scada_managed_iec61850_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_iec61850_acceptance iec61850_acceptance.cpp)
set_target_properties(powercommforwarder_iec61850_acceptance PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_iec61850_acceptance PRIVATE powercommforwarder_core Qt6::Test)
target_compile_definitions(powercommforwarder_iec61850_acceptance PRIVATE
    FORWARDER_EXECUTABLE="$<TARGET_FILE:powercommforwarder>"
    FORWARDER_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/web-fixture"
    FORWARDER_IEC61850_SCD="${CMAKE_CURRENT_SOURCE_DIR}/data/iec61850_minimal.scd")
add_dependencies(powercommforwarder_iec61850_acceptance powercommforwarder)
add_test(NAME powercommforwarder_iec61850_acceptance COMMAND powercommforwarder_iec61850_acceptance)
set_tests_properties(powercommforwarder_iec61850_acceptance PROPERTIES TIMEOUT 180)

# Test-only actual IEC104 source and saved-model generator for systemd managed-mode acceptance.
add_executable(powercommforwarder_managed_systemd_fixture managed_systemd_fixture.cpp)
target_link_libraries(powercommforwarder_managed_systemd_fixture PRIVATE powercommforwarder_core)

add_executable(powercommforwarder_configuration_repository_tests local_configuration_repository_tests.cpp)
set_target_properties(powercommforwarder_configuration_repository_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_configuration_repository_tests PRIVATE
    powercommforwarder_configuration_repository Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_configuration_repository_tests COMMAND powercommforwarder_configuration_repository_tests)
set_tests_properties(powercommforwarder_configuration_repository_tests PROPERTIES TIMEOUT 30)

add_test(NAME powercommforwarder_web_management_tests
    COMMAND "${POWERCOMM_WEB_NPM_EXECUTABLE}" --prefix "${PROJECT_SOURCE_DIR}/web" run test:forward)
add_test(NAME powercommforwarder_web_sites_tests
    COMMAND "${CMAKE_COMMAND}" -E env "POWERCOMM_WEB_TEST_OUTPUT=${POWERCOMM_WEB_OUTPUT}/scada"
        "${POWERCOMM_WEB_NPM_EXECUTABLE}" --prefix "${PROJECT_SOURCE_DIR}/web" run test:sites)
set_tests_properties(powercommforwarder_web_management_tests powercommforwarder_web_sites_tests PROPERTIES TIMEOUT 60)

add_executable(powercommforwarder_control_simulation_tests control_simulation_tests.cpp)
set_target_properties(powercommforwarder_control_simulation_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_control_simulation_tests PRIVATE powercommforwarder_storage Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_control_simulation_tests COMMAND powercommforwarder_control_simulation_tests)
set_tests_properties(powercommforwarder_control_simulation_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_protocol_control_repository_tests protocol_control_repository_tests.cpp)
set_target_properties(powercommforwarder_protocol_control_repository_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_protocol_control_repository_tests PRIVATE powercommforwarder_storage Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_protocol_control_repository_tests COMMAND powercommforwarder_protocol_control_repository_tests)
set_tests_properties(powercommforwarder_protocol_control_repository_tests PROPERTIES TIMEOUT 30)

add_executable(powercommforwarder_protocol_control_executor_tests protocol_control_executor_tests.cpp)
set_target_properties(powercommforwarder_protocol_control_executor_tests PROPERTIES AUTOMOC ON)
target_link_libraries(powercommforwarder_protocol_control_executor_tests PRIVATE powercommforwarder_scada Qt6::Test Qt6::Sql)
add_test(NAME powercommforwarder_protocol_control_executor_tests COMMAND powercommforwarder_protocol_control_executor_tests)
set_tests_properties(powercommforwarder_protocol_control_executor_tests PROPERTIES TIMEOUT 30)

add_test(NAME powercommforwarder_channel_state_tests COMMAND powercommforwarder_runtime_tests managedChannelStateObservesRealIec104AndHonorsNegotiation)
set_tests_properties(powercommforwarder_channel_state_tests PROPERTIES TIMEOUT 45 LABELS "forward;tls;iec104")

add_test(NAME powercommforwarder_protocol_events_tests COMMAND powercommforwarder_runtime_tests managedProtocolEventsPersistOfflineAndAcknowledgeExactBatch)
set_tests_properties(powercommforwarder_protocol_events_tests PROPERTIES TIMEOUT 45 LABELS "forward;tls;iec104;fault")
