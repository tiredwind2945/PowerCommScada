include_guard(GLOBAL)

# Call after defining the daemon target. Qt's TLS backend is explicitly verified
# by the release packer; a bare CMake install remains a developer installation.
function(powercomm_install_delivery_assets)
    cmake_parse_arguments(DELIVERY "" "TARGET" "" ${ARGN})
    if(NOT TARGET ${DELIVERY_TARGET})
        message(FATAL_ERROR "powercomm_install_delivery_assets requires a daemon TARGET")
    endif()
    set(_assets "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    add_executable(powercomm-runtime-probe "${_assets}/runtime-probe.cpp")
    target_link_libraries(powercomm-runtime-probe PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
    target_compile_features(powercomm-runtime-probe PRIVATE cxx_std_17)
    install(TARGETS powercomm-runtime-probe RUNTIME DESTINATION bin COMPONENT Forward)
    install(PROGRAMS "${_assets}/powercomm-launch" DESTINATION bin COMPONENT Forward)
    # Legacy standalone deploy scripts/templates remain historical source only.
    install(FILES "${_assets}/../../dependencies/dependencies.lock.json"
            DESTINATION share/powercomm/packaging COMPONENT Forward)
endfunction()
