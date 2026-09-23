powercommscada_add_module(powercommscada_integration_forward integration/forward)

target_sources(powercommscada_integration_forward PRIVATE
    include/powercommscada/integration/forward/PointUpdateBatch.h
    include/powercommscada/integration/forward/PointBatchSequenceGate.h
    include/powercommscada/integration/forward/PointSnapshotCursor.h
    src/PointUpdateBatch.cpp
    src/PointBatchSequenceGate.cpp
    src/PointSnapshotCursor.cpp
)
