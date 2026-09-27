# 组合根与进程生命周期（需求文档 §18：server/app）。
add_library(powercommscada_app STATIC
    include/powercommscada/app/AppConfig.h
    include/powercommscada/app/AuthenticationComposition.h
    include/powercommscada/app/EventInputComposition.h
    include/powercommscada/app/ForwardEventInputService.h
    include/powercommscada/app/DraftArtifactComposition.h
    include/powercommscada/app/ProjectHttpApi.h
    include/powercommscada/app/SessionHttpSecurity.h
    include/powercommscada/app/AuthenticationHttpApi.h
    include/powercommscada/app/AuthenticationHttpMapping.h
    include/powercommscada/app/ForwardIngress.h
    include/powercommscada/app/ForwardPublicationDispatch.h
    include/powercommscada/app/ForwardPublicationCoordinator.h
    include/powercommscada/app/ForwardPublicationResultRecorder.h
    include/powercommscada/app/PublicationComposition.h
    include/powercommscada/app/PublicationDispatchService.h
    include/powercommscada/app/RealtimePointHttpApi.h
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
    src/AuthenticationComposition.cpp
    src/EventHistoryConsumer.cpp
    src/HistoryEventComposition.cpp
    src/EventInputComposition.cpp
    src/ForwardEventInputService.cpp
    src/DraftArtifactComposition.cpp
    src/ProjectHttpApi.cpp
    src/SessionHttpSecurity.cpp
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
    src/HistoryQueryHttpApi.cpp
    src/RealtimePointWebSocketApi.cpp
    src/PointCheckpointService.cpp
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
        powercommscada_event
    PRIVATE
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

target_compile_definitions(powercommscada-server PRIVATE
    POWERCOMMSCADA_VERSION="${PROJECT_VERSION}"
)

set(_powercommscada_web_shell_index
    "${PROJECT_SOURCE_DIR}/web/shell/index.html")
set(_powercommscada_web_shell_styles
    "${PROJECT_SOURCE_DIR}/web/shell/login.css")
set(_powercommscada_web_communication_inputs
    "${PROJECT_SOURCE_DIR}/web/shared/communication-inputs/browser.js")
set(_powercommscada_web_shell_script
    "${PROJECT_SOURCE_DIR}/web/shell/login.js")
set_source_files_properties("${_powercommscada_web_shell_index}" PROPERTIES
    QT_RESOURCE_ALIAS "index.html")
set_source_files_properties("${_powercommscada_web_shell_styles}" PROPERTIES
    QT_RESOURCE_ALIAS "login.css")
set_source_files_properties("${_powercommscada_web_shell_script}" PROPERTIES
    QT_RESOURCE_ALIAS "login.js")
set_source_files_properties("${_powercommscada_web_communication_inputs}" PROPERTIES
    QT_RESOURCE_ALIAS "communication-inputs-v1.js")
qt_add_resources(powercommscada_app
    "powercommscada_web_shell"
    PREFIX "/powercommscada/web/shell"
    FILES
        "${_powercommscada_web_shell_index}"
        "${_powercommscada_web_shell_styles}"
        "${_powercommscada_web_shell_script}"
        "${_powercommscada_web_communication_inputs}"
)
