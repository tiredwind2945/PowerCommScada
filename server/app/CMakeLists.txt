# 组合根与进程生命周期（需求文档 §18：server/app）。
add_library(powercommscada_app STATIC
    include/powercommscada/app/AppConfig.h
    include/powercommscada/app/DeploymentBusinessGrant.h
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
    src/PublicationBatchService.cpp src/PublicationBatchHttpApi.cpp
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
    include/powercommscada/app/ModuleRegistry.h
    include/powercommscada/app/SecretProvider.h
    include/powercommscada/app/TrustedRequestSource.h
    include/powercommscada/app/WebShellHttpApi.h
    src/AppConfig.cpp
    src/DeploymentBusinessGrant.cpp
    src/AuthenticationComposition.cpp
    src/EventHistoryConsumer.cpp
    src/HistoryEventComposition.cpp
    src/EventInputComposition.cpp
    src/ForwardEventInputService.cpp
    src/DraftArtifactComposition.cpp
    src/ProjectHttpApi.cpp
    src/ScreenHttpApi.cpp
    src/ControlFeedbackPipeline.cpp
    src/AutomaticScenePipeline.cpp
    src/ControlHttpApi.cpp
    src/ControlForwardBridge.cpp
    src/ProtocolControlDispatch.cpp
    include/powercommscada/app/ControlHttpApi.h
    include/powercommscada/app/ControlForwardBridge.h
    src/EquipmentHttpApi.cpp
    include/powercommscada/app/EquipmentHttpApi.h
    src/EngineeringHttpApi.cpp
    include/powercommscada/app/EngineeringHttpApi.h
    src/ForwardingHttpApi.cpp
    src/CalculationHttpApi.cpp
    include/powercommscada/app/CalculationHttpApi.h
    include/powercommscada/app/CalculationRuntime.h
    src/CalculationRuntime.cpp
    include/powercommscada/app/ForwardingHttpApi.h
    src/AlarmHttpApi.cpp
    src/ForwardConnectionJournal.cpp
    src/AlarmPipeline.cpp
    src/AlarmEventComposition.cpp
    include/powercommscada/app/AlarmEventComposition.h
    src/SessionHttpSecurity.cpp
    include/powercommscada/app/IdentityAdministrationHttpApi.h
    src/IdentityAdministrationHttpApi.cpp
    src/AuthenticationHttpApi.cpp
    src/AuthenticationHttpMapping.cpp
    src/ForwardIngress.cpp
    src/ForwardPublicationDispatch.cpp
    src/ForwardPublicationCoordinator.cpp
    src/ForwardPublicationResultRecorder.cpp
    src/PublicationComposition.cpp
    src/PublicationDispatchService.cpp
    src/PublicationReconciliation.cpp
    include/powercommscada/app/PublicationReconciliation.h
    src/RealtimePointHttpApi.cpp
    src/RealtimePointSetHttpApi.cpp
    src/RealtimePointSetWebSocketApi.cpp
    src/RuntimeCatalogHttpApi.cpp
    src/PointDiagnosticsHttpApi.cpp
    src/HistoryQueryHttpApi.cpp
    src/HistoryReadComposition.cpp
    src/RecoveryObservationComposition.cpp
    src/RealtimePointWebSocketApi.cpp
    src/PointCheckpointService.cpp
    src/ScopeRuntime.cpp
    src/EquipmentScopeHttpApi.cpp
    include/powercommscada/app/ScopeRuntime.h
    include/powercommscada/app/EquipmentScopeHttpApi.h
    src/Application.cpp
    src/HealthService.cpp
    src/ModuleRegistry.cpp
    src/SecretProvider.cpp
    src/TrustedRequestSource.cpp
    src/WebShellHttpApi.cpp
)

target_include_directories(powercommscada_app PUBLIC include)

# 组合根是唯一装配具体传输实现的地方（REQ-CPP-05）。
target_link_libraries(powercommscada_app
    PUBLIC
        Qt6::Core
        powercommscada_module_api
        powercommscada_transport
        powercommscada_identity
        powercomm_forwardwire
        powercommscada_integration_cad
        powercommscada_event
    PRIVATE
        powercommscada_auxiliary_engineering
        powercommscada_transport_qthttp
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
install(FILES "${PROJECT_SOURCE_DIR}/config/server.example.json"
    "${PROJECT_SOURCE_DIR}/config/server.identity.example.json"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/config" COMPONENT Scada)

target_compile_definitions(powercommscada-server PRIVATE
    POWERCOMMSCADA_VERSION="${PROJECT_VERSION}"
)

# The generated QRC enumerates hashed chunks after the complete Web build.
# No configure-time glob of not-yet-created output files is required.
target_sources(powercommscada_app PRIVATE "${POWERCOMM_WEB_RCC}")
add_dependencies(powercommscada_app powercomm_web_rcc)

target_sources(powercommscada_app PRIVATE src/CalculatedPointWebSocketApi.cpp include/powercommscada/app/CalculatedPointWebSocketApi.h)

target_sources(powercommscada_app PRIVATE src/CalculationHistoryWriter.cpp include/powercommscada/app/CalculationHistoryWriter.h)

target_sources(powercommscada_app PRIVATE src/DerivedOutputCoordinator.cpp include/powercommscada/app/DerivedOutputCoordinator.h)

target_sources(powercommscada_app PRIVATE src/ObservationRecoveryHttpApi.cpp include/powercommscada/app/ObservationRecoveryHttpApi.h)

target_sources(powercommscada_app PRIVATE src/CalculatedAlarmPipeline.cpp include/powercommscada/app/CalculatedAlarmPipeline.h)

target_sources(powercommscada_app PRIVATE src/DeploymentBusinessStore.cpp include/powercommscada/app/DeploymentBusinessStore.h)

target_sources(powercommscada_app PRIVATE src/RcdInspectionWorker.cpp include/powercommscada/app/RcdInspectionWorker.h)
