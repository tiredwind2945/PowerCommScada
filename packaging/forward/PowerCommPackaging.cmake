include_guard(GLOBAL)

# Call after defining the daemon target. Qt's TLS backend is explicitly verified
# by the release packer; a bare CMake install remains a developer installation.
function(powercomm_install_delivery_assets)
    cmake_parse_arguments(DELIVERY "" "TARGET;WEB_DIR" "" ${ARGN})
    if(NOT TARGET ${DELIVERY_TARGET})
        message(FATAL_ERROR "powercomm_install_delivery_assets requires a daemon TARGET")
    endif()
    if(NOT DELIVERY_WEB_DIR)
        message(FATAL_ERROR "powercomm_install_delivery_assets requires WEB_DIR")
    endif()
    set(_assets "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    add_executable(powercomm-runtime-probe "${_assets}/runtime-probe.cpp")
    target_link_libraries(powercomm-runtime-probe PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
    target_compile_features(powercomm-runtime-probe PRIVATE cxx_std_17)
    install(TARGETS powercomm-runtime-probe RUNTIME DESTINATION bin COMPONENT Forward)
    install(PROGRAMS "${_assets}/powercomm-launch" DESTINATION bin COMPONENT Forward)
    install(PROGRAMS "${_assets}/deploy.py" DESTINATION share/powercomm/packaging COMPONENT Forward)
    install(FILES "${_assets}/powercomm-forwarder.service"
        "${_assets}/powercomm-forwarder-managed.service"
        "${_assets}/managed.env.example"
                  "${_assets}/forwarder.env.example"
                  "${_assets}/dependencies.lock.json"
                  "${_assets}/README.md"
            DESTINATION share/powercomm/packaging COMPONENT Forward)
    install(CODE "if(NOT EXISTS \"${DELIVERY_WEB_DIR}/index.html\")\n  message(FATAL_ERROR \"Web bundle missing; run npm --prefix web/forward run build before installing\")\nendif()" COMPONENT Forward)
endfunction()
