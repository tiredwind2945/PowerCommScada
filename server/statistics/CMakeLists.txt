add_library(powercommscada_statistics STATIC
    include/powercommscada/statistics/RuntimeStatistics.h
    include/powercommscada/statistics/StatisticsPlan.h
    include/powercommscada/statistics/StatisticsConsumer.h
    include/powercommscada/statistics/StatisticsLedger.h
    include/powercommscada/statistics/IStatisticsRepository.h
    src/PumpFeedbackEvidence.cpp
    src/RuntimeStatistics.cpp src/StatisticsPlan.cpp src/StatisticsConsumer.cpp src/StatisticsLedger.cpp)
target_include_directories(powercommscada_statistics PUBLIC include)
target_link_libraries(powercommscada_statistics PUBLIC powercommscada_equipment powercommscada_realtime Qt6::Core)
