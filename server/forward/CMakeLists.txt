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
target_link_libraries(powercommforwarder_scada_protocol PUBLIC Qt6::Core powercomm_controlwire powercomm_forwardwire)

powercomm_forward_library(powercommforwarder_storage
    infrastructure/repositories/protocolcontrolrepository.cpp
    infrastructure/repositories/protocolcontrolrepository.h
    infrastructure/repositories/controlsimulationrepository.cpp
    infrastructure/repositories/controlsimulationrepository.h
    infrastructure/configauthority.cpp
    infrastructure/configauthority.h
    infrastructure/durableprotocolqueue.cpp
    infrastructure/durableprotocolqueue.h
    infrastructure/durableeventqueue.cpp
    infrastructure/durableeventqueue.h
    infrastructure/durableobservationqueue.cpp
    infrastructure/durableobservationqueue.h
    infrastructure/observationwalcheckpoint_p.h
    infrastructure/durableforwardqueue.cpp
    infrastructure/durableforwardqueue.h
    infrastructure/storagepolicy.cpp
    infrastructure/storagepolicy.h
)
target_link_libraries(powercommforwarder_storage PUBLIC
    powercommforwarder_scada_protocol Qt6::Core Qt6::Sql
)

# Separate command journal for local control; no MySQL or protocol listener dependency.
powercomm_forward_library(powercommscada_local_control_repository
    infrastructure/repositories/localcontrolrepository.cpp
    infrastructure/repositories/localcontrolrepository.h)
target_link_libraries(powercommscada_local_control_repository PUBLIC powercommscada_control PRIVATE Qt6::Sql)
powercomm_forward_library(powercommscada_control_route_store
    infrastructure/repositories/forwardcontrolroutestore.cpp
    infrastructure/repositories/forwardcontrolroutestore.h)
target_link_libraries(powercommscada_control_route_store
    PUBLIC powercommscada_forward_control_admission PRIVATE Qt6::Sql)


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

# The lightweight local configuration store is independent of the legacy
# managed-node repositories and never opens their event or audit databases.
powercomm_forward_library(powercommforwarder_local_config
    infrastructure/repositories/LocalForwardConfigStore.cpp
    infrastructure/repositories/LocalForwardConfigStore.h
    application/LocalForwardConfigActivation.cpp
    application/LocalForwardConfigActivation.h
    application/LocalForwardConfigBackup.cpp
    application/LocalForwardConfigBackup.h
)
target_link_libraries(powercommforwarder_local_config PUBLIC Qt6::Core PRIVATE Qt6::Sql ZLIB::ZLIB)

# Model/resource preparation is shared by standalone and managed assembly.
powercomm_forward_library(powercommforwarder_configuration
    application/iec104configuration.cpp
    application/iec104configuration.h
    application/iec61850resources.h
    application/pointtableimport.h
    application/xlsxpointtable.h
    application/pointimportjobs.cpp
    application/pointimportjobs.h
)
target_link_libraries(powercommforwarder_configuration PUBLIC Qt6::Core PowerComm::App powercomm_pointtable powercomm_forwardmodel)
target_link_libraries(powercommforwarder_configuration PRIVATE ZLIB::ZLIB)

powercomm_forward_library(powercommforwarder_runtime
    runtime/ev8000pointendpoint.cpp
    runtime/ev8000pointendpoint.h
    runtime/ev8000udpcodec.cpp
    runtime/ev8000udpcodec.h
    runtime/ev8000udpsender.cpp
    runtime/ev8000udpsender.h
    runtime/systemdwatchdog.cpp
    runtime/systemdwatchdog.h
    runtime/forwardreplay.cpp
    runtime/forwardreplay.h
    runtime/forwardruntimehost.cpp
    runtime/forwardruntimehost.h
)
target_link_libraries(powercommforwarder_runtime PUBLIC
    powercommforwarder_storage powercommforwarder_configuration
    Qt6::Core Qt6::Network PowerComm::App PowerComm::Udp powercomm_forwardmodel
)

powercomm_forward_library(powercommforwarder_scada
    integration/scada/partitionedpointsender.cpp
    integration/scada/partitionedpointsender.h
    integration/scada/partitionedpointjournal.cpp
    integration/scada/runtimebundlestore.cpp
    integration/scada/runtimebundlestore.h
    integration/scada/partitionedpointjournal.h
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
    integration/scada/protocoleventcollector.cpp
    integration/scada/protocoleventcollector.h
    integration/scada/managedprotocolsender.cpp
    integration/scada/managedchannelstates.cpp
    integration/scada/managedscadatlsclient.cpp
    integration/scada/managedscadatlsclient.h
    integration/scada/managedobservationsender.cpp
    integration/scada/managedobservationsender.h
    integration/scada/observationreplaypacer.h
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
    api/localruntimeservice.cpp
    api/localruntimeservice.h
    api/localpointjournal.cpp
    api/localpointjournal.h
    api/localsoejournal.cpp
    api/localsoejournal.h
)
target_link_libraries(powercommforwarder_transport PUBLIC
    powercommforwarder_application powercomm_local_transport powercomm_network Qt6::Core Qt6::Network Qt6::Sql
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


include(GNUInstallDirs)
install(TARGETS powercommforwarder
    BUNDLE DESTINATION . COMPONENT Forward
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Forward
)
include("${PROJECT_SOURCE_DIR}/packaging/product/forward/PowerCommPackaging.cmake")
powercomm_install_delivery_assets(
    TARGET powercommforwarder)
