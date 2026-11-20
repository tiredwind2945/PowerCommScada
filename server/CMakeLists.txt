# Forward owns the sole protocol runtime and has no dependency on SCADA business
# targets. Both services are built together and installed by component.
add_subdirectory(shared/pointtable)
add_subdirectory(shared/controlwire)
add_subdirectory(shared/forwardwire)
add_subdirectory(shared/forwardmodel)
add_subdirectory(forward)

# SCADA 公共能力模块（需求文档 §18）；业务专属用例在 business 中组合。
# 组合根通过模块描述验证依赖和生命周期，成熟度以专项验收记录为准。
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
add_subdirectory(report)
add_subdirectory(statistics)
add_subdirectory(control)
add_subdirectory(rules)
add_subdirectory(screens)
add_subdirectory(diagnostics)
add_subdirectory(business)
add_subdirectory(app)

# Maintenance CLI composition; business implementation stays in its owning modules.
add_subdirectory(tools)
