include_guard(GLOBAL)

add_executable(powercomm-product-runtime-probe
    "${CMAKE_CURRENT_LIST_DIR}/runtime-probe.cpp")
target_link_libraries(powercomm-product-runtime-probe PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
target_compile_features(powercomm-product-runtime-probe PRIVATE cxx_std_17)

# Both selected installations need the same manifest verifier and controller.
foreach(_component IN ITEMS Forward Scada)
    install(TARGETS powercomm-product-runtime-probe RUNTIME DESTINATION bin COMPONENT ${_component})
    install(PROGRAMS "${CMAKE_CURRENT_LIST_DIR}/deploy.py"
        DESTINATION share/powercomm/product COMPONENT ${_component})
    install(FILES "${CMAKE_CURRENT_LIST_DIR}/package.py" "${CMAKE_CURRENT_LIST_DIR}/runtime.py"
        "${CMAKE_CURRENT_LIST_DIR}/instance.py"
        "${CMAKE_CURRENT_LIST_DIR}/instance_backup.py" "${CMAKE_CURRENT_LIST_DIR}/instance_storage.py"
        "${CMAKE_CURRENT_LIST_DIR}/instance_tasks.py"
        "${CMAKE_CURRENT_LIST_DIR}/instance_host.py" "${CMAKE_CURRENT_LIST_DIR}/instance_maintenance.py"
        "${CMAKE_CURRENT_LIST_DIR}/instance_generation.py" "${CMAKE_CURRENT_LIST_DIR}/instance_restore.py"
        DESTINATION share/powercomm/product COMPONENT ${_component})
endforeach()
install(PROGRAMS "${PROJECT_SOURCE_DIR}/install/bin/install.py"
    DESTINATION install/bin COMPONENT Scada)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/installer.py" "${CMAKE_CURRENT_LIST_DIR}/database_permissions.py"
    "${CMAKE_CURRENT_LIST_DIR}/pdf_runtime.py"
    "${CMAKE_CURRENT_LIST_DIR}/pdf_permissions.py"
    DESTINATION share/powercomm/product COMPONENT Scada)
install(PROGRAMS "${CMAKE_CURRENT_LIST_DIR}/one_click.py"
    DESTINATION share/powercomm/product COMPONENT Scada)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/ONE-CLICK.md"
              "${CMAKE_CURRENT_LIST_DIR}/business_init.py"
              "${CMAKE_CURRENT_LIST_DIR}/https_proxy.py"
              "${CMAKE_CURRENT_LIST_DIR}/https_verify.py"
              "${CMAKE_CURRENT_LIST_DIR}/preflight.py"
              "${CMAKE_CURRENT_LIST_DIR}/prepare_mysql.py"
              "${CMAKE_CURRENT_LIST_DIR}/managed_mysql.py"
    DESTINATION share/powercomm/product COMPONENT Scada)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/templates/powercomm-forwarder.service.in"
    DESTINATION share/powercomm/product/templates COMPONENT Forward)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/templates/powercomm-scada.service.in"
    DESTINATION share/powercomm/product/templates COMPONENT Scada)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/templates/powercomm-mysql-memory.conf.example"
    DESTINATION share/powercomm/product/templates COMPONENT Scada)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/templates/powercomm-mysql-jemalloc.conf.example"
    DESTINATION share/powercomm/product/templates COMPONENT Scada)
install(PROGRAMS "${CMAKE_CURRENT_LIST_DIR}/powercomm-scada-launch"
    DESTINATION bin COMPONENT Scada)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(UNIX AND POWERCOMMSCADA_BUILD_TESTS AND Python3_Interpreter_FOUND)
    add_test(NAME powercomm_product_deployment
        COMMAND "${Python3_EXECUTABLE}" -m unittest discover
            -s "${CMAKE_CURRENT_LIST_DIR}/tests" -v)
    set_tests_properties(powercomm_product_deployment PROPERTIES TIMEOUT 120)
    foreach(_suite IN ITEMS common source)
        add_test(NAME powercomm_delivery_${_suite}
            COMMAND "${Python3_EXECUTABLE}" -m unittest discover
                -s "${CMAKE_CURRENT_LIST_DIR}/../${_suite}/tests" -v)
        set_tests_properties(powercomm_delivery_${_suite} PROPERTIES TIMEOUT 120)
    endforeach()
    add_test(NAME powercomm_development_launchers
        COMMAND "${Python3_EXECUTABLE}" -m unittest discover
            -s "${PROJECT_SOURCE_DIR}/tools/dev/tests" -v)
endif()
