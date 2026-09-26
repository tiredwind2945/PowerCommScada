# 应用级集成测试使用真实回环端口，验证组合根、HTTP 适配与模块生命周期。
add_executable(powercommscada_integration_application
    test_application.cpp
)

target_link_libraries(powercommscada_integration_application
    PRIVATE
        powercommscada_app
        powercommscada_project
        powercommscada_integration_forward
        powercommscada_transport_qttlsframe
        powercommscada_transport_qthttp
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
set_tests_properties(powercommscada_integration_application PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}"
    TIMEOUT 60
    LABELS "integration;http"
)

# Opt-in cross-repository process test. The Forward executable is built in its
# own repository; SCADA never copies or recompiles its implementation.
set(POWERCOMMFORWARDER_TEST_EXECUTABLE "" CACHE FILEPATH
    "Built powercomm-forwarderd executable for the managed publication process test")
if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION
   AND EXISTS "${POWERCOMMFORWARDER_TEST_EXECUTABLE}")
    add_executable(powercommscada_integration_forward_process_publication
        test_forward_process_publication.cpp)
    target_link_libraries(powercommscada_integration_forward_process_publication PRIVATE
        powercommscada_app powercommscada_project
        powercommscada_integration_forward powercommscada_transport_qttlsframe
        PowerComm::App Qt6::Test)
    target_compile_definitions(powercommscada_integration_forward_process_publication PRIVATE
        FORWARDER_TEST_EXECUTABLE="${POWERCOMMFORWARDER_TEST_EXECUTABLE}")
    add_test(NAME powercommscada_integration_forward_process_publication
        COMMAND powercommscada_integration_forward_process_publication)
    set_tests_properties(powercommscada_integration_forward_process_publication PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}"
        TIMEOUT 30
        LABELS "integration;forward;process")

    add_executable(powercommscada_integration_forward_event_delivery test_forward_event_delivery.cpp)
    target_link_libraries(powercommscada_integration_forward_event_delivery PRIVATE
        powercommscada_app powercommscada_project powercommscada_persistence_mysql
        powercommscada_integration_forward PowerComm::App Qt6::Test)
    target_compile_definitions(powercommscada_integration_forward_event_delivery PRIVATE
        FORWARDER_TEST_EXECUTABLE="${POWERCOMMFORWARDER_TEST_EXECUTABLE}")
    add_test(NAME powercommscada_integration_forward_event_delivery COMMAND powercommscada_integration_forward_event_delivery)
    set_tests_properties(powercommscada_integration_forward_event_delivery PROPERTIES TIMEOUT 120 LABELS "integration;mysql;forward;events")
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
