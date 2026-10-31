include_guard(GLOBAL)

# Only this dependency boundary knows the external Framework checkout. Products
# consume its public targets; the Framework sources remain independently owned.
set(POWERCOMMFRAMEWORK_SOURCE_DIR "${PROJECT_SOURCE_DIR}/../powercommframework"
    CACHE PATH "PowerCommFramework checkout; empty selects installed packages")

function(powercomm_resolve_framework_app)
    if(TARGET PowerComm::App)
        return()
    endif()
    if(POWERCOMMFRAMEWORK_SOURCE_DIR AND EXISTS "${POWERCOMMFRAMEWORK_SOURCE_DIR}/app/CMakeLists.txt")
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
        find_package(PowerCommApp 0.10 CONFIG REQUIRED COMPONENTS App)
        # RCD inspection uses the separate public Data component.
        find_package(PowerCommCore 1.5 CONFIG REQUIRED COMPONENTS Data)
    endif()
endfunction()
