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
powercommscada_add_unit_test(powercommscada_unit_persistence_contracts
    test_persistence_contracts.cpp)
target_link_libraries(powercommscada_unit_persistence_contracts PRIVATE
    powercommscada_persistence
    powercommscada_persistence_mysql)
powercommscada_add_unit_test(powercommscada_unit_package_foundation
    test_package_foundation.cpp)
target_link_libraries(powercommscada_unit_package_foundation PRIVATE
    powercommscada_project)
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
