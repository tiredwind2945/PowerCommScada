# 组合根与进程生命周期（需求文档 §18：server/app）。
add_library(powercommscada_app STATIC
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
    include/powercommscada/app/ForwardPublicationDispatch.h
    include/powercommscada/app/ForwardPublicationCoordinator.h
    include/powercommscada/app/ForwardPublicationResultRecorder.h
    include/powercommscada/app/PublicationComposition.h
    include/powercommscada/app/PublicationDispatchService.h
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
    include/powercommscada/app/ForwardingHttpApi.h
    src/AlarmHttpApi.cpp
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
        powercommscada_integration_cad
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
include(GNUInstallDirs)
install(TARGETS powercommscada-server
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Scada)
install(FILES "${PROJECT_SOURCE_DIR}/config/server.example.json"
    "${PROJECT_SOURCE_DIR}/config/server.identity.example.json"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/powercommscada/config" COMPONENT Scada)

target_compile_definitions(powercommscada-server PRIVATE
    POWERCOMMSCADA_VERSION="${PROJECT_VERSION}"
)

find_program(POWERCOMMSCADA_NPM_EXECUTABLE npm REQUIRED)
set(_powercommscada_web_root "${PROJECT_SOURCE_DIR}/web")
set(_powercommscada_channel_bundle "${CMAKE_CURRENT_BINARY_DIR}/web/channel-ui.js")
set(_powercommscada_channel_styles "${CMAKE_CURRENT_BINARY_DIR}/web/channel-ui.css")
set(_powercommscada_cad_worker "${CMAKE_CURRENT_BINARY_DIR}/web/assets/cad-layout-worker.js")
file(GLOB_RECURSE _powercommscada_channel_sources CONFIGURE_DEPENDS
    "${_powercommscada_web_root}/src/channels/*"
    "${_powercommscada_web_root}/src/points/*"
    "${_powercommscada_web_root}/src/bindings/*"
    "${_powercommscada_web_root}/src/common/*"
    "${_powercommscada_web_root}/src/engineering/*"
    "${_powercommscada_web_root}/features/screens/*"
    "${_powercommscada_web_root}/features/control/*"
    "${_powercommscada_web_root}/features/alarms/*"
    "${_powercommscada_web_root}/features/diagnostics/*"
    "${_powercommscada_web_root}/features/data/*"
    "${_powercommscada_web_root}/features/equipment/*"
    "${_powercommscada_web_root}/features/auxiliary/*"
    "${_powercommscada_web_root}/prototypes/aux-control-review/assets/*"
    "${_powercommscada_web_root}/prototypes/aux-control-review/*.css"
    "${_powercommscada_web_root}/prototypes/aux-control-review/runtime.mjs"
    "${_powercommscada_web_root}/prototypes/aux-control-review/dom-update.mjs"
    "${_powercommscada_web_root}/prototypes/aux-control-review/alarm-summary.mjs"
    "${_powercommscada_web_root}/prototypes/aux-control-review/location-presentation.mjs"
    "${_powercommscada_web_root}/prototypes/aux-device-cards-review/card-renderer.mjs"
    "${_powercommscada_web_root}/prototypes/aux-device-cards-review/card-styles.css"
    "${_powercommscada_web_root}/prototypes/aux-device-cards-review/device-visuals.mjs"
    "${_powercommscada_web_root}/prototypes/aux-device-cards-review/device-visuals.css"
    "${_powercommscada_web_root}/prototypes/aux-control-review/placement-workbench.js"
    "${_powercommscada_web_root}/features/identity/*"
    "${_powercommscada_web_root}/features/forwarding/*"
    "${_powercommscada_web_root}/workspaces/engineering/review-assets/*"
    "${_powercommscada_web_root}/shared/channel-ui/*"
    "${_powercommscada_web_root}/shared/point-ui/*"
    "${_powercommscada_web_root}/shared/binding-ui/*"
    "${_powercommscada_web_root}/shared/point-recognition/*"
    "${_powercommscada_web_root}/shared/communication-inputs/*")
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    COMMAND "${POWERCOMMSCADA_NPM_EXECUTABLE}" ci --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    WORKING_DIRECTORY "${_powercommscada_web_root}"
    DEPENDS "${_powercommscada_web_root}/package.json"
            "${_powercommscada_web_root}/package-lock.json"
    COMMENT "Install locked Web build dependencies")
add_custom_command(
    OUTPUT "${_powercommscada_channel_bundle}" "${_powercommscada_channel_styles}"
           "${_powercommscada_cad_worker}"
    COMMAND "${POWERCOMMSCADA_NPM_EXECUTABLE}" run build -- --outDir "${CMAKE_CURRENT_BINARY_DIR}/web"
    WORKING_DIRECTORY "${_powercommscada_web_root}"
    DEPENDS ${_powercommscada_channel_sources}
            "${PROJECT_SOURCE_DIR}/contracts/equipment/v1/auxiliary-monitoring-profiles.json"
            "${_powercommscada_web_root}/vite.config.mjs"
            "${_powercommscada_web_root}/src/engineering-review/engineering-review.css"
            "${CMAKE_CURRENT_BINARY_DIR}/web-dependencies.stamp"
    COMMENT "Build shared channel, point and binding management Web resources")
add_custom_target(powercommscada_channel_web
    DEPENDS "${_powercommscada_channel_bundle}" "${_powercommscada_channel_styles}"
            "${_powercommscada_cad_worker}")
add_dependencies(powercommscada_app powercommscada_channel_web)
set_source_files_properties("${_powercommscada_channel_bundle}" PROPERTIES
    GENERATED TRUE QT_RESOURCE_ALIAS "channel-ui.js")
set_source_files_properties("${_powercommscada_channel_styles}" PROPERTIES
    GENERATED TRUE QT_RESOURCE_ALIAS "channel-ui.css")
set_source_files_properties("${_powercommscada_cad_worker}" PROPERTIES
    GENERATED TRUE QT_RESOURCE_ALIAS "cad-layout-worker.js")

set(_powercommscada_web_shell_index
    "${PROJECT_SOURCE_DIR}/web/shell/index.html")
set(_powercommscada_web_shell_styles
    "${PROJECT_SOURCE_DIR}/web/shell/login.css")
set(_powercommscada_web_workspace_styles
    "${PROJECT_SOURCE_DIR}/web/shell/workspace-home.css")
set(_powercommscada_web_home_assets)
foreach(_powercommscada_home_asset IN ITEMS
        home-brand.png buildings.svg monitor.svg gear.svg wrench.svg user.svg
        arrow-right.svg arrow-right-white.svg info.svg)
    set(_powercommscada_home_asset_path
        "${PROJECT_SOURCE_DIR}/web/shell/assets/${_powercommscada_home_asset}")
    set_source_files_properties("${_powercommscada_home_asset_path}" PROPERTIES
        QT_RESOURCE_ALIAS "home/${_powercommscada_home_asset}")
    list(APPEND _powercommscada_web_home_assets "${_powercommscada_home_asset_path}")
endforeach()
set(_powercommscada_web_communication_inputs
    "${PROJECT_SOURCE_DIR}/web/shared/communication-inputs/browser.js")
set(_powercommscada_web_shell_script
    "${PROJECT_SOURCE_DIR}/web/shell/login.js")
set_source_files_properties("${_powercommscada_web_shell_index}" PROPERTIES
    QT_RESOURCE_ALIAS "index.html")
set_source_files_properties("${_powercommscada_web_shell_styles}" PROPERTIES
    QT_RESOURCE_ALIAS "login.css")
set_source_files_properties("${_powercommscada_web_workspace_styles}" PROPERTIES
    QT_RESOURCE_ALIAS "workspace-home.css")
set_source_files_properties("${_powercommscada_web_shell_script}" PROPERTIES
    QT_RESOURCE_ALIAS "login.js")
set_source_files_properties("${_powercommscada_web_communication_inputs}" PROPERTIES
    QT_RESOURCE_ALIAS "communication-inputs-v1.js")
qt_add_resources(powercommscada_app
    "powercommscada_web_shell"
    PREFIX "/powercommscada/web/shell"
    FILES
        "${_powercommscada_channel_bundle}"
        "${_powercommscada_channel_styles}"
        "${_powercommscada_cad_worker}"
        "${_powercommscada_web_shell_index}"
        "${_powercommscada_web_shell_styles}"
        "${_powercommscada_web_workspace_styles}"
        ${_powercommscada_web_home_assets}
        "${_powercommscada_web_shell_script}"
        "${_powercommscada_web_communication_inputs}"
)
