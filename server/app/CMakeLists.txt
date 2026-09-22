# 组合根与进程生命周期（需求文档 §18：server/app）。
add_library(powercommscada_app STATIC
    include/powercommscada/app/AppConfig.h
    include/powercommscada/app/AuthenticationComposition.h
    include/powercommscada/app/AuthenticationHttpApi.h
    include/powercommscada/app/AuthenticationHttpMapping.h
    include/powercommscada/app/Application.h
    include/powercommscada/app/HealthService.h
    include/powercommscada/app/ModuleRegistry.h
    include/powercommscada/app/SecretProvider.h
    include/powercommscada/app/TrustedRequestSource.h
    src/AppConfig.cpp
    src/AuthenticationComposition.cpp
    src/AuthenticationHttpApi.cpp
    src/AuthenticationHttpMapping.cpp
    src/Application.cpp
    src/HealthService.cpp
    src/ModuleRegistry.cpp
    src/SecretProvider.cpp
    src/TrustedRequestSource.cpp
)

target_include_directories(powercommscada_app PUBLIC include)

# 组合根是唯一装配具体传输实现的地方（REQ-CPP-05）。
target_link_libraries(powercommscada_app
    PUBLIC
        Qt6::Core
        powercommscada_module_api
        powercommscada_transport
        powercommscada_identity
    PRIVATE
        powercommscada_transport_qthttp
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
