powercommscada_add_module(powercommscada_diagnostics diagnostics)

target_sources(powercommscada_diagnostics PRIVATE
    include/powercommscada/diagnostics/PointDiagnostics.h
    src/PointDiagnostics.cpp)
target_link_libraries(powercommscada_diagnostics PUBLIC powercommscada_realtime)
