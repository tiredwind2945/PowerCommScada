powercommscada_add_module(powercommscada_history history)
target_sources(powercommscada_history PRIVATE src/RetentionTask.cpp)

target_sources(powercommscada_history PRIVATE
    include/powercommscada/history/HistoryRecordSelector.h
    include/powercommscada/history/HistorySample.h
    include/powercommscada/history/HistoryTrendReducer.h
    include/powercommscada/history/IHistorySampleRepository.h
    include/powercommscada/history/HistoryBatchProcessor.h
    include/powercommscada/history/HistoryBatchQueue.h
    src/HistoryRecordSelector.cpp
    src/HistorySample.cpp
    src/HistoryTrendReducer.cpp
    src/HistoryRetention.cpp
    src/HistoryBatchProcessor.cpp
    src/HistoryBatchQueue.cpp
)
target_link_libraries(powercommscada_history PUBLIC powercommscada_realtime powercommscada_event)
