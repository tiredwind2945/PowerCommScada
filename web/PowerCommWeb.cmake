# One dependency installation and one complete Web build for both service hosts.
find_program(POWERCOMM_WEB_NPM_EXECUTABLE npm REQUIRED)
set(POWERCOMM_WEB_ROOT "${PROJECT_SOURCE_DIR}/web")
set(POWERCOMM_WEB_OUTPUT "${PROJECT_BINARY_DIR}/web")
file(GLOB_RECURSE _powercomm_web_sources CONFIGURE_DEPENDS
    "${POWERCOMM_WEB_ROOT}/app/*" "${POWERCOMM_WEB_ROOT}/hosts/*"
    "${POWERCOMM_WEB_ROOT}/src/*" "${POWERCOMM_WEB_ROOT}/features/*"
    "${POWERCOMM_WEB_ROOT}/shell/*" "${POWERCOMM_WEB_ROOT}/forward/src/*"
    "${POWERCOMM_WEB_ROOT}/shared/*" "${POWERCOMM_WEB_ROOT}/prototypes/*"
    "${POWERCOMM_WEB_ROOT}/scripts/*")
file(GLOB _powercomm_web_contracts CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/contracts/equipment/v1/*.json")
file(GLOB _powercomm_web_shared_manifests CONFIGURE_DEPENDS "${POWERCOMM_WEB_ROOT}/shared/*/package.json")
add_custom_command(OUTPUT "${POWERCOMM_WEB_OUTPUT}/dependencies.stamp"
    COMMAND "${POWERCOMM_WEB_NPM_EXECUTABLE}" ci --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${POWERCOMM_WEB_OUTPUT}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${POWERCOMM_WEB_OUTPUT}/dependencies.stamp"
    WORKING_DIRECTORY "${POWERCOMM_WEB_ROOT}"
    DEPENDS "${POWERCOMM_WEB_ROOT}/package.json" "${POWERCOMM_WEB_ROOT}/package-lock.json" ${_powercomm_web_shared_manifests}
    VERBATIM)
add_custom_command(OUTPUT "${POWERCOMM_WEB_OUTPUT}/build.stamp"
    "${POWERCOMM_WEB_OUTPUT}/forward/index.html" "${POWERCOMM_WEB_OUTPUT}/forward/web-build.json"
    "${POWERCOMM_WEB_OUTPUT}/scada/index.html" "${POWERCOMM_WEB_OUTPUT}/scada/web-build.json"
    "${POWERCOMM_WEB_OUTPUT}/powercomm_web.qrc"
    COMMAND "${POWERCOMM_WEB_NPM_EXECUTABLE}" run build -- --outDir "${POWERCOMM_WEB_OUTPUT}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${POWERCOMM_WEB_OUTPUT}/build.stamp"
    WORKING_DIRECTORY "${POWERCOMM_WEB_ROOT}"
    DEPENDS ${_powercomm_web_sources} ${_powercomm_web_contracts}
        "${POWERCOMM_WEB_ROOT}/index.html" "${POWERCOMM_WEB_ROOT}/vite.config.mjs"
        "${POWERCOMM_WEB_OUTPUT}/dependencies.stamp"
    VERBATIM)
add_custom_target(powercomm_web DEPENDS "${POWERCOMM_WEB_OUTPUT}/build.stamp")
set(POWERCOMM_WEB_RCC "${POWERCOMM_WEB_OUTPUT}/qrc_powercomm_web.cpp")
add_custom_command(OUTPUT "${POWERCOMM_WEB_RCC}"
    COMMAND Qt6::rcc --name powercommscada_web_shell --output "${POWERCOMM_WEB_RCC}" "${POWERCOMM_WEB_OUTPUT}/powercomm_web.qrc"
    DEPENDS "${POWERCOMM_WEB_OUTPUT}/build.stamp" Qt6::rcc
    VERBATIM)
set_source_files_properties("${POWERCOMM_WEB_RCC}" PROPERTIES GENERATED TRUE)

add_custom_target(powercomm_web_rcc DEPENDS "${POWERCOMM_WEB_RCC}")
add_dependencies(powercomm_web_rcc powercomm_web)
