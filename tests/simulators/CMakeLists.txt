# Development-only sources; never part of Forward/Scada install components.
add_library(powercomm_simulator_support STATIC simulatorconfig.cpp simulatorconfig.h simulatorruntime.cpp simulatorruntime.h)
target_link_libraries(powercomm_simulator_support PUBLIC Qt6::Core Qt6::Network
    PowerComm::IEC104 PowerComm::IEC61850Server PowerComm::AppModel)
target_include_directories(powercomm_simulator_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(powercomm_device_simulator main.cpp)
set_target_properties(powercomm_device_simulator PROPERTIES OUTPUT_NAME powercomm-device-simulator)
target_link_libraries(powercomm_device_simulator PRIVATE powercomm_simulator_support)
add_executable(powercomm_104_receiver receiver104.cpp)
set_target_properties(powercomm_104_receiver PROPERTIES OUTPUT_NAME powercomm-104-receiver)
target_link_libraries(powercomm_104_receiver PRIVATE Qt6::Core Qt6::Network PowerComm::IEC104)

# Isolated open-loop load source. This is never installed with the product.
add_executable(powercomm_104_open_loop open_loop_104.cpp)
target_link_libraries(powercomm_104_open_loop PRIVATE Qt6::Core Qt6::Network PowerComm::IEC104)
add_executable(powercomm_104_gateway_probe gateway104.cpp)
target_link_libraries(powercomm_104_gateway_probe PRIVATE Qt6::Core PowerComm::App)

if(POWERCOMMSCADA_BUILD_TESTS)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    add_executable(powercomm_simulator_tests simulatortests.cpp)
    target_link_libraries(powercomm_simulator_tests PRIVATE powercomm_simulator_support PowerComm::App
        PowerComm::IEC61850Client Qt6::Test)
    target_compile_definitions(powercomm_simulator_tests PRIVATE
        SIMULATOR_EXECUTABLE="$<TARGET_FILE:powercomm_device_simulator>"
        FORWARDER_EXECUTABLE="$<TARGET_FILE:powercommforwarder>"
        SIMULATOR_EXAMPLE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
    add_dependencies(powercomm_simulator_tests powercomm_device_simulator powercommforwarder)
    add_test(NAME powercomm_simulator_tests COMMAND powercomm_simulator_tests)
    set_tests_properties(powercomm_simulator_tests PROPERTIES TIMEOUT 120 LABELS "simulation;integration;iec104;iec61850")
    if(Python3_Interpreter_FOUND AND UNIX)
        set(_simulator_test_python "${Python3_EXECUTABLE}")
        if(POWERCOMMSCADA_CONTRACT_PYTHON)
            set(_simulator_test_python "${POWERCOMMSCADA_CONTRACT_PYTHON}")
        endif()
        add_test(NAME powercomm_simulator_cli_tests COMMAND "${_simulator_test_python}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_simulator_cli.py" --executable "$<TARGET_FILE:powercomm_device_simulator>")
        set_tests_properties(powercomm_simulator_cli_tests PROPERTIES TIMEOUT 60 LABELS "simulation;process")
        add_test(NAME powercomm_104_open_loop_tests COMMAND "${_simulator_test_python}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_open_loop_104.py"
            --source "$<TARGET_FILE:powercomm_104_open_loop>" --receiver "$<TARGET_FILE:powercomm_104_receiver>")
        set_tests_properties(powercomm_104_open_loop_tests PROPERTIES TIMEOUT 60 LABELS "simulation;integration;iec104")
        add_test(NAME powercomm_104_journal_audit_tests COMMAND "${_simulator_test_python}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_104_journals.py")
        set_tests_properties(powercomm_104_journal_audit_tests PROPERTIES TIMEOUT 30 LABELS "simulation;iec104")
    endif()
endif()
