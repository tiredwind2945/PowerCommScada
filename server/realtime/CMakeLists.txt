powercommscada_add_module(powercommscada_realtime realtime)


target_sources(powercommscada_realtime PRIVATE
    include/powercommscada/realtime/PointValue.h
    include/powercommscada/realtime/PointPartitionStore.h
    include/powercommscada/realtime/PointPartitionCheckpointCodec.h
    include/powercommscada/realtime/PointCheckpoint.h
    include/powercommscada/realtime/IPointCheckpointRepository.h
    src/PointPartitionStore.cpp
    src/PointDependencyIndex.cpp
    src/PointPartitionCheckpointCodec.cpp
    src/PointCheckpoint.cpp
    src/PartitionedPointStore.cpp
    src/PartitionWriterPool.cpp
    src/GlobalPartitionWriterPool.cpp
    src/PartitionCheckpointRecord.cpp
    src/PartitionCheckpointQueue.cpp
)

target_link_libraries(powercommscada_realtime PUBLIC powercommscada_persistence powercomm_forwardwire)

target_sources(powercommscada_realtime PRIVATE src/PointStateJson.cpp)
