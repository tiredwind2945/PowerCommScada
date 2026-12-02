# Component benchmarks remain outside the runtime/install dependency closure.
# A saved source tree is optional and used only for explicit before/after runs.
set(POWERCOMMSCADA_CAPACITY_BASELINE_SOURCE_DIR "" CACHE PATH
    "已保存的优化前源码树；仅为基准生成baseline目标")

function(powercomm_capacity_target name source library original)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${library} Qt6::Core)
    target_compile_definitions(${name} PRIVATE
        POWERCOMM_CAPACITY_BUILD_TYPE="$<CONFIG>")
    if(POWERCOMMSCADA_CAPACITY_BASELINE_SOURCE_DIR)
        set(saved "${POWERCOMMSCADA_CAPACITY_BASELINE_SOURCE_DIR}/${original}")
        if(NOT EXISTS "${saved}")
            message(FATAL_ERROR "Capacity baseline source missing: ${saved}")
        endif()
        # Direct definitions resolve before static archives; the candidate
        # implementation's archive member is not pulled into this executable.
        add_executable(${name}-baseline ${source} "${saved}")
        target_link_libraries(${name}-baseline PRIVATE ${library} Qt6::Core)
        # RTDB storage layout changed together with its public class. A source-
        # only replacement would compile against the wrong object layout.
        if(original STREQUAL "server/realtime/src/PointPartitionStore.cpp")
            set(saved_include "${POWERCOMMSCADA_CAPACITY_BASELINE_SOURCE_DIR}/server/realtime/include")
            if(NOT EXISTS "${saved_include}/powercommscada/realtime/PointPartitionStore.h")
                message(FATAL_ERROR "RTDB baseline requires its matching PointPartitionStore.h in ${saved_include}")
            endif()
            target_include_directories(${name}-baseline BEFORE PRIVATE "${saved_include}")
        endif()
        target_compile_definitions(${name}-baseline PRIVATE
            POWERCOMM_CAPACITY_BUILD_TYPE="$<CONFIG>")
    endif()
endfunction()

powercomm_capacity_target(powercommscada-realtime-benchmark
    realtime_benchmark.cpp powercommscada_realtime
    server/realtime/src/PointPartitionStore.cpp)
powercomm_capacity_target(powercommscada-trend-benchmark
    trend_benchmark.cpp powercommscada_history
    server/history/src/HistoryTrendReducer.cpp)
powercomm_capacity_target(powercommscada-history-mysql-benchmark
    history_mysql_benchmark.cpp powercommscada_persistence_mysql
    server/persistence/adapters/mysql/src/repositories/MySqlHistorySampleRepository.cpp)
target_link_libraries(powercommscada-history-mysql-benchmark PRIVATE Qt6::Sql)
if(TARGET powercommscada-history-mysql-benchmark-baseline)
    target_link_libraries(powercommscada-history-mysql-benchmark-baseline PRIVATE Qt6::Sql)
    target_include_directories(powercommscada-history-mysql-benchmark-baseline PRIVATE
        "${PROJECT_SOURCE_DIR}/server/persistence/adapters/mysql/src")
endif()

find_package(Threads REQUIRED)
add_executable(powercommscada-realtime-sustained-benchmark realtime_sustained_benchmark.cpp)
target_link_libraries(powercommscada-realtime-sustained-benchmark PRIVATE
    powercommscada_realtime Qt6::Core Threads::Threads)

# GNU ld lock-step probes are confined to the optional Linux benchmark target.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT BUILD_SHARED_LIBS)
    add_executable(powercommscada-report-monthly-benchmark report_monthly_benchmark.cpp)
    target_link_libraries(powercommscada-report-monthly-benchmark PRIVATE powercommscada_persistence_mysql powercommscada_report Qt6::Sql)
    foreach(symbol IN ITEMS _ZN9QSqlQuery7prepareERK7QString _ZN9QSqlQuery4execEv _ZN9QSqlQuery4nextEv _ZNK9QSqlQuery5valueEi
            _ZN14powercommscada8realtime14pointStateJsonERKNS0_10PointStateE
            _ZN14powercommscada7history18HistorySampleCodec6decodeE14QByteArrayViewPNS0_13HistorySampleEP7QString)
        target_link_options(powercommscada-report-monthly-benchmark PRIVATE "LINKER:--wrap=${symbol}")
    endforeach()
endif()
