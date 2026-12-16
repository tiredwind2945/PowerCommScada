include_guard(GLOBAL)

# Only this dependency boundary knows the external Framework checkout. Products
# consume its public targets; the Framework sources remain independently owned.
set(POWERCOMMFRAMEWORK_SOURCE_DIR "${PROJECT_SOURCE_DIR}/../powercommframework"
    CACHE PATH "PowerCommFramework checkout; empty selects installed packages")

function(powercomm_resolve_framework_app)
    if(TARGET PowerComm::App)
        # Supplied by the parent build; check the semantic capability below too.
    elseif(POWERCOMMFRAMEWORK_SOURCE_DIR AND EXISTS "${POWERCOMMFRAMEWORK_SOURCE_DIR}/app/CMakeLists.txt")
        set(POWERCOMM_FRAMEWORK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_FRAMEWORK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_PROFILE QT6_LIBIEC61850 CACHE STRING "" FORCE)
        set(POWERCOMM_QT_MAJOR 6 CACHE STRING "" FORCE)
        set(POWERCOMM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_TIMESYNC OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_DATA ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_SCL_DATA ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_XLSX ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_IEC103 OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_IEC104 ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_FILETRANSFER OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_IEC61850 ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_IEC61850_CLIENT ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_IEC61850_SERVER ON CACHE BOOL "" FORCE)
        set(POWERCOMM_IEC61850_SERVER_BACKEND LIBIEC61850 CACHE STRING "" FORCE)
        set(POWERCOMM_BUILD_GOOSE OFF CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_MODBUS ON CACHE BOOL "" FORCE)
        set(POWERCOMM_BUILD_UDP ON CACHE BOOL "" FORCE)
        add_subdirectory("${POWERCOMMFRAMEWORK_SOURCE_DIR}/core"
            "${PROJECT_BINARY_DIR}/framework/core" EXCLUDE_FROM_ALL)
        add_subdirectory("${POWERCOMMFRAMEWORK_SOURCE_DIR}/app"
            "${PROJECT_BINARY_DIR}/framework/app" EXCLUDE_FROM_ALL)
        get_directory_property(framework_core_version
            DIRECTORY "${POWERCOMMFRAMEWORK_SOURCE_DIR}/core" DEFINITION PowerCommCore_VERSION)
        get_directory_property(framework_app_version
            DIRECTORY "${POWERCOMMFRAMEWORK_SOURCE_DIR}/app" DEFINITION PowerCommApp_VERSION)
        if(NOT framework_core_version OR framework_core_version VERSION_LESS "1.5"
            OR NOT framework_app_version OR framework_app_version VERSION_LESS "0.10")
            message(FATAL_ERROR "IEC104 counter input requires Framework Core >= 1.5 and App >= 0.10 (external input API v1)")
        endif()
    else()
        # The installed Framework packages use same-minor compatibility.
        # Prefer the direct-control SDK; keep pre-existing SBO SDK support.
        find_package(PowerCommApp 0.11 CONFIG QUIET COMPONENTS App)
        if(PowerCommApp_FOUND)
            set(_core_data_version 1.6)
        else()
            find_package(PowerCommApp 0.10 CONFIG REQUIRED COMPONENTS App)
            set(_core_data_version 1.5)
        endif()
        # RCD inspection uses the separate public Data component.
        find_package(PowerCommCore ${_core_data_version} CONFIG REQUIRED COMPONENTS Data)
    endif()
    # Runtime input retry is required even when partition publication is off:
    # Forward's diagnostics and the runtime must agree on the same public ABI.
    get_target_property(_input_imported PowerComm::App IMPORTED)
    if(_input_imported)
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_LIBRARIES PowerComm::App)
        unset(POWERCOMMSCADA_FRAMEWORK_INPUT_BACKLOG_API CACHE)
        check_cxx_source_compiles("#include <powercomm/app/runtime/projectruntime.h>\n#ifndef POWERCOMM_APP_INPUT_BACKLOG_V1\n#error Missing bounded input retry API\n#endif\nint main() { PowerComm::App::ProjectRuntime r; return int(r.inputDeliveryStatistics().pendingEvents); }" POWERCOMMSCADA_FRAMEWORK_INPUT_BACKLOG_API)
        unset(CMAKE_REQUIRED_LIBRARIES)
        if(NOT POWERCOMMSCADA_FRAMEWORK_INPUT_BACKLOG_API)
            message(FATAL_ERROR "PowerComm App requires POWERCOMM_APP_INPUT_BACKLOG_V1 (bounded input retry). Rebuild/install the matching Framework before building PowerCommSCADA.")
        endif()
    else()
        get_target_property(_input_source_dir PowerComm::App SOURCE_DIR)
        set(_input_header "${_input_source_dir}/include/powercomm/app/runtime/projectruntime.h")
        if(EXISTS "${_input_header}")
            file(STRINGS "${_input_header}" _input_capability REGEX "^#define POWERCOMM_APP_INPUT_BACKLOG_V1 1$")
            if(NOT _input_capability)
                message(FATAL_ERROR "PowerComm Framework checkout lacks POWERCOMM_APP_INPUT_BACKLOG_V1: update the external dependency before building PowerCommSCADA.")
            endif()
        endif()
    endif()
    # The semantic API was added without changing the Framework 0.10 package
    # version. Check the actual capability for installed packages, rather than
    # accepting an older 0.10 and failing later with an obscure linker error.
    if(NOT TARGET PowerComm::AppModel)
        message(FATAL_ERROR "PowerComm::AppModel is required for the semantic matcher API.")
    endif()
    get_target_property(_semantic_imported PowerComm::AppModel IMPORTED)
    if(_semantic_imported)
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_LIBRARIES PowerComm::AppModel)
        unset(POWERCOMMSCADA_FRAMEWORK_SEMANTIC_API CACHE)
        check_cxx_source_compiles("#include <powercomm/app/semantic/matcher.h>\nint main() { auto m = PowerComm::App::Semantic::defaultMatcher(); return m.parse({}).fields.size(); }" POWERCOMMSCADA_FRAMEWORK_SEMANTIC_API)
        unset(CMAKE_REQUIRED_LIBRARIES)
        if(NOT POWERCOMMSCADA_FRAMEWORK_SEMANTIC_API)
            message(FATAL_ERROR "PowerComm AppModel lacks the semantic matcher API. Install a Framework build that includes powercomm/app/semantic/matcher.h and its implementation, or set POWERCOMMFRAMEWORK_SOURCE_DIR to a matching checkout.")
        endif()
    else()
        get_target_property(_semantic_source_dir PowerComm::AppModel SOURCE_DIR)
        if(_semantic_source_dir AND EXISTS "${_semantic_source_dir}/src/model/projectmodel.cpp"
           AND NOT EXISTS "${_semantic_source_dir}/include/powercomm/app/semantic/matcher.h")
            message(FATAL_ERROR "PowerComm Framework checkout lacks the semantic matcher API: update the checkout before building PowerCommSCADA.")
        endif()
    endif()
endfunction()
