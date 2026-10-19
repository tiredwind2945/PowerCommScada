# Forward owns the sole protocol runtime and has no dependency on SCADA business
# targets. A forwarding-only build does not even configure those targets.
add_subdirectory(shared/pointtable)
add_subdirectory(shared/controlwire)
add_subdirectory(forward)
if(NOT POWERCOMMSCADA_BUILD_SERVER)
    return()
endif()

# SCADA 后端模块（需求文档 §18）。每个业务目标当前只导出模块工厂，
# 不包含尚未实现的领域服务。组合根通过模块描述验证依赖和生命周期。
include(cmake/AddPowerCommScadaModule.cmake)

add_library(powercommscada_module_api STATIC
    app/include/powercommscada/app/ModuleDescriptor.h
    app/src/ModuleDescriptor.cpp
)
target_include_directories(powercommscada_module_api PUBLIC app/include)
target_link_libraries(powercommscada_module_api PUBLIC Qt6::Core)

add_subdirectory(transport)
add_subdirectory(persistence)
add_subdirectory(identity)
add_subdirectory(project)
add_subdirectory(equipment)
add_subdirectory(integration)
add_subdirectory(realtime)
add_subdirectory(alarm)
add_subdirectory(event)
add_subdirectory(history)
add_subdirectory(control)
add_subdirectory(rules)
add_subdirectory(screens)
add_subdirectory(diagnostics)
add_subdirectory(app)
