powercommscada_add_module(powercommscada_integration_forward integration/forward)

target_sources(powercommscada_integration_forward PRIVATE
    include/powercommscada/integration/forward/PointUpdateBatch.h
    src/PointUpdateBatch.cpp
)
