# Forward is an independently assembled service. These targets deliberately do
# not link SCADA business modules; protocol/runtime reuse remains in Framework.
set(POWERCOMM_FORWARD_VERSION "${PowerCommSCADA_VERSION}")

function(powercomm_forward_library target)
    add_library(${target} STATIC ${ARGN})
    set_target_properties(${target} PROPERTIES AUTOMOC ON)
    target_include_directories(${target} PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/infrastructure
        ${CMAKE_CURRENT_SOURCE_DIR}/runtime
        ${CMAKE_CURRENT_SOURCE_DIR}/integration/scada
    )
    target_compile_definitions(${target} PUBLIC
        POWERCOMMFORWARDER_VERSION="${POWERCOMM_FORWARD_VERSION}"
    )
endfunction()

# Configuration authority reads the managed snapshot format, so its codecs sit
# below both local storage and the SCADA transport rather than creating a cycle.
powercomm_forward_library(powercommforwarder_scada_protocol
    integration/scada/protocolauthorizationexchange.h
    integration/scada/controlsimulationguard.cpp
    integration/scada/controlsimulationguard.h
    integration/scada/forwardhandshake.cpp
    integration/scada/forwardhandshake.h
    integration/scada/configpublication.cpp
    integration/scada/configpublication.h
    integration/scada/managedconfigsnapshot.cpp
    integration/scada/managedconfigsnapshot.h
)
target_link_libraries(powercommforwarder_scada_protocol PUBLIC Qt6::Core powercomm_controlwire)

powercomm_forward_library(powercommforwarder_storage
    infrastructure/repositories/protocolcontrolrepository.cpp
    infrastructure/repositories/protocolcontrolrepository.h
    infrastructure/repositories/controlsimulationrepository.cpp
    infrastructure/repositories/controlsimulationrepository.h
    infrastructure/configauthority.cpp
    infrastructure/configauthority.h
    infrastructure/durableeventqueue.cpp
    infrastructure/durableeventqueue.h
    infrastructure/durableforwardqueue.cpp
    infrastructure/durableforwardqueue.h
    infrastructure/storagepolicy.cpp
    infrastructure/storagepolicy.h
)
target_link_libraries(powercommforwarder_storage PUBLIC
    powercommforwarder_scada_protocol Qt6::Core Qt6::Sql
)

# The local configuration repository owns SQLite connections and complete
# configuration/audit transactions, independently of SCADA persistence modules.
powercomm_forward_library(powercommforwarder_configuration_repository
    infrastructure/repositories/LocalConfigurationRepository.cpp
    infrastructure/repositories/LocalConfigurationRepository.h
    infrastructure/repositories/private/SqliteStoragePolicy.cpp
    infrastructure/repositories/private/SqliteStoragePolicy.h
)
target_link_libraries(powercommforwarder_configuration_repository
    PUBLIC powercommforwarder_storage Qt6::Core
    PRIVATE Qt6::Sql
)

# Model/resource preparation is shared by standalone and managed assembly.
powercomm_forward_library(powercommforwarder_configuration
    application/iec104configuration.cpp
    application/iec104configuration.h
    application/iec61850resources.cpp
    application/iec61850resources.h
    application/pointtableimport.h
    application/xlsxpointtable.h
    application/pointimportjobs.cpp
    application/pointimportjobs.h
)
target_link_libraries(powercommforwarder_configuration PUBLIC Qt6::Core PowerComm::App powercomm_pointtable)
target_link_libraries(powercommforwarder_configuration PRIVATE ZLIB::ZLIB)

powercomm_forward_library(powercommforwarder_runtime
    runtime/systemdwatchdog.cpp
    runtime/systemdwatchdog.h
    runtime/forwardreplay.cpp
    runtime/forwardreplay.h
    runtime/forwardruntimehost.cpp
    runtime/forwardruntimehost.h
)
target_link_libraries(powercommforwarder_runtime PUBLIC
    powercommforwarder_storage powercommforwarder_configuration
    Qt6::Core Qt6::Network PowerComm::App
)

powercomm_forward_library(powercommforwarder_scada
    integration/scada/protocolcontrolexecutor.cpp
    integration/scada/protocolcontrolexecutor.h
    integration/scada/managedeventsender.cpp
    integration/scada/managedeventsender.h
    integration/scada/soeeventcollector.cpp
    integration/scada/soeeventcollector.h
    integration/scada/pointobservationprojector.cpp
    integration/scada/pointobservationprojector.h
    integration/scada/soeeventbatchencoder.cpp
    integration/scada/soeeventbatchencoder.h
    integration/scada/pointsnapshotencoder.cpp
    integration/scada/pointsnapshotencoder.h
    integration/scada/pointstreamjournal.cpp
    integration/scada/pointstreamjournal.h
    integration/scada/managedpointsource.cpp
    integration/scada/managedpointsource.h
    integration/scada/managedconfigservice.cpp
    integration/scada/managedconfigservice.h
    integration/scada/managedprotocolcontrol.cpp
    integration/scada/managedscadatlsclient.cpp
    integration/scada/managedscadatlsclient.h
)
target_link_libraries(powercommforwarder_scada PUBLIC
    powercommforwarder_scada_protocol powercommforwarder_runtime
    powercommforwarder_storage Qt6::Core Qt6::Network PowerComm::App
)

powercomm_forward_library(powercommforwarder_application
    application/managementservice.cpp
    application/managementservice.h
    application/runtimemetrics.cpp
    application/runtimemetrics.h
    application/storageautomaintenance.cpp
    application/storageautomaintenance.h
)
target_link_libraries(powercommforwarder_application PUBLIC
    powercommforwarder_configuration powercommforwarder_runtime
    powercommforwarder_scada powercommforwarder_storage
    powercommforwarder_configuration_repository Qt6::Core
)

powercomm_forward_library(powercommforwarder_transport
    api/managementserver.cpp
    api/managementserver.h
)
target_link_libraries(powercommforwarder_transport PUBLIC
    powercommforwarder_application Qt6::Core Qt6::Network Qt6::WebSockets
)

# Preserve the consumer target while the implementation is modularized.
add_library(powercommforwarder_core INTERFACE)
target_link_libraries(powercommforwarder_core INTERFACE
    powercommforwarder_transport powercommforwarder_scada
)

qt_add_executable(powercommforwarder app/main.cpp)
target_link_libraries(powercommforwarder PRIVATE powercommforwarder_core)
set_target_properties(powercommforwarder PROPERTIES
    AUTOMOC ON
    OUTPUT_NAME "powercomm-forwarderd"
)

# The service serves its own production Web bundle. Make a clean product build
# produce it before process tests and installation can consume the daemon.
find_program(POWERCOMM_FORWARD_NPM_EXECUTABLE npm REQUIRED)
set(_powercomm_forward_web_root "${PROJECT_SOURCE_DIR}/web/forward")
set(_powercomm_forward_web_index "${_powercomm_forward_web_root}/dist/client/index.html")
file(GLOB_RECURSE _powercomm_forward_web_sources CONFIGURE_DEPENDS
    "${_powercomm_forward_web_root}/src/*"
    "${_powercomm_forward_web_root}/public/*"
    "${_powercomm_forward_web_root}/scripts/*"
    "${_powercomm_forward_web_root}/worker/*"
    "${_powercomm_forward_web_root}/.openai/*"
    "${PROJECT_SOURCE_DIR}/web/shared/channel-ui/*"
    "${PROJECT_SOURCE_DIR}/web/shared/point-ui/*"
    "${PROJECT_SOURCE_DIR}/web/shared/binding-ui/*"
    "${PROJECT_SOURCE_DIR}/web/shared/communication-inputs/*"
)
file(GLOB _powercomm_forward_shared_manifests CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/web/shared/*/package.json")
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    COMMAND "${POWERCOMM_FORWARD_NPM_EXECUTABLE}" ci --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    WORKING_DIRECTORY "${_powercomm_forward_web_root}"
    DEPENDS "${_powercomm_forward_web_root}/package.json"
            "${_powercomm_forward_web_root}/package-lock.json"
            ${_powercomm_forward_shared_manifests}
    COMMENT "Install locked Forward Web build dependencies"
    VERBATIM
)
add_custom_command(
    OUTPUT "${_powercomm_forward_web_index}"
           "${CMAKE_CURRENT_BINARY_DIR}/web-build.stamp"
    COMMAND "${POWERCOMM_FORWARD_NPM_EXECUTABLE}" --prefix "${_powercomm_forward_web_root}" run build
    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/web-build.stamp"
    DEPENDS ${_powercomm_forward_web_sources}
            "${_powercomm_forward_web_root}/index.html"
            "${_powercomm_forward_web_root}/vite.config.mjs"
            "${_powercomm_forward_web_root}/package.json"
            "${_powercomm_forward_web_root}/package-lock.json"
            "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    COMMENT "Build Forward management Web resources"
    VERBATIM
)
add_custom_target(powercommforwarder_web
    DEPENDS "${_powercomm_forward_web_index}"
            "${CMAKE_CURRENT_BINARY_DIR}/web-build.stamp")
add_dependencies(powercommforwarder powercommforwarder_web)

include(GNUInstallDirs)
install(TARGETS powercommforwarder
    BUNDLE DESTINATION . COMPONENT Forward
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Forward
)
install(DIRECTORY "${_powercomm_forward_web_root}/dist/client/"
    DESTINATION web COMPONENT Forward
)
include("${PROJECT_SOURCE_DIR}/packaging/forward/PowerCommPackaging.cmake")
powercomm_install_delivery_assets(
    TARGET powercommforwarder WEB_DIR "${_powercomm_forward_web_root}/dist/client")
