# 组合根与进程生命周期（需求文档 §18：server/app）。
add_library(powercommscada_app STATIC
    include/powercommscada/app/BusinessRuntimeProfile.h
    src/composition/BusinessRuntimeProfile.cpp
    include/powercommscada/app/SystemInfoService.h
    include/powercommscada/app/SystemInfoHttpApi.h
    src/runtime/SystemInfoService.cpp
    src/runtime/SystemInfoProbe.cpp
    src/http/SystemInfoHttpApi.cpp
    include/powercommscada/app/AuditArchiveHttpApi.h
    src/http/AuditArchiveHttpApi.cpp
    include/powercommscada/app/AppConfig.h
    include/powercommscada/app/AuthenticationComposition.h
    include/powercommscada/app/EventInputComposition.h
    include/powercommscada/app/ForwardEventInputService.h
    include/powercommscada/app/DraftArtifactComposition.h
    include/powercommscada/app/ProjectHttpApi.h
    include/powercommscada/app/ScreenHttpApi.h
    include/powercommscada/app/SessionHttpSecurity.h
    include/powercommscada/app/AuthenticationHttpApi.h
    include/powercommscada/app/AuthenticationHttpMapping.h
    include/powercommscada/app/ForwardIngress.h
    include/powercommscada/app/HistoryInputRouting.h
    include/powercommscada/app/ForwardPublicationDispatch.h
    include/powercommscada/app/ForwardPublicationCoordinator.h
    include/powercommscada/app/ForwardPublicationResultRecorder.h
    include/powercommscada/app/PublicationComposition.h
    include/powercommscada/app/PublicationDispatchService.h
    include/powercommscada/app/PublicationBatchService.h
    include/powercommscada/app/PublicationBatchHttpApi.h
    src/runtime/PublicationBatchService.cpp src/http/PublicationBatchHttpApi.cpp
    include/powercommscada/app/RealtimePointHttpApi.h
    include/powercommscada/app/RealtimePointSetHttpApi.h
    include/powercommscada/app/RealtimePointSetWebSocketApi.h
    include/powercommscada/app/RuntimeCatalogHttpApi.h
    include/powercommscada/app/PointDiagnosticsHttpApi.h
    include/powercommscada/app/HistoryQueryHttpApi.h
    include/powercommscada/app/RealtimePointWebSocketApi.h
    include/powercommscada/app/PointCheckpointService.h
    include/powercommscada/app/Application.h
    include/powercommscada/app/HealthService.h
    include/powercommscada/app/SecretProvider.h
    include/powercommscada/app/TrustedRequestSource.h
    include/powercommscada/app/WebShellHttpApi.h
    src/composition/AppConfig.cpp
    src/composition/RecoveryReview.cpp
    src/composition/AuthenticationComposition.cpp
    src/runtime/EventHistoryConsumer.cpp
    src/composition/HistoryEventComposition.cpp
    src/composition/PartitionHistoryComposition.cpp
    src/composition/EventInputComposition.cpp
    src/runtime/ForwardEventInputService.cpp
    src/composition/DraftArtifactComposition.cpp
    src/http/ProjectHttpApi.cpp
    src/http/ScreenHttpApi.cpp
    src/http/ScreenWebSocketApi.cpp
    src/runtime/ControlFeedbackPipeline.cpp
    src/runtime/AutomaticScenePipeline.cpp
    src/http/ControlHttpApi.cpp
    src/runtime/ControlForwardBridge.cpp
    src/runtime/ProtocolControlDispatch.cpp
    include/powercommscada/app/ControlHttpApi.h
    include/powercommscada/app/ControlForwardBridge.h
    src/http/EquipmentHttpApi.cpp
    include/powercommscada/app/EquipmentHttpApi.h
    src/http/EngineeringHttpApi.cpp
    include/powercommscada/app/EngineeringHttpApi.h
    include/powercommscada/app/EngineeringMySqlOptions.h
    src/http/ForwardingHttpApi.cpp
    src/http/CalculationHttpApi.cpp
    include/powercommscada/app/CalculationHttpApi.h
    include/powercommscada/app/CalculationRuntime.h
    src/runtime/CalculationRuntime.cpp
    include/powercommscada/app/ForwardingHttpApi.h
    src/http/AlarmHttpApi.cpp
    src/runtime/ForwardConnectionJournal.cpp
    src/runtime/ProtocolEventAudit.cpp
    src/runtime/ForwardNetworkJournal.cpp
    src/runtime/AuditJournal.cpp
    src/runtime/AuditSpool.cpp
    src/runtime/HttpPerformanceMonitor.cpp
    src/runtime/AlarmPipeline.cpp
    src/runtime/AuxiliaryPatrol.cpp
    src/composition/AlarmEventComposition.cpp
    include/powercommscada/app/AlarmEventComposition.h
    src/http/SessionHttpSecurity.cpp
    include/powercommscada/app/IdentityAdministrationHttpApi.h
    src/http/IdentityAdministrationHttpApi.cpp
    src/http/AuthenticationHttpApi.cpp
    src/http/AuthenticationHttpMapping.cpp
    src/runtime/ForwardIngress.cpp
    src/runtime/ForwardPublicationDispatch.cpp
    src/runtime/ForwardPublicationCoordinator.cpp
    src/runtime/ForwardPublicationResultRecorder.cpp
    src/composition/PublicationComposition.cpp
    src/runtime/PublicationDispatchService.cpp
    src/runtime/PublicationReconciliation.cpp
    include/powercommscada/app/PublicationReconciliation.h
    src/http/RealtimePointHttpApi.cpp
    src/http/RealtimePointSetHttpApi.cpp
    src/http/RealtimePointSetWebSocketApi.cpp
    src/http/RuntimeCatalogHttpApi.cpp
    src/http/PointDiagnosticsHttpApi.cpp
    src/http/HistoryQueryHttpApi.cpp
    src/composition/HistoryReadComposition.cpp
    src/runtime/AutomaticHistoryCleanup.cpp
    src/composition/RecoveryObservationComposition.cpp
    src/http/RealtimePointWebSocketApi.cpp
    src/runtime/PointCheckpointService.cpp
    src/runtime/ScopeRuntime.cpp
    src/runtime/ForwardNodeTrustRuntime.cpp
    include/powercommscada/app/ForwardNodeTrustRuntime.h
    src/http/EquipmentScopeHttpApi.cpp
    include/powercommscada/app/ScopeRuntime.h
    include/powercommscada/app/EquipmentScopeHttpApi.h
    src/composition/Application.cpp
    src/composition/AlarmRouteComposition.cpp
    src/composition/HistoryRouteComposition.cpp
    src/composition/RealtimeRouteComposition.cpp
    src/runtime/HealthService.cpp
    src/composition/SecretProvider.cpp
    src/http/TrustedRequestSource.cpp
    src/http/WebShellHttpApi.cpp
)

target_include_directories(powercommscada_app PUBLIC include PRIVATE src)

# Isolate the two-frame experiment to a test build. The wire format, sender
# window and group validation limits are identical in both binaries.
if(POWERCOMMSCADA_BUILD_TESTS AND POWERCOMMSCADA_TEST_TWO_FRAME_DISPATCH)
    set_property(SOURCE src/runtime/ForwardIngress.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS POWERCOMMSCADA_TEST_TWO_FRAME_DISPATCH)
endif()

# Forward-only configuration work owns its SQLite connection and blocking local
# runtime client on one dedicated worker thread.
add_library(powercommscada_local_forward_worker STATIC
    include/powercommscada/app/LocalForwardWorker.h src/composition/LocalForwardWorker.cpp
    include/powercommscada/app/LocalForwardControlConfig.h src/composition/LocalForwardControlConfig.cpp)
target_include_directories(powercommscada_local_forward_worker PUBLIC include)
target_link_libraries(powercommscada_local_forward_worker PUBLIC powercommscada_forward_local_model PRIVATE powercommscada_control_route_store powercommscada_local_control_repository Qt6::Core)
target_sources(powercommscada_app PRIVATE
    include/powercommscada/app/InstanceMain.h src/composition/InstanceMain.cpp
    include/powercommscada/app/InstanceConfigurationStore.h src/runtime/InstanceConfigurationStore.cpp
    include/powercommscada/app/LocalForwardHttpApi.h src/http/LocalForwardHttpApi.cpp
    include/powercommscada/app/LocalForwardControlHttpApi.h src/http/LocalForwardControlHttpApi.cpp
    include/powercommscada/app/LocalForwardRealtimeApi.h src/http/LocalForwardRealtimeApi.cpp
    include/powercommscada/app/LocalForwardMain.h src/composition/LocalForwardMain.cpp
    src/mcp/LocalForwardMcp.h src/mcp/LocalForwardMcp.cpp
    src/mcp/LocalForwardMcpPlan.h src/mcp/LocalForwardMcpPlan.cpp)
target_link_libraries(powercommscada_app PRIVATE powercommscada_local_forward_worker powercommscada_local_forward_identity Qt6::Sql Qt6::Concurrent)

# 组合根是唯一装配具体传输实现的地方（REQ-CPP-05）。
target_link_libraries(powercommscada_app
    PUBLIC
        Qt6::Core
        powercommscada_transport
        powercommscada_identity
        powercomm_forwardwire
        powercommscada_integration_cad
        powercommscada_event
    PRIVATE
        powercommscada_auxiliary_engineering
        powercommscada_transport_beast
        powercommscada_transport_qttlsframe
        Qt6::Network
        powercommscada_persistence
        powercommscada_persistence_mysql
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

add_executable(powercommscada-server src/main.cpp)
target_link_libraries(powercommscada-server PRIVATE powercommscada_app)
include(GNUInstallDirs)
install(TARGETS powercommscada-server
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Scada)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(PROGRAMS "${PROJECT_SOURCE_DIR}/tools/ops/powercommscada-mcp"
        DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Scada)
    install(FILES "${PROJECT_SOURCE_DIR}/contracts/forward/mcp/v1/tools.json"
        "${PROJECT_SOURCE_DIR}/packaging/product/codex.example.toml"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/mcp" COMPONENT Scada)
endif()
install(FILES "${PROJECT_SOURCE_DIR}/config/server.example.json"
    "${PROJECT_SOURCE_DIR}/config/server.identity.example.json"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/config" COMPONENT Scada)
install(FILES "${PROJECT_SOURCE_DIR}/config/examples/drainage/simulated-well-level.json"
    "${PROJECT_SOURCE_DIR}/config/examples/drainage/simulated-water-signals.json"
    "${PROJECT_SOURCE_DIR}/config/examples/drainage/README.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/config/examples/drainage" COMPONENT Scada)
install(FILES "${PROJECT_SOURCE_DIR}/tools/ops/well-level-alarms.cjs"
    "${PROJECT_SOURCE_DIR}/tools/ops/well-water-signals.cjs"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/tools/ops" COMPONENT Scada)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES
        "${PROJECT_SOURCE_DIR}/tools/ops/audit_archive.py"
        "${PROJECT_SOURCE_DIR}/tools/ops/audit_spool.py"
        "${PROJECT_SOURCE_DIR}/tools/ops/audit_maintenance.py"
        "${PROJECT_SOURCE_DIR}/tools/ops/powercomm-audit-maintenance.service.example"
        "${PROJECT_SOURCE_DIR}/tools/ops/powercomm-audit-maintenance.timer.example"
        "${PROJECT_SOURCE_DIR}/tools/ops/AUDIT_RETENTION.md"
        "${PROJECT_SOURCE_DIR}/contracts/audit/v1/audit-event.schema.json"
        "${PROJECT_SOURCE_DIR}/config/audit-retention.example.json"
        "${PROJECT_SOURCE_DIR}/config/audit-maintenance.example.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercomm/ops" COMPONENT Scada)
    install(FILES "${PROJECT_SOURCE_DIR}/contracts/audit/v1/maintenance.schema.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercomm/ops" RENAME audit-maintenance.schema.json COMPONENT Scada)
    install(FILES "${PROJECT_SOURCE_DIR}/contracts/audit/v1/archive-query-response.schema.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercomm/ops" RENAME audit-archive-query-response.schema.json COMPONENT Scada)
    install(FILES "${PROJECT_SOURCE_DIR}/contracts/audit/v1/archive-set.schema.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercomm/ops" RENAME audit-archive-set.schema.json COMPONENT Scada)
    install(FILES "${PROJECT_SOURCE_DIR}/contracts/audit/v1/archive-set-query-response.schema.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/powercomm/ops" RENAME audit-archive-set-query-response.schema.json COMPONENT Scada)
endif()

target_compile_definitions(powercommscada-server PRIVATE
    POWERCOMMSCADA_VERSION="${PROJECT_VERSION}"
)

# The generated QRC enumerates hashed chunks after the complete Web build.
# No configure-time glob of not-yet-created output files is required.
target_sources(powercommscada_app PRIVATE "${POWERCOMM_WEB_RCC}")
add_dependencies(powercommscada_app powercomm_web_rcc)

target_sources(powercommscada_app PRIVATE src/http/CalculatedPointWebSocketApi.cpp include/powercommscada/app/CalculatedPointWebSocketApi.h)

target_sources(powercommscada_app PRIVATE src/runtime/CalculationHistoryWriter.cpp include/powercommscada/app/CalculationHistoryWriter.h)

target_sources(powercommscada_app PRIVATE src/runtime/DerivedOutputCoordinator.cpp include/powercommscada/app/DerivedOutputCoordinator.h)

target_sources(powercommscada_app PRIVATE src/http/ObservationRecoveryHttpApi.cpp include/powercommscada/app/ObservationRecoveryHttpApi.h)

target_sources(powercommscada_app PRIVATE src/runtime/CalculatedAlarmPipeline.cpp include/powercommscada/app/CalculatedAlarmPipeline.h)

target_sources(powercommscada_app PRIVATE src/runtime/DeploymentBusinessStore.cpp include/powercommscada/app/DeploymentBusinessStore.h)

target_sources(powercommscada_app PRIVATE src/runtime/RcdInspectionWorker.cpp include/powercommscada/app/RcdInspectionWorker.h)

target_sources(powercommscada_app PRIVATE src/composition/CalculationComposition.cpp)


target_sources(powercommscada_app PRIVATE src/http/ReportHttpApi.cpp)
target_link_libraries(powercommscada_app PUBLIC powercommscada_report)

# Isolated downlink composition. Does not arm the shipping forward-local entry.
add_library(powercommscada_local_forward_downlink STATIC
    include/powercommscada/app/LocalForwardDownlink.h src/runtime/LocalForwardDownlink.cpp)
target_include_directories(powercommscada_local_forward_downlink PUBLIC include)
target_link_libraries(powercommscada_local_forward_downlink PUBLIC
    powercommscada_control powercommforwarder_scada)

target_sources(powercommscada-server PRIVATE src/composition/LocalForwardControlRuntime.cpp)
target_link_libraries(powercommscada-server PRIVATE
    powercommscada_local_forward_downlink powercommscada_forward_control_gateway
    powercommscada_control_route_store powercommscada_local_control_repository powercommforwarder_transport)

if(TARGET powercommscada_forward_iec104_control)
    target_link_libraries(powercommscada-server PRIVATE powercommscada_forward_iec104_control)
    target_compile_definitions(powercommscada-server PRIVATE POWERCOMMSCADA_NATIVE_104_BRIDGE=1)
endif()
