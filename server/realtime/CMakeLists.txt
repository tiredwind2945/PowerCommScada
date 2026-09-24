powercommscada_add_module(powercommscada_realtime realtime)


target_sources(powercommscada_realtime PRIVATE
    include/powercommscada/realtime/PointValue.h
    include/powercommscada/realtime/PointPartitionStore.h
    src/PointPartitionStore.cpp
)
